#ifndef LITRYN_TYPESETTING_H
#define LITRYN_TYPESETTING_H

#include "blocks.h"
#include "edit_map.h"
#include "math_layout.h"
#include "paragraph_results.h"
#include "record_columns.h"
#include "record_ids.h"
#include "stage_work.h"
#include "tab_table.h"
#include "text_itemize.h"
#include "typesetting_origin.h"

#define LITRYN_TYPESETTING_UNSAFE_TO_BREAK UINT32_C(1)
#define LITRYN_TYPESETTING_UNSAFE_TO_CONCAT UINT32_C(2)
/* A cluster flag: a tab, a run of its own whose glyph advances nothing; its line sets its
 * advance (LANGUAGE §4). */
#define LITRYN_TYPESETTING_CLUSTER_TAB UINT32_C(4)
/* A cluster flag: a full stop, where a decimal tab stop aligns the text after its tab. */
#define LITRYN_TYPESETTING_CLUSTER_DECIMAL UINT32_C(8)
/* A cluster flag: an inline object (LANGUAGE §5), a run of its own whose glyph advances
 * nothing; its run's object_width is its advance (litryn_typesetting_run). */
#define LITRYN_TYPESETTING_CLUSTER_OBJECT UINT32_C(16)
/* A cluster flag: the cluster ends inside a grapheme cluster (an Indic half form before the
 * consonant it joins, Unicode's GB9c), so fixed letter spacing, which goes between typographic
 * character units (CSS Text 3 §8), does not follow it. */
#define LITRYN_TYPESETTING_CLUSTER_JOINED UINT32_C(32)
/* Glyph flags of an inline maths object's cluster (LANGUAGE §12), after its space's glyph: a
 * maths glyph, which advances nothing, its x and y offsets its place from the object's origin on
 * its baseline on the maths grid (math_layout.h, +y up) and its size that percent of its run's
 * (flags >> PERCENT_SHIFT & 0xFF); and a rule, two records of glyph 0, its bottom left corner then
 * its width and height, on the grid. Neither is ever a shaper's flag. */
#define LITRYN_TYPESETTING_GLYPH_MATH UINT32_C(0x100)
#define LITRYN_TYPESETTING_GLYPH_MATH_RULE UINT32_C(0x200)
#define LITRYN_TYPESETTING_GLYPH_PERCENT_SHIFT 16
/* A stretchable space of inline maths (litryn_math_glue) in its run's cluster, after its glyphs
 * and rules, in order: a record of glyph 0, its stretch and shrink on the grid as its x and y
 * offsets, never drawn. A maths glyph and each record of a rule carry the number of its run's
 * spaces before it (flags >> GLUE_SHIFT, at most LITRYN_MATH_GLUE_RUN): what a justified line's
 * change to those spaces moves it by (litryn_math_glue_shift). */
#define LITRYN_TYPESETTING_GLYPH_MATH_GLUE UINT32_C(0x400)
#define LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT 24
#define LITRYN_TYPESETTING_CONCAT_SAFETY_VALID UINT32_C(1)
#define LITRYN_TYPESETTING_NONE SIZE_MAX

typedef enum litryn_typesetting_direction
{
    LITRYN_TYPESETTING_AUTO = 0,
    LITRYN_TYPESETTING_LTR,
    LITRYN_TYPESETTING_RTL
} litryn_typesetting_direction;

typedef enum litryn_typesetting_outcome
{
    LITRYN_TYPESETTING_SHAPED = 0,
    LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
    LITRYN_TYPESETTING_FONT_UNAVAILABLE,
    LITRYN_TYPESETTING_SHAPER_REJECTED,
    LITRYN_TYPESETTING_INVALID_SHAPER_OUTPUT,
    /* Maths (LANGUAGE §12) with no maths face (no family, no MATH table or no provider), or
     * notation its face cannot set (a character it has no glyph for). */
    LITRYN_TYPESETTING_MATH_UNAVAILABLE,
    LITRYN_TYPESETTING_MATH_REFUSED,
    /* Maths with a piece that cannot break wider or taller than LITRYN_MATH_EXTENT. */
    LITRYN_TYPESETTING_MATH_EXTENT,
    /* Maths whose `math-font` names no declared face, or one with no OpenType MATH table. */
    LITRYN_TYPESETTING_MATH_FONT,
    /* A prose script in a script so deep that its size or baseline shift leaves the exact
     * number range (each level 7/12 of the one holding it: LANGUAGE §12). */
    LITRYN_TYPESETTING_SCRIPT_SIZE
} litryn_typesetting_outcome;

typedef struct litryn_typesetting_script
{
    unsigned char tag[4];
} litryn_typesetting_script;

/* Caller-assigned value identity, never an integerized font pointer. Same identity
 * must include any font instance/variation differences that affect shaping. */
typedef struct litryn_typesetting_face
{
    litryn_u64 value;
} litryn_typesetting_face;

/* A face value's role in its text, set by the resolver above the bits naming the face
 * (font_resources.h; LANGUAGE "Selection"), each what the key, the cluster and the face before it
 * decide alone:
 * a face standing in for its text's first family (a later family of its `font-family` list, the
 * release fallback or the default family), whose extents set no line's height;
 * a collection's regional face taken for Han text whose language names no region, by the stated
 * default (warning 4067);
 * its family's face nearest the weight, width and style asked, which the family has not;
 * a face of text whose `font-family` list names a family there is not;
 * and the face whose missing-glyph box stands for a cluster no family holds. */
#define LITRYN_TYPESETTING_FACE_STANDS_IN (UINT64_C(1) << 56)
#define LITRYN_TYPESETTING_FACE_REGION_DEFAULT (UINT64_C(1) << 57)
#define LITRYN_TYPESETTING_FACE_NEAREST (UINT64_C(1) << 58)
#define LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY (UINT64_C(1) << 59)
#define LITRYN_TYPESETTING_FACE_LACKS (UINT64_C(1) << 60)
/* The roles layout tells of where text has them. */
#define LITRYN_TYPESETTING_FACE_TOLD \
    (LITRYN_TYPESETTING_FACE_REGION_DEFAULT | LITRYN_TYPESETTING_FACE_NEAREST | \
     LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY | LITRYN_TYPESETTING_FACE_LACKS)

typedef struct litryn_typesetting_key
{
    litryn_typography_text family, language; /* Ranges in borrowed typography's string pool. */
    litryn_quantity_length size;
    /* The face asked (LANGUAGE §6): a weight from 1 to 1000 and a width in thousandths, each
     * zero for the normal one (400, 100%), so a zero-initialized key asks the regular face. */
    litryn_typography_weight weight;
    litryn_typography_width width;
    litryn_typography_style style;
    /* OpenType features asked on and off (LITRYN_TYPOGRAPHY_FEATURE_* bits); both zero shapes
     * with the face's defaults. */
    litryn_u64 features_on, features_off;
    /* `features` (LANGUAGE §6), a canonical list of the other OpenType tags as a range of the
     * typography pool, as `family` is; {0, 0} for none. A request carries its bytes. Shaping
     * applies them after the bits, so a listed tag decides its feature. */
    litryn_typography_text features;
    /* Fixed letter spacing (LANGUAGE §6) as a coefficient of size's em, all zero for none; a
     * run has one amount (litryn_fixed_tracking_amount). A shaping input only by being non-zero:
     * tracked letters take no optional ligature (CSS Text 3 §8.2). */
    litryn_quantity_rational tracking;
    /* A prose script's position (LITRYN_TYPOGRAPHY_POSITION_*, LANGUAGE §12), NORMAL for other
     * text. Shaping resolves it once per script and face: with the face's superior or inferior
     * glyphs (a FEATURE_SUPS, SUBS or SINF bit in features_on, shift zero), or synthesized (size
     * the script's own, already scaled, and shift nonzero). */
    unsigned char position;
    /* A synthesized script's baseline shift as a coefficient of size, positive up; zero for none.
     * Glyphs move with it; line extents never do (litryn_typesetting_script_shift). */
    litryn_quantity_rational shift;
    /* The character transforms (LANGUAGE §6), each none all zero (litryn_typography_values):
     * `baseline_shift` raises the run's glyphs and the lines drawn with them as `shift` does
     * (litryn_layout_raise), never its line's extents; `horizontal_scale` scales every x
     * advance and offset its shaper gives, once, where shaping is collected (litryn_shape_collect),
     * and its glyphs' paint; `vertical_scale` and `slant` change paint alone. A change of any
     * splits runs and keys every cache a run's key does (litryn_typesetting_same_transform). */
    litryn_quantity_length baseline_shift;
    litryn_quantity_rational horizontal_scale, vertical_scale, slant;
    int64_t slant_tangent; /* tan(slant), Q31.32, which paint reads; zero with it. */
} litryn_typesetting_key;

/* The key of text of these values: every field but a script's shift, which shaping gives it. */
static inline litryn_typesetting_key litryn_typesetting_key_of(const litryn_typography_values *v)
{
    return (litryn_typesetting_key){.family = v->font_family,
                                    .language = v->language,
                                    .size = v->font_size,
                                    .weight = v->weight,
                                    .width = v->width,
                                    .style = v->style,
                                    .features_on = v->features_on,
                                    .features_off = v->features_off,
                                    .features = v->features,
                                    .tracking = v->tracking,
                                    .position = v->position,
                                    .baseline_shift = v->baseline_shift,
                                    .horizontal_scale = v->horizontal_scale,
                                    .vertical_scale = v->vertical_scale,
                                    .slant = v->slant,
                                    .slant_tangent = v->slant_tangent};
}

/* The size and shift of the script in a script whose text is typography context `at` of
 * `typography`, `key` holding its text's size (LANGUAGE §12): each level 7/12 of the size outside
 * it. As deep as it is exact: when a level's size or place leaves the exact range, the level
 * holding it is the innermost read, whose size and place the deeper ones take, and `capped` says
 * so (LANGUAGE "Problems and their stand-ins", 3201). LITRYN_ERROR_LIMIT when even the outermost
 * nested level leaves it. */
litryn_result litryn_typesetting_script_key(const litryn_typography_result *typography, size_t at,
                                            litryn_typesetting_key *key, bool *capped);

/* Whether two keys ask the same fixed letter spacing. */
static inline bool litryn_typesetting_same_tracking(const litryn_typesetting_key *a,
                                                    const litryn_typesetting_key *c)
{
    return a->tracking.numerator == c->tracking.numerator &&
           a->tracking.denominator == c->tracking.denominator &&
           a->tracking.negative == c->tracking.negative;
}

/* Whether two keys set the same script position and baseline shift. */
static inline bool litryn_typesetting_same_position(const litryn_typesetting_key *a,
                                                    const litryn_typesetting_key *c)
{
    return a->position == c->position && a->shift.numerator == c->shift.numerator &&
           a->shift.denominator == c->shift.denominator && a->shift.negative == c->shift.negative;
}

static inline bool litryn_typesetting_same_rational(litryn_quantity_rational a,
                                                    litryn_quantity_rational c)
{
    return a.numerator == c.numerator && a.denominator == c.denominator && a.negative == c.negative;
}

/* Whether two keys of one typography result ask the same OpenType features: the bits and the
 * list's range, as `family` is compared (keys of different results compare the bytes). */
static inline bool litryn_typesetting_same_features(const litryn_typesetting_key *a,
                                                    const litryn_typesetting_key *c)
{
    return a->features_on == c->features_on && a->features_off == c->features_off &&
           a->features.offset == c->features.offset && a->features.length == c->features.length;
}

/* Whether two keys ask the same character transforms (LANGUAGE §6). */
static inline bool litryn_typesetting_same_transform(const litryn_typesetting_key *a,
                                                     const litryn_typesetting_key *c)
{
    return litryn_typesetting_same_rational(a->baseline_shift.absolute,
                                            c->baseline_shift.absolute) &&
           litryn_typesetting_same_rational(a->baseline_shift.em, c->baseline_shift.em) &&
           litryn_typesetting_same_rational(a->horizontal_scale, c->horizontal_scale) &&
           litryn_typesetting_same_rational(a->vertical_scale, c->vertical_scale) &&
           litryn_typesetting_same_rational(a->slant, c->slant);
}

/* Whether two keys ask the same of a shaper but for where their strings stand. Shaping alone reads
 * the strings: a paragraph taken from an earlier composition keeps the ranges they had in the
 * typography it was shaped with, so its runs' keys are compared in this way with another
 * composition's, and what the strings say by the shaping (litryn_typesetting_same_key). */
static inline bool litryn_typesetting_key_alike(const litryn_typesetting_key *a,
                                                const litryn_typesetting_key *c)
{
    return a->family.length == c->family.length && a->language.length == c->language.length &&
           a->features.length == c->features.length && a->features_on == c->features_on &&
           a->features_off == c->features_off && a->weight == c->weight && a->width == c->width &&
           a->style == c->style &&
           litryn_typesetting_same_rational(a->size.absolute, c->size.absolute) &&
           litryn_typesetting_same_rational(a->size.em, c->size.em) &&
           litryn_typesetting_same_tracking(a, c) && litryn_typesetting_same_position(a, c) &&
           litryn_typesetting_same_transform(a, c);
}

/* Whether two keys of one typography result ask the same of a shaper. */
static inline bool litryn_typesetting_same_key(const litryn_typesetting_key *a,
                                               const litryn_typesetting_key *c)
{
    return a->family.offset == c->family.offset && a->language.offset == c->language.offset &&
           a->features.offset == c->features.offset && litryn_typesetting_key_alike(a, c);
}

/* A scalar as letters set as capitals read it (LITRYN_TYPOGRAPHY_FEATURE_CAPITALS): its simple
 * uppercase mapping in Unicode 18 (one scalar for one, so clusters keep their source bytes; `ß`
 * and ligature characters, which have none, stay as written), else itself. */
litryn_u32 litryn_typesetting_capital(litryn_u32 scalar);

/* Which bytes of valid UTF-8 `utf8` start an extended grapheme cluster (Unicode 18, GB9c's
 * conjuncts included), as typesetting's graphemes: starts[b] for each of its `length` bytes, the
 * first true and every continuation byte false. LITRYN_ERROR_INVALID_ARGUMENT for invalid UTF-8. */
litryn_result litryn_typesetting_grapheme_starts(const unsigned char *utf8, size_t length,
                                                 bool *starts);

/* A key's `features` bytes in `typography`'s pool, as a shape request carries them: NULL with
 * none. */
litryn_result litryn_typesetting_key_features(const litryn_typography_result *typography,
                                              const litryn_typesetting_key *key,
                                              const unsigned char **out);

/* Whether a key's letters are read as capitals (litryn_typesetting_capital). */
static inline bool litryn_typesetting_capitals(const litryn_typesetting_key *k)
{
    return (k->features_on >> LITRYN_TYPOGRAPHY_FEATURE_CAPITALS) & 1u;
}

/* Whether a key's letters are small capitals its face lacks, whose size is 7/10 of their text's. */
static inline bool litryn_typesetting_small_capitals(const litryn_typesetting_key *k)
{
    return (k->features_on >> LITRYN_TYPOGRAPHY_FEATURE_SMALL_CAPITALS) & 1u;
}

/* Whether a key asks any character transform. */
static inline bool litryn_typesetting_transformed(const litryn_typesetting_key *k)
{
    return k->baseline_shift.absolute.numerator || k->baseline_shift.em.numerator ||
           k->horizontal_scale.numerator || k->vertical_scale.numerator || k->slant.numerator;
}

/* The records' byte offsets, counts and indexes are 32 bits, a representation width (DEVELOPMENT
 * "No artificial limits"): shaping refuses a story past it with LITRYN_ERROR_LIMIT rather than
 * truncate. */
typedef struct litryn_typesetting_scalar
{
    litryn_u32 value; /* Actual logical scalar, including U+000A HardBreak. */
    litryn_u32 logical_start, logical_length, item, grapheme;
    litryn_text_item_kind kind;
    unsigned char level;
    bool paired; /* A bracket whose partner is in its paragraph (UAX #9, BD16). */
    /* A 0 for a digit read where the text is shown (litryn_text_digits): one more than the place
     * of the glyphs that show it among the view's (litryn_typesetting_digits_of). Zero for other
     * text. */
    litryn_u16 digits;
    litryn_typesetting_script script;
} litryn_typesetting_scalar;

/* What a character does where its line ends, by its class (UAX #9, rule L1). */
typedef enum litryn_typesetting_line_end
{
    LITRYN_TYPESETTING_END_KEEPS,   /* It has its own level, and so has all before it. */
    LITRYN_TYPESETTING_END_RESETS,  /* Whitespace or an isolate's control: its paragraph's level. */
    LITRYN_TYPESETTING_END_FOLLOWS, /* A control the algorithm removes: reset where the one before
                                     * it is, else its own level; those before it as without it. */
    LITRYN_TYPESETTING_END_PARTS    /* A tab: its paragraph's level, and it ends what stands before
                                     * it as the line's end does. */
} litryn_typesetting_line_end;

litryn_typesetting_line_end litryn_typesetting_line_end_of(litryn_u32 scalar);

typedef struct litryn_typesetting_grapheme
{
    litryn_typesetting_face face; /* Meaningful only when !hard_break. */
    litryn_u32 logical_start, logical_length, first_scalar, scalar_count;
    bool hard_break;
    /* Including this grapheme, how many share its first scalar's language in
     * this piece. A lower bound, cut at context and row boundaries. */
    litryn_u32 language_count;
} litryn_typesetting_grapheme;

/* Callback byte coordinates identify their explicit input domain. Persistent
 * typesetting records always remain itemization coordinates. */
typedef enum litryn_typesetting_text_domain
{
    LITRYN_TYPESETTING_ITEMIZATION = 0,
    LITRYN_TYPESETTING_DISPLAY
} litryn_typesetting_text_domain;

typedef struct litryn_typesetting_display_scalar
{
    litryn_u32 value;
    size_t byte_start, byte_length;
} litryn_typesetting_display_scalar;

typedef struct litryn_typesetting_text_slice
{
    const unsigned char *bytes;
    size_t length;
} litryn_typesetting_text_slice;

typedef struct litryn_typesetting_font_request
{
    litryn_typesetting_key key;
    const char *family, *language;            /* Not NUL-terminated; lengths are in key. */
    const unsigned char *utf8;                /* Exactly the EGC bytes. */
    size_t logical_start, logical_length;     /* Byte coordinates in domain. */
    const litryn_typesetting_scalar *scalars; /* ITEMIZATION only. */
    const litryn_typesetting_display_scalar *display_scalars; /* DISPLAY only. */
    litryn_typesetting_text_domain domain;
    size_t scalar_count;
    /* The face of the cluster before this one in its run, with the same key; zero for none. A
     * cluster of only Common and Inherited characters stays in its family when that family has
     * it (LANGUAGE "Selection"). */
    litryn_typesetting_face prefer;
} litryn_typesetting_font_request;

typedef struct litryn_typesetting_font
{
    bool found;
    litryn_typesetting_face face;
    void *token; /* Borrowed through its shape call, including intervening resolver calls. */
} litryn_typesetting_font;

/* Of its key a face is chosen by the family, the language, the weight, the width and the style
 * alone: text asked for in two keys with the same of these gets one face. */
typedef litryn_result (*litryn_typesetting_resolve_font_fn)(
    void *user, const litryn_typesetting_font_request *request, litryn_typesetting_font *out);

typedef struct litryn_typesetting_shape_request
{
    /* The text from context_start, context_length bytes of it; never raw source spelling. */
    const unsigned char *utf8;
    litryn_typesetting_text_domain domain;
    size_t logical_start, logical_length; /* Run byte range in domain. */
    /* The text at hand around the run, which it lies in. A provider reads context outside the run
     * only as the joining types of its characters (TYPESETTING "A run's context"): never as input
     * to a substitution or positioning lookup, so a run's glyphs follow from its own text, those
     * types and the request's other fields. On each side only the sequence through the first
     * nontransparent neighbour can matter. */
    size_t context_start, context_length;
    /* Additional context outside context_start/length, in text order. Borrowed
     * valid UTF-8 slices let transformed input preserve context without flattening it. */
    const litryn_typesetting_text_slice *pre_context, *post_context;
    size_t pre_context_count, post_context_count;
    bool beginning, ending; /* True text/physical-line edges; independent of available context. */
    litryn_typesetting_key key;
    const char *family, *language;
    const unsigned char *features; /* key.features' bytes (a canonical list), NULL with none. */
    litryn_typesetting_face face;
    void *font_token;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
} litryn_typesetting_shape_request;

/* The run's own bytes, logical_length of them. */
static inline const unsigned char *
litryn_typesetting_shape_text(const litryn_typesetting_shape_request *q)
{
    return q->utf8 + (q->logical_start - q->context_start);
}

/* Callback wire values are wider than stored glyphs so out-of-domain metrics/IDs
 * can be rejected without narrowing. Cluster starts are run-relative UTF-8 bytes.
 * Design coordinates: +x right, +y up, for both advances and offsets. Shaping
 * preserves these values; glyph geometry alone converts to page-down block space. */
typedef struct litryn_typesetting_shaper_glyph
{
    litryn_u64 glyph;
    int64_t x_advance, y_advance, x_offset, y_offset;
    size_t cluster_start;
    litryn_u32 flags;
} litryn_typesetting_shaper_glyph;

/* A successful shaper emits exactly once, before returning, even for zero glyphs.
 * Arrays are copied synchronously. Count overflow is checked before reading them.
 * LTR clusters are nondecreasing, RTL nonincreasing; smallest start must be zero.
 * A zero-glyph run gets one full logical cluster with zero glyphs.
 * CONCAT_SAFETY_VALID is an explicit backend promise, never inferred from flags.
 * Only with that capability may a clear UNSAFE_TO_CONCAT certify a splice. */
typedef litryn_result (*litryn_typesetting_emit_fn)(void *sink,
                                                    const litryn_typesetting_shaper_glyph *glyphs,
                                                    size_t count, litryn_u32 units_per_em,
                                                    litryn_u32 capabilities);
typedef litryn_result (*litryn_typesetting_shape_fn)(
    void *user, const litryn_typesetting_shape_request *request, litryn_typesetting_emit_fn emit,
    void *sink, bool *accepted);

typedef struct litryn_typesetting_result litryn_typesetting_result;

/* What sizes a drop cap (LANGUAGE §4): a face's units per em, OS/2 cap height (zero when it
 * has none) and ascent and descent magnitudes, in its design units; and letter spacing's basis
 * (LANGUAGE §6), the advance of the face's own U+0020, zero when it has none. */
typedef struct litryn_typesetting_face_metrics
{
    litryn_u32 units_per_em;
    int64_t cap_height, ascent, descent, space_advance;
    int64_t x_height; /* OS/2 sxHeight, zero when it gives none (`first-baseline: x-height`). */
} litryn_typesetting_face_metrics;

/* Which glyphs a face has for a prose script (LANGUAGE §12): the OpenType feature
 * (LITRYN_TYPOGRAPHY_FEATURE_SUPS for a superscript; SUBS, else SINF, for a subscript) whose GSUB
 * lookups substitute the nominal glyph of every character of `utf8`, the whole script's text,
 * spaces and controls aside; LITRYN_TYPOGRAPHY_FEATURE_COUNT when none does, and the script is
 * synthesized. `position` is LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT or _SUBSCRIPT. */
/* The same question for small capitals (LANGUAGE §6): `position` LITRYN_TYPESETTING_GLYPHS_SMCP
 * asks whether `smcp` substitutes every character of `utf8` (lowercase letters), and _C2SC whether
 * `c2sc` does (capitals); the answer is that feature or LITRYN_TYPOGRAPHY_FEATURE_COUNT, and the
 * letters are synthesized (litryn_typesetting_small_capital). */
#define LITRYN_TYPESETTING_GLYPHS_SMCP 3u
#define LITRYN_TYPESETTING_GLYPHS_C2SC 4u
/* The one of these a character is asked about where `key` asks for small capitals of its case; zero
 * for one that none is asked for. */
unsigned litryn_typesetting_small_capital(const litryn_typesetting_key *key, litryn_u32 scalar);
typedef litryn_result (*litryn_typesetting_script_glyphs_fn)(void *user,
                                                             litryn_typesetting_face face,
                                                             unsigned position,
                                                             const unsigned char *utf8,
                                                             size_t length, unsigned *out_feature);

/* A face's maths face (math_layout.h); *found false when it has no MATH table. */
typedef litryn_result (*litryn_typesetting_math_face_fn)(void *user, litryn_typesetting_face face,
                                                         litryn_math_face *out, bool *found);

typedef litryn_result (*litryn_typesetting_face_metrics_fn)(void *user,
                                                            litryn_typesetting_face face,
                                                            litryn_typesetting_face_metrics *out);

/* A glyph the face's own optical margin data lists (OpenType `lfbd` and `rtbd`, TEXT_COMPOSITION
 * "Optical margin alignment"): how far it hangs past a line's left and right edges, in its
 * design units, never negative (a glyph the font sets inward hangs nothing). `listed` holds
 * LITRYN_TYPESETTING_MARGIN_LEFT for a glyph `lfbd` lists and _RIGHT for one `rtbd` lists: an
 * edge the font does not list is not zero, and takes optical margin alignment's other amounts. */
#define LITRYN_TYPESETTING_MARGIN_LEFT 1u
#define LITRYN_TYPESETTING_MARGIN_RIGHT 2u

typedef struct litryn_typesetting_margin_glyph
{
    litryn_u32 glyph;
    litryn_u32 left, right;
    litryn_u32 listed;
} litryn_typesetting_margin_glyph;

/* A face's margin glyphs in ascending glyph order, borrowed while the caller's fonts live; none
 * (count zero) for a face without `lfbd` and `rtbd`. Facts of the caller's immutable fonts. */
typedef litryn_result (*litryn_typesetting_face_margins_fn)(
    void *user, litryn_typesetting_face face, const litryn_typesetting_margin_glyph **out,
    size_t *count);

/* A line's strut: nonnegative absolute lengths above and below its baseline, and its paragraph's
 * leading where that is in em (an em of zero for none), by which they follow the size of its
 * text. */
typedef struct litryn_typesetting_strut
{
    litryn_quantity_length above, below, leading;
} litryn_typesetting_strut;

/* The strut of a paragraph's line of text at `size`, or for NULL of a line without text. */
typedef litryn_result (*litryn_typesetting_strut_fn)(void *user, size_t paragraph,
                                                     const litryn_quantity_length *size,
                                                     litryn_typesetting_strut *out);

/* First-line styles (LANGUAGE §4): a paragraph whose scope has one
 * (litryn_publishing_paragraph.first_line_from_scope; not a list's marker, an object or an empty
 * line) sets its first line's text in its contexts' twins (litryn_typography_context.first_line).
 * The callback gives what chooses that line's break besides the paragraph's shaping inputs, at
 * most LITRYN_TYPESETTING_FIRST_LINE_WORDS words, signed with them. An equal paragraph of
 * `previous` is kept with its line's end, and so keeps it one whose text and style are as they were
 * up to where the end was chosen by. Any other shaped now is a probe, some of its opening styled
 * (litryn_typesetting_paragraph.first_line_probe), for the caller to measure and choose
 * (litryn_typesetting_choose). Without the callback such a paragraph is refused where it starts. */
#define LITRYN_TYPESETTING_FIRST_LINE_WORDS 64u
#define LITRYN_TYPESETTING_FIRST_LINE_NONE SIZE_MAX

typedef litryn_result (*litryn_typesetting_first_line_fn)(void *user, size_t paragraph,
                                                          litryn_u64 *words, size_t *word_count);

/* The size, width then height, of an object as wide as a share of its text's measure
 * (litryn_text_object.share), written in `paragraph`; signed as that size. Without the callback it
 * has its natural size. */
typedef litryn_result (*litryn_typesetting_object_size_fn)(void *user, size_t paragraph,
                                                           const litryn_text_object *object,
                                                           litryn_quantity_length size[2]);

/* A paragraph's first line as chosen in a probe: its styled bytes from the paragraph's start, the
 * line's end, at most its first segment, which ends after its first hard break; and how many bytes
 * from there on its choice read the records of. `styled` is FIRST_LINE_NONE where the text styled
 * gave out before the line was known. */
typedef struct litryn_typesetting_first_line
{
    size_t paragraph, styled, read;
} litryn_typesetting_first_line;

typedef struct litryn_typesetting_request
{
    const litryn_text_itemization *itemization;
    litryn_typesetting_direction direction;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    /* The result records each paragraph's exact shaping inputs, so that it can be `previous`. */
    bool retain;
    /* Optional session counter used by every shaping and search in this history (record_ids.h).
     * Borrowed for the call. Without it no paragraph can be recognized by number. */
    litryn_record_ids *ids;
    /* Optional: a retaining result of an earlier call with the same allocator, direction and font
     * callbacks and resources (immutable since). Only read, and the caller's: the result holds
     * what it shares with it, so either may be destroyed first, and several calls may start from
     * one. The source supplies retained gaps and
     * may nominate moved records within replacements. Each candidate must match
     * completely. A paragraph made again keeps the records of its unchanged text
     * at both ends (typesetting_window.h). The records equal a cold call's.
     * Between calls the itemization and run keys may refer to a realization already gone: read a
     * retained result only as `previous` then. */
    const litryn_typesetting_result *previous;
    /* The least generation (litryn_typesetting_generation) the result may have; it is above that
     * of `previous` too. A caller keeping analyses by generation passes one above every generation
     * it has seen. */
    litryn_u64 first_generation;
    /* Drop caps (LANGUAGE §4): a paragraph's strut, which a cap needs (without it a cap is
     * refused where it stands), and optionally each face's metrics (without them, or where a face
     * has no cap height, 0.7 em, and lines as high as the strut). The strut is signed into each
     * capped paragraph's signature; face metrics are facts of the caller's immutable fonts. */
    litryn_typesetting_strut_fn strut;
    void *strut_user;
    litryn_typesetting_face_metrics_fn face_metrics;
    void *face_metrics_user;
    litryn_typesetting_first_line_fn first_line;
    void *first_line_user;
    litryn_typesetting_object_size_fn object_size;
    void *object_size_user;
    /* Optional: without it every prose script is synthesized. Facts of the caller's immutable
     * fonts, as face metrics are. */
    litryn_typesetting_script_glyphs_fn script_glyphs;
    void *script_glyphs_user;
    /* Optional: maths (LANGUAGE §12) is set in the face resolve_font gives for this family at
     * normal weight and style, read through this callback; without them maths is refused where
     * it stands. Facts of the caller's immutable fonts. */
    litryn_typesetting_math_face_fn math_face;
    void *math_face_user;
    const char *math_family; /* Not NUL-terminated. */
    size_t math_family_length;
    /* Optional, borrowed for the call: what every paragraph's later analyses read of the whole
     * text beyond its own records (a document's hyphenation exceptions), exactly. A `previous`
     * retained under other bytes keeps nothing. */
    const unsigned char *environment;
    size_t environment_length;
    /* Each stamp names one exact itemization in the lifetime of the reuse
     * store. Outside the changes against 'from', paragraphs kept their chunks,
     * relative positions, plan inputs, objects and supplier values, their struts
     * where they have a drop cap and what the first-line and object-size callbacks give of
     * them.
     * Byte and item displacements are constant between changes. */
    litryn_edit_source source;
} litryn_typesetting_request;

typedef struct litryn_typesetting_paragraph
{
    size_t input_paragraph, logical_start, logical_length, first_item;
    litryn_typesetting_direction policy;
    unsigned char base_level;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count, first_run, run_count;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
    /* Its first line's styled bytes from logical_start (LANGUAGE §4), FIRST_LINE_NONE for
     * none; first_line_probe when they are its opening up to a place apart or its first segment's
     * end, shaped for the caller to choose its first line's end
     * (litryn_typesetting_request.first_line). A probe's first_line_face_kept: every letter of its
     * first segment takes in that style the face its plain text takes, so an automatic hyphen may
     * end the line (the prose policy hyphenates within one face). */
    size_t first_line;
    bool first_line_probe, first_line_face_kept;
    bool has_cap; /* It has a drop cap. */
    /* What later stages made of it, each read through its own header; NULL for not yet. */
    const litryn_paragraph_result *results[LITRYN_PARAGRAPH_OWN];
} litryn_typesetting_paragraph;

typedef struct litryn_typesetting_run
{
    /* Where it starts, as its shaping numbers bytes, glyphs and clusters. Where it ends and its
     * context are the view's (litryn_typesetting_run_at, _context_at): they change with the text
     * after it, and this record does not. */
    litryn_u32 logical_start, first_glyph, first_cluster;
    bool opens; /* It starts a context: its paragraph's text, or that after a hard break. */
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
    litryn_u32 units_per_em;
    litryn_u32 capabilities; /* CONCAT_SAFETY_VALID certifies absence of UNSAFE_TO_CONCAT. */
    /* A tab's run (LANGUAGE §4): its glyph advances nothing, so no additive width counts it;
     * the advance its space had, in design units, measures its default stops. Zero otherwise. */
    int64_t tab_space;
    litryn_tab_held tab_stops; /* Its paragraph's stops, its list its result's; a tab's run only. */
    unsigned char level;       /* Bidirectional embedding level. */
    /* A drop cap's run (LANGUAGE §4): the lines the cap drops; zero otherwise. Its key's size
     * is the cap's, its paragraph's first letters always and only on its first line. The text the
     * cap stands for, whose lines its lines are: the face, units per em and size its letters have
     * on their own (zero otherwise). */
    unsigned char drop_cap;
    litryn_typesetting_face cap_text_face;
    litryn_u32 cap_text_units_per_em;
    litryn_quantity_length cap_text_size;
    /* An inline object's run (LANGUAGE §5): its one cluster (CLUSTER_OBJECT) holds a space's
     * glyph, shaped in its text's font, that advances nothing, so no glyph sum counts it; its
     * width is its advance, kept whole at a line's end, and its height stands above the
     * baseline. It takes no letter spacing, expansion or stretch. Zero otherwise. */
    litryn_quantity_length object_width, object_height;
    litryn_quantity_length object_depth;
    bool object;
    /* A margin note in its line (litryn_text_object.margin): its width and height are zero, so
     * its cell and box are empty. */
    bool object_margin;
    /* An inline maths object (LANGUAGE §12): its face the maths face, its cluster's glyphs
     * after its space the layout's (LITRYN_TYPESETTING_GLYPH_MATH and _MATH_RULE), and its depth
     * below the baseline; zero otherwise. */
    bool math;
    /* Inline maths with breaks (math_parse.h) is a run per piece and per space between two, each
     * its own U+FFFC: its extent within the whole formula's box, math_start to math_end from the
     * box's origin, exact (object_width is their difference). Each end is rounded once, the piece's
     * advance the difference, so pieces side by side are the whole box. Its glyphs' offsets are
     * from the piece's own start, so they fit their records however long the formula is. A space
     * (math_gap) holds no glyph after its space's and is discarded where its line breaks after it;
     * math_penalty is that break's (TeX's units, 500 or 700). Zero otherwise. */
    litryn_quantity_length math_start, math_end;
    litryn_u32 math_penalty;
    bool math_gap;
    /* Shaped in one buffer with the run before it (LANGUAGE §5): a margin note in its line and the
     * text either side of it, the note given to the shaper as U+2060, so a kern or other pair
     * across it applies as without it. Its edge with that run is then no shaping edge: a reshape
     * reaching it reads on across the note (line_reconstruct, line_discretionary). */
    bool joined;
    /* A margin note its text would join, but for a shaper that does not set the two apart, as when
     * a ligature reaches across the note: shaped alone, and so is the text either side. */
    bool apart;
} litryn_typesetting_run;

#define LITRYN_TYPESETTING_DIGITS 10u

/* A glyph's advance and how far right it is moved, in design units. */
typedef struct litryn_typesetting_place
{
    int32_t advance, offset;
} litryn_typesetting_place;

/* The glyphs of the digits 0 to 9 as a number's text sets them (litryn_typesetting_scalar.digits),
 * each in the place its zero has. In a list's marker, whose width nothing else is set by, each may
 * take its own: how much more than the 0 it advances and is moved, and the pairs of the marker's
 * characters that stand otherwise beside each other than each by itself, `pair_count` from
 * `first_pair` on (litryn_typesetting_view.digit_pairs). */
typedef struct litryn_typesetting_digit_glyphs
{
    litryn_u32 glyph[LITRYN_TYPESETTING_DIGITS];
    litryn_typesetting_place place[LITRYN_TYPESETTING_DIGITS];
    litryn_u32 first_pair, pair_count;
} litryn_typesetting_digit_glyphs;

/* What the left and the right of two characters take more, one beside the other. */
typedef struct litryn_typesetting_digit_pair
{
    litryn_u32 character[2];
    litryn_typesetting_place place[2];
} litryn_typesetting_digit_pair;

/* Run properties remain in their shaping block. The positions and extents belong
 * to the current view and must travel with the record when a line is read. */
typedef struct litryn_typesetting_run_view
{
    const litryn_typesetting_run *record;
    size_t index, paragraph, logical_start, logical_length;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
} litryn_typesetting_run_view;

/* The text between hard breaks, or a paragraph's ends, that a run is shaped in. */
typedef struct litryn_typesetting_context
{
    size_t start, length;
    size_t run, past; /* Its runs. */
} litryn_typesetting_context;

typedef struct litryn_typesetting_glyph
{
    litryn_u32 glyph;
    /* Signed design units: +x right, +y up. */
    int32_t x_advance, y_advance, x_offset, y_offset;
    litryn_u32 flags;
    litryn_u32 cluster;
} litryn_typesetting_glyph;

typedef struct litryn_typesetting_cluster
{
    litryn_u32 run, logical_start, logical_length, first_glyph, glyph_count;
    litryn_u32 flags;
} litryn_typesetting_cluster;

typedef struct litryn_typesetting_work
{
    size_t paragraphs, logical_bytes, scalars, graphemes;
    size_t analysed; /* The characters read for their levels and scripts. */
    size_t fallback_calls, shape_runs, shaper_calls, glyphs, clusters, peak_paragraph_scalars;
    size_t kept_paragraphs; /* From `previous`, not shaped (nor counted above). */
    size_t kept_clusters;   /* Those the paragraphs shaped again have of `previous`. */
    size_t shaper_bytes;    /* Run input, including probes and retries. */
    /* With `retain`, paragraphs whose signatures were made; the others' are held with `previous`,
     * kept by the identity of their chunk and their contexts' records among the stores sharing
     * those records (litryn_typography_identity_shares). */
    size_t signed_paragraphs;
    size_t signed_bytes;      /* Of those signatures: none of a text whose chunk they hold. */
    size_t first_line_probes; /* Shaped as first-line probes (litryn_typesetting_request). */
    size_t joined_notes;      /* Runs shaped in one buffer with the margin notes they join. */
    size_t digit_sets;        /* Ten digits shaped for the numbers in one key and face. */
    /* Matching paragraphs compared, and runs rekeyed (copied). */
    litryn_stage_count counted;
} litryn_typesetting_work;

typedef struct litryn_typesetting_report
{
    litryn_typesetting_outcome outcome;
    litryn_typesetting_result *result;
    size_t paragraph, logical_start, logical_length; /* Failure location, NONE if absent. */
    litryn_typesetting_work work;
    /* When work.kept_paragraphs is nonzero, `result` keeps paragraphs of `previous`: of its `was`
     * paragraphs, each run of `changes` (in order and apart, paragraph numbers) was shaped again
     * as `length` paragraphs, and every other one is kept, renumbered, with a signature equal to
     * the one it had (and so the same plan inputs). Analyses of `previous`, those of
     * `previous_generation` (litryn_typesetting_generation), may keep the same paragraphs. The runs
     * are the result's. */
    const litryn_edit_range *changes;
    size_t change_count, was;
    litryn_u64 previous_generation;
    /* Then too, `told` where the edits of the text are known (litryn_typesetting_request.source):
     * a paragraph outside the runs of `texts`, which are as those of `changes`, has the records it
     * had, its own settings among them. Of those in them, one outside the runs of `records` has
     * the records it had in the text; one in them may have others, though it is kept (another
     * colour). */
    const litryn_edit_range *texts, *records;
    size_t text_count, record_count;
    bool told;
} litryn_typesetting_report;

/* A reader may apply these paragraph changes only to the generation and
 * the number of paragraphs from which this shaping was made. */
static inline bool litryn_typesetting_follows(const litryn_typesetting_report *shaped,
                                              const litryn_typesetting_result *now,
                                              litryn_u64 generation, size_t paragraphs)
{
    return shaped && shaped->result == now && shaped->work.kept_paragraphs &&
           shaped->previous_generation == generation && shaped->was == paragraphs;
}

/* Borrowed. NULL without a retained shaping. */
const litryn_typesetting_origin *litryn_typesetting_origin_at(const litryn_typesetting_result *,
                                                              size_t i);

/* The fields of the records, each a column (record_columns.h) of a row's or an array's. */
enum
{
    LITRYN_SCALAR_VALUE,
    LITRYN_SCALAR_START,
    LITRYN_SCALAR_LENGTH,
    LITRYN_SCALAR_ITEM,
    LITRYN_SCALAR_GRAPHEME,
    LITRYN_SCALAR_KIND,
    LITRYN_SCALAR_LEVEL,
    LITRYN_SCALAR_PAIRED,
    LITRYN_SCALAR_DIGITS,
    LITRYN_SCALAR_SCRIPT,
    LITRYN_GRAPHEME_FACE, /* Two words. */
    LITRYN_GRAPHEME_START = LITRYN_GRAPHEME_FACE + 2,
    LITRYN_GRAPHEME_LENGTH,
    LITRYN_GRAPHEME_SCALAR,
    LITRYN_GRAPHEME_SCALARS,
    LITRYN_GRAPHEME_BREAK,
    LITRYN_GRAPHEME_LANGUAGE,
    LITRYN_GLYPH_ID,
    LITRYN_GLYPH_X_ADVANCE,
    LITRYN_GLYPH_Y_ADVANCE,
    LITRYN_GLYPH_X_OFFSET,
    LITRYN_GLYPH_Y_OFFSET,
    LITRYN_GLYPH_FLAGS,
    LITRYN_GLYPH_CLUSTER,
    LITRYN_CLUSTER_RUN,
    LITRYN_CLUSTER_START,
    LITRYN_CLUSTER_LENGTH,
    LITRYN_CLUSTER_GLYPH,
    LITRYN_CLUSTER_GLYPHS,
    LITRYN_CLUSTER_FLAGS,
    LITRYN_TYPESETTING_FIELDS
};

/* The columns of arrays of the records themselves. */
extern const litryn_column litryn_typesetting_array_columns[LITRYN_TYPESETTING_FIELDS];

/* A row's records, by column, its bytes following. */
typedef struct litryn_typesetting_packed
{
    litryn_column columns[LITRYN_TYPESETTING_FIELDS];
} litryn_typesetting_packed;

/* Record i of each kind where it stands, its numbers as they are stored. */
static inline litryn_typesetting_scalar litryn_stored_scalar(const unsigned char *bytes,
                                                             const litryn_column *columns, size_t i)
{
    litryn_typesetting_scalar s = {
        .value = litryn_column_at(bytes, &columns[LITRYN_SCALAR_VALUE], i),
        .logical_start = litryn_column_at(bytes, &columns[LITRYN_SCALAR_START], i),
        .logical_length = litryn_column_at(bytes, &columns[LITRYN_SCALAR_LENGTH], i),
        .item = litryn_column_at(bytes, &columns[LITRYN_SCALAR_ITEM], i),
        .grapheme = litryn_column_at(bytes, &columns[LITRYN_SCALAR_GRAPHEME], i),
        .kind = (litryn_text_item_kind)litryn_column_at(bytes, &columns[LITRYN_SCALAR_KIND], i),
        .level = (unsigned char)litryn_column_at(bytes, &columns[LITRYN_SCALAR_LEVEL], i),
        .paired = litryn_column_at(bytes, &columns[LITRYN_SCALAR_PAIRED], i) != 0,
        .digits = (litryn_u16)litryn_column_at(bytes, &columns[LITRYN_SCALAR_DIGITS], i)};
    const litryn_u32 script = litryn_column_at(bytes, &columns[LITRYN_SCALAR_SCRIPT], i);
    memcpy(&s.script, &script, sizeof(script));
    return s;
}

static inline litryn_typesetting_grapheme
litryn_stored_grapheme(const unsigned char *bytes, const litryn_column *columns, size_t i)
{
    litryn_typesetting_grapheme g = {
        .logical_start = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_START], i),
        .logical_length = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_LENGTH], i),
        .first_scalar = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_SCALAR], i),
        .scalar_count = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_SCALARS], i),
        .hard_break = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_BREAK], i) != 0,
        .language_count = litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_LANGUAGE], i)};
    const litryn_u32 face[2] = {litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_FACE], i),
                                litryn_column_at(bytes, &columns[LITRYN_GRAPHEME_FACE + 1], i)};
    memcpy(&g.face.value, face, sizeof(face));
    return g;
}

static inline litryn_typesetting_glyph litryn_stored_glyph(const unsigned char *bytes,
                                                           const litryn_column *columns, size_t i)
{
    return (litryn_typesetting_glyph){
        .glyph = litryn_column_at(bytes, &columns[LITRYN_GLYPH_ID], i),
        .x_advance = (int32_t)litryn_column_at(bytes, &columns[LITRYN_GLYPH_X_ADVANCE], i),
        .y_advance = (int32_t)litryn_column_at(bytes, &columns[LITRYN_GLYPH_Y_ADVANCE], i),
        .x_offset = (int32_t)litryn_column_at(bytes, &columns[LITRYN_GLYPH_X_OFFSET], i),
        .y_offset = (int32_t)litryn_column_at(bytes, &columns[LITRYN_GLYPH_Y_OFFSET], i),
        .flags = litryn_column_at(bytes, &columns[LITRYN_GLYPH_FLAGS], i),
        .cluster = litryn_column_at(bytes, &columns[LITRYN_GLYPH_CLUSTER], i)};
}

static inline litryn_typesetting_cluster
litryn_stored_cluster(const unsigned char *bytes, const litryn_column *columns, size_t i)
{
    return (litryn_typesetting_cluster){
        .run = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_RUN], i),
        .logical_start = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_START], i),
        .logical_length = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_LENGTH], i),
        .first_glyph = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_GLYPH], i),
        .glyph_count = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_GLYPHS], i),
        .flags = litryn_column_at(bytes, &columns[LITRYN_CLUSTER_FLAGS], i)};
}

/* Glyphs that stand together, from one on, their numbers as they are stored; no bytes for none. */
typedef struct litryn_glyph_span
{
    const unsigned char *bytes;
    const litryn_column *columns;
    size_t first;
} litryn_glyph_span;

static inline litryn_typesetting_glyph litryn_glyph_span_at(const litryn_glyph_span *g, size_t i)
{
    return litryn_stored_glyph(g->bytes, g->columns, g->first + i);
}

/* An array's. */
static inline litryn_glyph_span litryn_glyph_span_of(const litryn_typesetting_glyph *glyphs)
{
    return (litryn_glyph_span){(const unsigned char *)glyphs, litryn_typesetting_array_columns, 0};
}

/* One row's records as a view numbers them. */
typedef struct litryn_typesetting_piece
{
    /* Where each kind's columns read, the row's record of each at first[k] in the view. */
    const unsigned char *bytes[LITRYN_TYPESETTING_KINDS];
    const litryn_column *columns;
    /* The view's numbers of its records of each kind: [first, end). */
    size_t first[LITRYN_TYPESETTING_KINDS], end[LITRYN_TYPESETTING_KINDS];
    /* What a stored number adds to become the view's, of each kind, of runs, of logical
     * offsets and of items. Sums wrap to each number's width. */
    size_t delta[LITRYN_TYPESETTING_KINDS];
    size_t runs, logical, items;
    const litryn_typesetting_packed *packed; /* The row's, where it is one. */
} litryn_typesetting_piece;

/* A row where a reader last stood, and its piece; no row while the piece is empty. */
typedef struct litryn_typesetting_stand
{
    litryn_blocks_place place;
    litryn_typesetting_piece piece;
} litryn_typesetting_stand;

/* Where the last reads of a view stood: a row for each kind of record, for runs, for paragraphs and
 * for what later stages made of the rows, and the last two runs and paragraphs. A read near the
 * last one costs a constant. */
typedef struct litryn_typesetting_near
{
    litryn_typesetting_stand rows[LITRYN_TYPESETTING_KINDS + 2];
    litryn_blocks_place made;
    litryn_typesetting_run_view run[2];
    litryn_typesetting_paragraph paragraph[2];
    litryn_typesetting_context context;
    unsigned char runs, paragraphs; /* How many of the two are held, and the last one's place. */
    unsigned char last_run, last_paragraph;
} litryn_typesetting_near;

typedef struct litryn_typesetting_view
{
    const litryn_text_itemization *itemization;
    size_t paragraph_count;
    size_t run_count;
    bool has_caps, has_first_lines; /* A paragraph has a drop cap, or a styled first line. */
    size_t scalar_count, grapheme_count, glyph_count, cluster_count;
    /* The rows in order (litryn_shape_row): read the records through the accessors below. */
    const litryn_blocks *rows;
    /* Optional, where its reads stood: its result's, or its reader's own. */
    litryn_typesetting_near *near;
    /* Instead of rows, the one piece of a view over records of no shaping. */
    const litryn_typesetting_piece *only;
    const litryn_u64 *faces; /* The faces its runs may have (litryn_typesetting_next_face). */
    size_t face_count;
    const litryn_tab_table *tab_lists; /* The lists its tabs' runs name, */
    /* and the glyphs its numbers' digits do: litryn_typesetting_digit_glyphs, and their
     * litryn_typesetting_digit_pair. */
    const litryn_vector *digits, *digit_pairs;
} litryn_typesetting_view;

/* The glyphs that show a digit read where the text is shown; NULL for other text. */
static inline const litryn_typesetting_digit_glyphs *
litryn_typesetting_digits_of(const litryn_typesetting_view *v, const litryn_typesetting_scalar *s)
{
    return s->digits ? (const litryn_typesetting_digit_glyphs *)v->digits->data + (s->digits - 1)
                     : NULL;
}

/* Run i, in the view's numbering, 0 <= i < run_count. */
litryn_typesetting_run_view litryn_typesetting_run_at(const litryn_typesetting_view *, size_t i);
/* Its record alone, for a reader of many that asks neither where they stand nor where they end. */
const litryn_typesetting_run *litryn_typesetting_run_record(const litryn_typesetting_view *,
                                                            size_t i);

/* Whether run i + 1 is joined with run i (litryn_typesetting_run.joined). */
bool litryn_typesetting_joins_next(const litryn_typesetting_view *, size_t i);

/* The context of run i. */
litryn_typesetting_context litryn_typesetting_context_at(const litryn_typesetting_view *, size_t i);

/* The next face some run has, from *at on, which starts at zero and is left past it: each once, in
 * no order that a caller may use. False when there is none left. */
bool litryn_typesetting_next_face(const litryn_typesetting_view *, size_t *at,
                                  litryn_typesetting_face *out);

/* First cluster whose logical start is at least byte, or cluster_count. */
size_t litryn_typesetting_cluster_lower(const litryn_typesetting_view *, size_t byte);
/* The same of the scalars. */
size_t litryn_typesetting_scalar_lower(const litryn_typesetting_view *, size_t byte);
/* The same of a run's clusters: its first for a byte before it, the one past its last where none
 * of them starts so late. */
size_t litryn_typesetting_run_cluster_lower(const litryn_typesetting_view *,
                                            const litryn_typesetting_run_view *run, size_t byte);
/* Where rule L1 (UAX #9) gives the text from `from` to `to`, which a line's end or a tab ends, its
 * paragraph's level: from the first of its last spaces and isolates on, the invisible controls
 * after them with them; `to` where it ends otherwise. *keeps: a character before that keeps its
 * level. */
size_t litryn_typesetting_reset_start(const litryn_typesetting_view *, size_t from, size_t to,
                                      bool *keeps);
/* Whether the characters from `scalar` on are exactly a cluster's: one, or several of text (a
 * ligature's letters). */
bool litryn_typesetting_cluster_whole(const litryn_typesetting_view *, size_t scalar,
                                      const litryn_typesetting_cluster *);
/* The run holding byte, or the first after it, or run_count. */
size_t litryn_typesetting_run_lower(const litryn_typesetting_view *, size_t byte);
/* The grapheme at a boundary, grapheme_count at the end of the text,
 * SIZE_MAX inside a grapheme or past the text. Count each comparison
 * with a grapheme start when probes is non-null. */
size_t litryn_typesetting_grapheme_boundary(const litryn_typesetting_view *, size_t byte,
                                            size_t *probes);

/* Paragraph i, 0 <= i < paragraph_count. */
litryn_typesetting_paragraph litryn_typesetting_paragraph_at(const litryn_typesetting_view *,
                                                             size_t i);

/* Where paragraph i starts, and what is held at its start: without where it ends, which is another
 * place to find. */
typedef struct litryn_typesetting_start
{
    size_t logical_start, first_run;
    unsigned char base_level;
    const litryn_paragraph_result *const
        *results; /* A paragraph's (litryn_typesetting_paragraph). */
} litryn_typesetting_start;

litryn_typesetting_start litryn_typesetting_start_at(const litryn_typesetting_view *, size_t i);

/* A paragraph's drop cap: its runs, [*first, *end), empty without one. */
void litryn_typesetting_cap_runs(const litryn_typesetting_view *,
                                 const litryn_typesetting_paragraph *, size_t *first, size_t *end);

/* The first run from i on in a face layout tells of (LITRYN_TYPESETTING_FACE_TOLD), run_count for
 * none: what lies between is not read. */
size_t litryn_typesetting_next_told(const litryn_typesetting_view *, size_t i);

/* Moves a reader, or a stand with place.run == NULL, to the row holding record i. */
void litryn_typesetting_stand_at(const litryn_typesetting_view *, litryn_typesetting_stand *s,
                                 unsigned kind, size_t i);

static inline bool litryn_typesetting_piece_holds(const litryn_typesetting_piece *p, unsigned kind,
                                                  size_t i)
{
    return i >= p->first[kind] && i < p->end[kind];
}

/* The piece holding the view's record i of a kind; i is in range (the caller checks against the
 * view's count). The view keeps its position until its next read of this kind. Without
 * that cache, own is scratch space and need not be initialized. */
static inline const litryn_typesetting_piece *
litryn_typesetting_seek(const litryn_typesetting_view *v, litryn_typesetting_stand *own,
                        unsigned kind, size_t i)
{
    if (v->near)
    {
        own = &v->near->rows[kind];
        if (litryn_typesetting_piece_holds(&own->piece, kind, i))
        {
            return &own->piece;
        }
    }
    else
    {
        own->place.run = NULL;
    }
    litryn_typesetting_stand_at(v, own, kind, i);
    return &own->piece;
}

/* A reader of one kind's records with a place of its own, for a walk beside others: it seeks a
 * piece only when a record lies outside the last one. */
typedef struct litryn_typesetting_reader
{
    const litryn_typesetting_view *view;
    litryn_typesetting_stand stand;
    unsigned kind;
} litryn_typesetting_reader;

static inline litryn_typesetting_reader litryn_typesetting_read(const litryn_typesetting_view *v,
                                                                unsigned kind)
{
    return (litryn_typesetting_reader){.view = v, .kind = kind};
}

/* The piece holding record i (in range) of the reader's kind, until its next read. */
static inline const litryn_typesetting_piece *
litryn_typesetting_reader_piece(litryn_typesetting_reader *r, size_t i)
{
    if (!litryn_typesetting_piece_holds(&r->stand.piece, r->kind, i))
    {
        litryn_typesetting_stand_at(r->view, &r->stand, r->kind, i);
    }
    return &r->stand.piece;
}

/* Record i of each kind numbered as the view numbers it, from the piece holding it: a loop over
 * records seeks a piece once and reads the records up to its end. */
static inline litryn_typesetting_scalar
litryn_typesetting_scalar_in(const litryn_typesetting_piece *p, size_t i)
{
    litryn_typesetting_scalar s = litryn_stored_scalar(
        p->bytes[LITRYN_TYPESETTING_SCALARS], p->columns, i - p->first[LITRYN_TYPESETTING_SCALARS]);
    s.logical_start = (litryn_u32)(s.logical_start + p->logical);
    s.item = (litryn_u32)(s.item + p->items);
    s.grapheme = (litryn_u32)(s.grapheme + p->delta[LITRYN_TYPESETTING_GRAPHEMES]);
    return s;
}

static inline litryn_typesetting_grapheme
litryn_typesetting_grapheme_in(const litryn_typesetting_piece *p, size_t i)
{
    litryn_typesetting_grapheme g =
        litryn_stored_grapheme(p->bytes[LITRYN_TYPESETTING_GRAPHEMES], p->columns,
                               i - p->first[LITRYN_TYPESETTING_GRAPHEMES]);
    g.logical_start = (litryn_u32)(g.logical_start + p->logical);
    g.first_scalar = (litryn_u32)(g.first_scalar + p->delta[LITRYN_TYPESETTING_SCALARS]);
    const size_t left = p->end[LITRYN_TYPESETTING_GRAPHEMES] - i;
    if (g.language_count > left)
    {
        g.language_count = (litryn_u32)left;
    }
    return g;
}

static inline litryn_typesetting_glyph
litryn_typesetting_glyph_in(const litryn_typesetting_piece *p, size_t i)
{
    litryn_typesetting_glyph g = litryn_stored_glyph(
        p->bytes[LITRYN_TYPESETTING_GLYPHS], p->columns, i - p->first[LITRYN_TYPESETTING_GLYPHS]);
    g.cluster = (litryn_u32)(g.cluster + p->delta[LITRYN_TYPESETTING_CLUSTERS]);
    return g;
}

static inline litryn_typesetting_cluster
litryn_typesetting_cluster_in(const litryn_typesetting_piece *p, size_t i)
{
    litryn_typesetting_cluster c =
        litryn_stored_cluster(p->bytes[LITRYN_TYPESETTING_CLUSTERS], p->columns,
                              i - p->first[LITRYN_TYPESETTING_CLUSTERS]);
    c.run = (litryn_u32)(c.run + p->runs);
    c.logical_start = (litryn_u32)(c.logical_start + p->logical);
    c.first_glyph = (litryn_u32)(c.first_glyph + p->delta[LITRYN_TYPESETTING_GLYPHS]);
    return c;
}

/* Record i of each kind numbered as the view numbers it. */
static inline litryn_typesetting_scalar
litryn_typesetting_scalar_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_stand own;
    return litryn_typesetting_scalar_in(
        litryn_typesetting_seek(v, &own, LITRYN_TYPESETTING_SCALARS, i), i);
}

static inline litryn_typesetting_grapheme
litryn_typesetting_grapheme_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_stand own;
    return litryn_typesetting_grapheme_in(
        litryn_typesetting_seek(v, &own, LITRYN_TYPESETTING_GRAPHEMES, i), i);
}

static inline litryn_typesetting_glyph litryn_typesetting_glyph_at(const litryn_typesetting_view *v,
                                                                   size_t i)
{
    litryn_typesetting_stand own;
    return litryn_typesetting_glyph_in(
        litryn_typesetting_seek(v, &own, LITRYN_TYPESETTING_GLYPHS, i), i);
}

static inline litryn_typesetting_cluster
litryn_typesetting_cluster_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_stand own;
    return litryn_typesetting_cluster_in(
        litryn_typesetting_seek(v, &own, LITRYN_TYPESETTING_CLUSTERS, i), i);
}

/* Glyphs from i to the end of its piece. A cluster's glyphs are in one piece, a run may span
 * several. Read adjusted cluster numbers through litryn_typesetting_glyph_at. */
static inline litryn_glyph_span litryn_typesetting_glyphs(const litryn_typesetting_view *v,
                                                          size_t i)
{
    litryn_typesetting_stand own;
    const litryn_typesetting_piece *p =
        litryn_typesetting_seek(v, &own, LITRYN_TYPESETTING_GLYPHS, i);
    return (litryn_glyph_span){p->bytes[LITRYN_TYPESETTING_GLYPHS], p->columns,
                               i - p->first[LITRYN_TYPESETTING_GLYPHS]};
}

/* Optional private service. Borrows itemization through destruction, which borrows
 * typography/authored. Result owns all derived arrays; no source/CST/backend token
 * survives. Inputs and callback contexts must remain alive and immutable during
 * the operation. Callbacks may not reenter/mutate this operation, keep sink pointers,
 * or leave returned font tokens invalid before their shape call. Equal face IDs
 * promise interchangeable tokens for coalescing. No global callbacks/allocator.
 * Operational error leaves *out untouched; semantic refusal publishes no result.
 * SheenBidi internal default allocations are outside caller failure injection. */
litryn_result litryn_typesetting_shape(litryn_allocator allocator,
                                       const litryn_typesetting_request *request,
                                       litryn_typesetting_report *out);
/* `probed`, a retained result of this very request, with first lines of its probes chosen (one a
 * paragraph, in order): those paragraphs alone are shaped again, and no other is compared. One is a
 * probe again, more of its opening styled, where none was chosen in the text styled or where what
 * follows that text could change what the choice read. The report states what changed since
 * `probed`; a next result may be made from this one as from `probed`. */
litryn_result litryn_typesetting_choose(litryn_allocator allocator,
                                        const litryn_typesetting_request *request,
                                        const litryn_typesetting_result *probed,
                                        const litryn_typesetting_first_line *chosen, size_t count,
                                        litryn_typesetting_report *out);
void litryn_typesetting_destroy(litryn_typesetting_result *result);
/* A shaping chunk (litryn_typesetting_piece.chunk) held by one more owner, which keeps its
 * records until that owner lets it go: for a composition reading its clusters and glyphs there. */
void litryn_typesetting_chunk_hold(const void *held);
void litryn_typesetting_chunk_let_go(const void *held);
/* Names a retained result among those its caller keeps analyses of
 * (litryn_typesetting_request.first_generation). */
litryn_u64 litryn_typesetting_generation(const litryn_typesetting_result *result);
/* Every record equal, field by field: the check of a result made from another against a cold
 * one. */
bool litryn_typesetting_equal(const litryn_typesetting_result *a,
                              const litryn_typesetting_result *b);
litryn_result litryn_typesetting_get(const litryn_typesetting_result *result,
                                     litryn_typesetting_view *out);
/* Scalars [first, first + count) of a view with its numbers, as one array: `out` (of
 * litryn_typesetting_scalar) holds them alone. */
litryn_result litryn_typesetting_scalars_read(const litryn_typesetting_view *view, size_t first,
                                              size_t count, litryn_vector *out);
/* Whether text set outside a paragraph (a placed SVG's run of text) is one shaping
 * run: *single true when its `count` scalars are one left-to-right run (every bidi level 0, no
 * paragraph separator) of one script, as paragraph analysis finds scripts (common and inherited
 * characters taking their neighbours'), and *out that script (Zyyy for none). */
litryn_result litryn_typesetting_line_script(const litryn_u32 *scalars, size_t count,
                                             litryn_typesetting_script *out, bool *single);

#endif
