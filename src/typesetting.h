#ifndef LITRYN_TYPESETTING_H
#define LITRYN_TYPESETTING_H

#include "math_layout.h"
#include "tab_align.h"
#include "text_itemize.h"

#define LITRYN_TYPESETTING_UNSAFE_TO_BREAK UINT32_C(1)
#define LITRYN_TYPESETTING_UNSAFE_TO_CONCAT UINT32_C(2)
/* A cluster flag: a tab, a run of its own whose glyph advances nothing; its line sets its
 * advance (LANGUAGE_12 §4). */
#define LITRYN_TYPESETTING_CLUSTER_TAB UINT32_C(4)
/* A cluster flag: a full stop, where a decimal tab stop aligns the text after its tab. */
#define LITRYN_TYPESETTING_CLUSTER_DECIMAL UINT32_C(8)
/* A cluster flag: an inline object (LANGUAGE_12 §5), a run of its own whose glyph advances
 * nothing; its run's object_width is its advance (litryn_typesetting_run). */
#define LITRYN_TYPESETTING_CLUSTER_OBJECT UINT32_C(16)
/* Glyph flags of an inline maths object's cluster (LANGUAGE_12 §12), after its space's glyph: a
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
    LITRYN_TYPESETTING_MIXED_STYLE_GRAPHEME,
    LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
    LITRYN_TYPESETTING_UNSUPPORTED_BIDI_PARAGRAPH_BOUNDARY,
    LITRYN_TYPESETTING_FONT_UNAVAILABLE,
    LITRYN_TYPESETTING_SHAPER_REJECTED,
    LITRYN_TYPESETTING_INVALID_SHAPER_OUTPUT,
    /* Maths (LANGUAGE_12 §12) with no maths face (no family, no MATH table or no provider), or
     * notation its face cannot set (a character it has no glyph for). */
    LITRYN_TYPESETTING_MATH_UNAVAILABLE,
    LITRYN_TYPESETTING_MATH_REFUSED,
    /* Maths whose `math-font` names no declared face, or one with no OpenType MATH table. */
    LITRYN_TYPESETTING_MATH_FONT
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

typedef struct litryn_typesetting_key
{
    litryn_typography_text family, language; /* Ranges in borrowed typography's string pool. */
    litryn_quantity_length size;
    litryn_typography_weight weight;
    litryn_typography_style style;
    /* OpenType features asked on and off (LITRYN_TYPOGRAPHY_FEATURE_* bits); both zero shapes
     * with the face's defaults. */
    litryn_u64 features_on, features_off;
    /* Fixed letter spacing (LANGUAGE_12 §6) as a coefficient of size's em, all zero for none: not
     * a shaping input, but a run has one amount (litryn_fixed_tracking_amount). */
    litryn_quantity_rational tracking;
    /* A prose script's position (LITRYN_TYPOGRAPHY_POSITION_*, LANGUAGE_12 §12), NORMAL for other
     * text. Shaping resolves it once per script and face: with the face's superior or inferior
     * glyphs (a FEATURE_SUPS, SUBS or SINF bit in features_on, shift zero), or synthesized (size
     * the script's own, already scaled, and shift nonzero). */
    unsigned char position;
    /* A synthesized script's baseline shift as a coefficient of size, positive up; zero for none.
     * Glyphs move with it; line extents never do (litryn_typesetting_script_shift). */
    litryn_quantity_rational shift;
} litryn_typesetting_key;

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

/* The records' byte offsets, counts and indexes are 32 bits, a representation width (ROADMAP
 * D11): shaping refuses a story past it with LITRYN_ERROR_LIMIT rather than truncate. */
typedef struct litryn_typesetting_scalar
{
    litryn_u32 value; /* Actual logical scalar, including U+000A HardBreak. */
    litryn_u32 logical_start, logical_length, item, grapheme;
    litryn_text_item_kind kind;
    unsigned char level;
    litryn_typesetting_script script;
} litryn_typesetting_scalar;

typedef struct litryn_typesetting_grapheme
{
    litryn_typesetting_face face; /* Meaningful only when !hard_break. */
    litryn_u32 logical_start, logical_length, first_scalar, scalar_count;
    bool hard_break;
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
} litryn_typesetting_font_request;

typedef struct litryn_typesetting_font
{
    bool found;
    litryn_typesetting_face face;
    void *token; /* Borrowed through its shape call, including intervening resolver calls. */
} litryn_typesetting_font;

typedef litryn_result (*litryn_typesetting_resolve_font_fn)(
    void *user, const litryn_typesetting_font_request *request, litryn_typesetting_font *out);

typedef struct litryn_typesetting_shape_request
{
    const unsigned char *utf8; /* Buffer in domain; never raw source spelling. */
    litryn_typesetting_text_domain domain;
    size_t logical_start, logical_length; /* Run byte range in domain. */
    size_t context_start, context_length; /* Contiguous available text in utf8. */
    /* Additional context outside context_start/length, in text order. Borrowed
     * valid UTF-8 slices let transformed input preserve context without flattening it. */
    const litryn_typesetting_text_slice *pre_context, *post_context;
    size_t pre_context_count, post_context_count;
    bool beginning, ending; /* True text/physical-line edges; independent of available context. */
    litryn_typesetting_key key;
    const char *family, *language;
    litryn_typesetting_face face;
    void *font_token;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
} litryn_typesetting_shape_request;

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

/* What sizes a drop cap (LANGUAGE_12 §4): a face's units per em, OS/2 cap height (zero when it
 * has none) and ascent and descent magnitudes, in its design units; and letter spacing's basis
 * (LANGUAGE_12 §6), the advance of the face's own U+0020, zero when it has none. */
typedef struct litryn_typesetting_face_metrics
{
    litryn_u32 units_per_em;
    int64_t cap_height, ascent, descent, space_advance;
    int64_t x_height; /* OS/2 sxHeight, zero when it gives none (`first-baseline: x-height`). */
} litryn_typesetting_face_metrics;

/* Which glyphs a face has for a prose script (LANGUAGE_12 §12): the OpenType feature
 * (LITRYN_TYPOGRAPHY_FEATURE_SUPS for a superscript; SUBS, else SINF, for a subscript) whose GSUB
 * lookups substitute the nominal glyph of every character of `utf8`, the whole script's text,
 * spaces and controls aside; LITRYN_TYPOGRAPHY_FEATURE_COUNT when none does, and the script is
 * synthesized. `position` is LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT or _SUBSCRIPT. */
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

/* A paragraph's strut, nonnegative absolute lengths above and below its baselines. */
typedef struct litryn_typesetting_strut
{
    litryn_quantity_length above, below;
} litryn_typesetting_strut;

typedef litryn_result (*litryn_typesetting_strut_fn)(void *user, size_t paragraph,
                                                     litryn_typesetting_strut *out);

/* First-line styles (LANGUAGE_12 §4): a paragraph whose scope has one
 * (litryn_publishing_paragraph.first_line_context; not a list's marker, an object or an empty
 * line) sets its first line's text in its contexts' twins (litryn_typography_context.first_line).
 * The callback gives what chooses that line's break besides the paragraph's shaping inputs, at
 * most LITRYN_TYPESETTING_FIRST_LINE_WORDS words, signed with them, and the styled bytes from the
 * paragraph's start (the line's end, at most its first segment, which ends after its first hard
 * break), or LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN: an equal paragraph of `previous` is kept with
 * its own, and one shaped now is a probe, its whole first segment styled
 * (litryn_typesetting_paragraph.first_line_probe), for the caller to measure and choose. Without
 * the callback such a paragraph is refused where it starts. */
#define LITRYN_TYPESETTING_FIRST_LINE_WORDS 64u
#define LITRYN_TYPESETTING_FIRST_LINE_NONE SIZE_MAX
#define LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN (SIZE_MAX - 1u)

typedef litryn_result (*litryn_typesetting_first_line_fn)(void *user, size_t paragraph,
                                                          litryn_u64 *words, size_t *word_count,
                                                          size_t *styled);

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
    /* Optional: a retaining result of an earlier call with the same allocator, direction and font
     * callbacks and resources (immutable since). Consumed unless the call returns an error, which
     * leaves it unchanged and the caller's. The longest runs of paragraphs equal to its first and
     * last ones are kept from it, moved and renumbered; only the paragraphs between are shaped.
     * The records equal a cold call's. Between calls a retained result's itemization and its runs'
     * key strings refer to the realization it was made from, which may be gone: read it only as
     * `previous`, never through litryn_typesetting_get, until a call has patched it. */
    litryn_typesetting_result *previous;
    /* The generation (litryn_typesetting_generation) of a new result; a patched `previous` counts
     * on from its own, and a new result made beside `previous` starts above it. A caller keeping
     * analyses by generation across results passes one above every generation it has seen. */
    litryn_u64 first_generation;
    /* Drop caps (LANGUAGE_12 §4): a paragraph's strut, which a cap needs (without it a cap is
     * refused where it stands), and optionally each face's metrics (without them, or where a face
     * has no cap height, 0.7 em, and lines as high as the strut). The strut is signed into each
     * capped paragraph's signature; face metrics are facts of the caller's immutable fonts. */
    litryn_typesetting_strut_fn strut;
    void *strut_user;
    litryn_typesetting_face_metrics_fn face_metrics;
    void *face_metrics_user;
    litryn_typesetting_first_line_fn first_line;
    void *first_line_user;
    /* Optional: without it every prose script is synthesized. Facts of the caller's immutable
     * fonts, as face metrics are. */
    litryn_typesetting_script_glyphs_fn script_glyphs;
    void *script_glyphs_user;
    /* Optional: maths (LANGUAGE_12 §12) is set in the face resolve_font gives for this family at
     * normal weight and style, read through this callback; without them maths is refused where
     * it stands. Facts of the caller's immutable fonts. */
    litryn_typesetting_math_face_fn math_face;
    void *math_face_user;
    const char *math_family; /* Not NUL-terminated. */
    size_t math_family_length;
} litryn_typesetting_request;

typedef struct litryn_typesetting_paragraph
{
    size_t input_paragraph, logical_start, logical_length;
    litryn_typesetting_direction policy;
    unsigned char base_level;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count, first_run, run_count;
    /* Its first line's styled bytes from logical_start (LANGUAGE_12 §4), FIRST_LINE_NONE for
     * none; first_line_probe when they are its whole first segment, shaped for the caller to
     * choose its first line's end (litryn_typesetting_request.first_line). */
    size_t first_line;
    bool first_line_probe;
} litryn_typesetting_paragraph;

typedef struct litryn_typesetting_run
{
    size_t paragraph, logical_start, logical_length;
    size_t context_start, context_length; /* Original Paragraph/HardBreak text context. */
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
    litryn_u32 units_per_em;
    litryn_u32 capabilities; /* CONCAT_SAFETY_VALID certifies absence of UNSAFE_TO_CONCAT. */
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
    /* A tab's run (LANGUAGE_12 §4): its glyph advances nothing, so no additive width counts it;
     * the advance its space had, in design units, measures its default stops. Zero otherwise. */
    int64_t tab_space;
    litryn_tab_stops tab_stops; /* Its paragraph's stops, resolved; only on a tab's run. */
    /* A drop cap's run (LANGUAGE_12 §4): the lines the cap drops; zero otherwise. Its key's size
     * is the cap's, its paragraph's first letters always and only on its first line. The text the
     * cap stands for, whose lines its lines are: the face, units per em and size its letters have
     * on their own (zero otherwise). */
    unsigned char drop_cap;
    litryn_typesetting_face cap_text_face;
    litryn_u32 cap_text_units_per_em;
    litryn_quantity_length cap_text_size;
    /* An inline object's run (LANGUAGE_12 §5): its one cluster (CLUSTER_OBJECT) holds a space's
     * glyph, shaped in its text's font, that advances nothing, so no glyph sum counts it; its
     * width is its advance, kept whole at a line's end, and its height stands above the
     * baseline. It takes no letter spacing, expansion or stretch. Zero otherwise. */
    bool object;
    litryn_quantity_length object_width, object_height;
    /* An inline maths object (LANGUAGE_12 §12): its face the maths face, its cluster's glyphs
     * after its space the layout's (LITRYN_TYPESETTING_GLYPH_MATH and _MATH_RULE), and its depth
     * below the baseline; zero otherwise. */
    bool math;
    litryn_quantity_length object_depth;
    /* Inline maths with breaks (math_parse.h) is a run per piece and per space between two, each
     * its own U+FFFC: its extent within the whole formula's box, math_start to math_end from the
     * box's origin, exact (object_width is their difference). Its glyphs' offsets stay the whole
     * box's, so a consumer places them from where the box's origin would be: each end is rounded
     * once, the piece's advance the difference, so pieces side by side are the whole box. A space
     * (math_gap) holds no glyph after its space's and is discarded where its line breaks after
     * it; math_penalty is that break's (TeX's units, 500 or 700). Zero otherwise. */
    litryn_quantity_length math_start, math_end;
    bool math_gap;
    litryn_u32 math_penalty;
} litryn_typesetting_run;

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
    size_t paragraphs, logical_bytes, scalars, graphemes, bidi_runs, script_runs;
    size_t fallback_calls, shape_runs, shaper_calls, glyphs, clusters, peak_paragraph_scalars;
    size_t kept_paragraphs;   /* From `previous`, not shaped (nor counted above). */
    size_t first_line_probes; /* Shaped as first-line probes (litryn_typesetting_request). */
} litryn_typesetting_work;

typedef struct litryn_typesetting_report
{
    litryn_typesetting_outcome outcome;
    litryn_typesetting_result *result;
    size_t paragraph, logical_start, logical_length; /* Failure location, NONE if absent. */
    litryn_typesetting_work work;
    /* When work.kept_paragraphs is nonzero, `result` is `previous` patched: its first `front` and
     * last `back` paragraphs are its `was` paragraphs' first and last ones, renumbered; the
     * paragraphs between were shaped. Analyses of `previous` made at `previous_generation`
     * (litryn_typesetting_generation) may keep the same paragraphs. */
    size_t front, back, was;
    litryn_u64 previous_generation;
} litryn_typesetting_report;

typedef struct litryn_typesetting_view
{
    const litryn_text_itemization *itemization;
    const litryn_typesetting_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_typesetting_scalar *scalars;
    size_t scalar_count;
    const litryn_typesetting_grapheme *graphemes;
    size_t grapheme_count;
    const litryn_typesetting_run *runs;
    size_t run_count;
    const litryn_typesetting_glyph *glyphs;
    size_t glyph_count;
    const litryn_typesetting_cluster *clusters;
    size_t cluster_count;
} litryn_typesetting_view;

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
void litryn_typesetting_destroy(litryn_typesetting_result *result);
/* Counts the patches of a retained result: one more each time a call patches it. */
litryn_u64 litryn_typesetting_generation(const litryn_typesetting_result *result);
/* Paragraph i's signature in a retained result (what shaping and the line search key a paragraph
 * by, exactly): false when the result is not retained or has no paragraph i. */
bool litryn_typesetting_signature(const litryn_typesetting_result *result, size_t i,
                                  const unsigned char **bytes, size_t *length);
/* Every record equal, field by field: the check of a patched result against a cold one. */
bool litryn_typesetting_equal(const litryn_typesetting_result *a,
                              const litryn_typesetting_result *b);
litryn_result litryn_typesetting_get(const litryn_typesetting_result *result,
                                     litryn_typesetting_view *out);

#endif
