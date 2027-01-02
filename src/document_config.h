#ifndef LITRYN_DOCUMENT_CONFIG_H
#define LITRYN_DOCUMENT_CONFIG_H
#include "protrusion_table.h"
#include "publishing.h"
#include "quantity.h"

typedef enum litryn_document_config_outcome
{
    LITRYN_DOCUMENT_CONFIG_RESOLVED,
    LITRYN_DOCUMENT_CONFIG_STRUCTURE,
    LITRYN_DOCUMENT_CONFIG_UNSUPPORTED,
    LITRYN_DOCUMENT_CONFIG_TYPE,
    LITRYN_DOCUMENT_CONFIG_CONFLICT,
    LITRYN_DOCUMENT_CONFIG_MISSING,
    LITRYN_DOCUMENT_CONFIG_GEOMETRY,
    LITRYN_DOCUMENT_CONFIG_BOUNDS
} litryn_document_config_outcome;

typedef struct litryn_document_config
{
    litryn_document_config_outcome outcome;
    litryn_authored_handle subject, declaration, content;
    /* `style: name`, the style the document's own builds on; the publishing graph resolves it.
     * The `\\document` call is itself the document's style: its text, paragraph and composition
     * properties (LANGUAGE §6). */
    litryn_authored_handle style_binding, style_value;
    size_t options, source_bytes;
} litryn_document_config;

/* Current single-source association; allocation-free bounded outer dispatch. With a publishing
 * graph, which may be NULL, what that left out is passed over as if it were not written (LANGUAGE
 * "Problems and their stand-ins").
 * Operational failure leaves output untouched. Semantic refusal publishes handles
 * only; borrowed source/authored owners must remain alive during this call. */
litryn_result litryn_document_config_collect(const litryn_source *, litryn_source_id,
                                             const litryn_authored_result *,
                                             const litryn_publishing *, litryn_flow_budget *,
                                             litryn_document_config *);

/* Without a publishing graph, the document's style read from this source alone: the `\\document`
 * call, then the root `\\style` call its `style:` names and that style's local bases, leaf first,
 * of any length, into `chain` (a vector of litryn_authored_handle, emptied first). Empty without a
 * `\\document`, when `style:` names a style this source does not declare (a library's), which only
 * the graph resolves, or for a cycle, which the graph reports. Each step is charged to `budget`. */
litryn_result litryn_document_style_local_chain(const litryn_source *, litryn_source_id,
                                                const litryn_authored_result *,
                                                const litryn_document_config *,
                                                litryn_flow_budget *, litryn_vector *chain);

/* Explicit publishing-only root defaults. Requires the exact admitted graph and
 * selected story association. The ordinary collector still refuses layout. */
litryn_result litryn_document_config_publishing(const litryn_source *, litryn_source_id,
                                                const litryn_authored_result *,
                                                litryn_flow_budget *, const litryn_publishing *,
                                                size_t story, litryn_document_config *);

/* Source-only document-default language query. Local style suppliers are not traversed or
 * changed. The tag is held whole, however long: `text` is the allocator's, `length` bytes (NULL
 * when empty), until litryn_document_language_destroy. */
typedef struct litryn_document_language
{
    litryn_document_config_outcome outcome;
    bool present;
    litryn_authored_handle value;
    litryn_authored_origin origin;
    litryn_allocator allocator;
    unsigned char *text;
    size_t length;
} litryn_document_language;

/* Gives back its text and leaves it empty. */
void litryn_document_language_destroy(litryn_document_language *);

/* The document's language: the nearest `language` along its style's chain, read through the
 * publishing graph (a library style's has no editable origin). A failure leaves *out empty. */
litryn_result litryn_document_language_resolve(litryn_allocator, const litryn_source *,
                                               litryn_source_id, const litryn_authored_result *,
                                               const litryn_document_config *,
                                               const litryn_publishing *, litryn_flow_budget *,
                                               litryn_document_language *);

typedef enum litryn_page_property
{
    LITRYN_PAGE_WIDTH,
    LITRYN_PAGE_HEIGHT,
    LITRYN_PAGE_TOP,
    LITRYN_PAGE_RIGHT,
    LITRYN_PAGE_BOTTOM,
    LITRYN_PAGE_LEFT,
    LITRYN_PAGE_PROPERTY_COUNT
} litryn_page_property;

typedef struct litryn_page_spec
{
    bool present;
    litryn_quantity_length values[LITRYN_PAGE_PROPERTY_COUNT];
    litryn_authored_origin origins[LITRYN_PAGE_PROPERTY_COUNT];
    unsigned specified;
} litryn_page_spec;

/* Checks exact geometry independently of native quantization. */
litryn_result litryn_page_spec_validate(const litryn_page_spec *);

/* Closed source-owned behavioral settings. No optional layout dependency.
 * Justification has three range records that merge by name (LANGUAGE §6): word spacing,
 * glyph scaling and letter spacing, each `(min:, desired:, max:)`; a part writes only itself, and
 * every resolved record keeps min <= desired <= max. Every line is set at the desired values; a
 * justified line then adjusts within min and max. Optical margin alignment (protrusion) accepts
 * off or on; `protrusion-amounts` is a list of entries replaced whole, never merged. */
typedef enum litryn_composition_field
{
    LITRYN_COMPOSITION_ALIGNMENT,
    LITRYN_COMPOSITION_HYPHENATION,
    LITRYN_COMPOSITION_WORD_SPACING,
    LITRYN_COMPOSITION_WORD_SPACING_MIN,
    LITRYN_COMPOSITION_WORD_SPACING_DESIRED,
    LITRYN_COMPOSITION_WORD_SPACING_MAX,
    LITRYN_COMPOSITION_GLYPH_SCALING,
    LITRYN_COMPOSITION_GLYPH_SCALING_MIN,
    LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED,
    LITRYN_COMPOSITION_GLYPH_SCALING_MAX,
    LITRYN_COMPOSITION_LETTER_SPACING,
    LITRYN_COMPOSITION_LETTER_SPACING_MIN,
    LITRYN_COMPOSITION_LETTER_SPACING_DESIRED,
    LITRYN_COMPOSITION_LETTER_SPACING_MAX,
    LITRYN_COMPOSITION_PROTRUSION,
    LITRYN_COMPOSITION_SCORING,
    LITRYN_COMPOSITION_LINE_PENALTY,
    LITRYN_COMPOSITION_AUTOMATIC_PENALTY,
    LITRYN_COMPOSITION_DIRECTION, /* `direction` (LANGUAGE §6): 1 ltr, 2 rtl. */
    LITRYN_COMPOSITION_COMPOSER,  /* `composer` (LANGUAGE §6): 0 paragraph, 1 line. */
    /* `protrusion-amounts` (LANGUAGE §6): a list, its value in a spec its table's digest. */
    LITRYN_COMPOSITION_PROTRUSION_AMOUNTS,
    LITRYN_COMPOSITION_FIELD_COUNT
} litryn_composition_field;

/* A paragraph's writing direction (LANGUAGE §6): from its text (its first strong character, as
 * the Unicode bidi algorithm reads it) unless a `direction` is written. */
typedef enum litryn_composition_direction
{
    LITRYN_COMPOSITION_FROM_TEXT,
    LITRYN_COMPOSITION_LTR,
    LITRYN_COMPOSITION_RTL
} litryn_composition_direction;

/* How a paragraph's lines are chosen (LANGUAGE §6 `composer`): paragraph-wide, the default, or
 * line by line. */
typedef enum litryn_composer
{
    LITRYN_COMPOSER_PARAGRAPH,
    LITRYN_COMPOSER_LINE
} litryn_composer;

typedef enum litryn_composition_placement
{
    LITRYN_COMPOSITION_PLACE_START, /* The paragraph's writing direction decides the edge. */
    LITRYN_COMPOSITION_PLACE_CENTER,
    LITRYN_COMPOSITION_PLACE_END,
    /* `full-justify`: no line is left unjustified, the last and each before a `\newline` justified
     * too; one that cannot fill its measure stays at the start. */
    LITRYN_COMPOSITION_PLACE_JUSTIFIED,
    /* `align: outside` and `inside` (LANGUAGE "Inside and outside"): the edge away from the
     * binding, or at it, by the spec's `left_page`. */
    LITRYN_COMPOSITION_PLACE_OUTSIDE,
    LITRYN_COMPOSITION_PLACE_INSIDE,
    LITRYN_COMPOSITION_PLACE_LEFT, /* The column's own sides, whatever the writing direction. */
    LITRYN_COMPOSITION_PLACE_RIGHT,
    /* A header's and a footer's built-in look (LANGUAGE "Headers and footers"): the centre, or
     * the start in a paragraph holding a tab, which itemization decides by its text. */
    LITRYN_COMPOSITION_PLACE_PARTS
} litryn_composition_placement;

typedef struct litryn_composition_spec
{
    bool present, optimized, justify, hyphenation, protrusion;
    /* Whether a supplier wrote the automatic hyphen penalty (scoring[1]), as a resolution's
     * `specified` records each field; where none did, scoring[1] is its default by alignment
     * (litryn_composition_settle). */
    bool hyphen_penalty_written;
    /* With OUTSIDE or INSIDE: its text stands on a left page, whose outside is the left edge. */
    bool left_page;
    /* Its text stands in a frame as wide as its widest line (LANGUAGE "Auto-size frames"): no
     * alignment justifies there. */
    bool fitted;
    litryn_composition_placement placement; /* Where an unjustified line sits in its measure. */
    litryn_composition_direction direction;
    litryn_composer composer;
    /* Line penalty and automatic hyphen penalty, nonnegative exact integers, each at most
     * 1,000,000. The formula's other terms follow from them (TEXT_COMPOSITION "Scoring"). */
    unsigned scoring[2];
    /* Each range's absolute min, desired and max (LITRYN_RANGE_MIN, _DESIRED, _MAX): word spacing
     * in whole percents of a space's natural advance (50% to 200%), glyph scaling in parts per
     * million of a glyph's advance (98% to 102%), letter spacing in hundredths of a percent of the
     * face's own U+0020 advance, unexpanded (-5% to 5%). A valid spec has min <= desired <= max.
     * A range whose min and max equal its desired value adjusts nothing. Word and letter spacing
     * fit 16 bits, so the spec is no larger than its parts need. */
    litryn_i16 word_spacing[3], letter_spacing[3];
    litryn_i32 glyph_scaling[3];
    /* Its `protrusion-amounts` table's digest (litryn_protrusion_digest), 0 for none: the table
     * is held in its resolver's store (litryn_composition_amounts_intern) and compared by it. */
    litryn_u64 protrusion_amounts;
} litryn_composition_spec;

enum
{
    LITRYN_RANGE_MIN,
    LITRYN_RANGE_DESIRED,
    LITRYN_RANGE_MAX
};

/* Where an unjustified line of a paragraph of this spec sits, START, CENTER or END, in a
 * paragraph right to left or not; JUSTIFIED leaves one that cannot fill its measure at the start.
 */
static inline litryn_composition_placement
litryn_composition_line_placement(const litryn_composition_spec *s, bool right_to_left)
{
    switch (s->placement)
    {
        case LITRYN_COMPOSITION_PLACE_OUTSIDE:
        case LITRYN_COMPOSITION_PLACE_INSIDE:
        case LITRYN_COMPOSITION_PLACE_LEFT:
        case LITRYN_COMPOSITION_PLACE_RIGHT:
        {
            const bool by_page = s->placement <= LITRYN_COMPOSITION_PLACE_INSIDE;
            const bool right =
                by_page ? (s->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE) != s->left_page
                        : s->placement == LITRYN_COMPOSITION_PLACE_RIGHT;
            return right != right_to_left ? LITRYN_COMPOSITION_PLACE_END
                                          : LITRYN_COMPOSITION_PLACE_START;
        }
        case LITRYN_COMPOSITION_PLACE_CENTER:
        case LITRYN_COMPOSITION_PLACE_END:
            return s->placement;
        case LITRYN_COMPOSITION_PLACE_PARTS:
            return LITRYN_COMPOSITION_PLACE_CENTER;
        default:
            return LITRYN_COMPOSITION_PLACE_START;
    }
}

/* A valid range's distances from its desired value up to its max and down to its min, in its own
 * unit: the capacities justification measures from the desired value. `range` is a spec's array. */
#define LITRYN_RANGE_STRETCH(range) \
    ((unsigned)((long)(range)[LITRYN_RANGE_MAX] - (long)(range)[LITRYN_RANGE_DESIRED]))
#define LITRYN_RANGE_SHRINK(range) \
    ((unsigned)((long)(range)[LITRYN_RANGE_DESIRED] - (long)(range)[LITRYN_RANGE_MIN]))

/* Whether two specs are the same, field by field: a spec's padding is never written, so its bytes
 * may differ where every field is equal. */
static inline bool litryn_composition_spec_same(const litryn_composition_spec *a,
                                                const litryn_composition_spec *b)
{
    bool same =
        a->present == b->present && a->optimized == b->optimized && a->justify == b->justify &&
        a->hyphenation == b->hyphenation && a->protrusion == b->protrusion &&
        a->hyphen_penalty_written == b->hyphen_penalty_written && a->left_page == b->left_page &&
        a->fitted == b->fitted && a->placement == b->placement && a->direction == b->direction &&
        a->composer == b->composer && a->scoring[0] == b->scoring[0] &&
        a->scoring[1] == b->scoring[1] && a->protrusion_amounts == b->protrusion_amounts;
    for (size_t i = 0; same && i < 3; ++i)
    {
        same = a->word_spacing[i] == b->word_spacing[i] &&
               a->letter_spacing[i] == b->letter_spacing[i] &&
               a->glyph_scaling[i] == b->glyph_scaling[i];
    }
    return same;
}

/* Whether a paragraph with this spec scales glyphs or spaces letters to justify: justified, with
 * a range. */
static inline bool litryn_composition_scales_glyphs(const litryn_composition_spec *s)
{
    return s->justify && s->glyph_scaling[LITRYN_RANGE_MIN] != s->glyph_scaling[LITRYN_RANGE_MAX];
}

static inline bool litryn_composition_spaces_letters(const litryn_composition_spec *s)
{
    return s->justify && s->letter_spacing[LITRYN_RANGE_MIN] != s->letter_spacing[LITRYN_RANGE_MAX];
}

/* Whether some desired value is not its default (100%, 100%, 0%): then every line of the
 * paragraph, justified or not, is set with it. */
static inline bool litryn_composition_desired(const litryn_composition_spec *s)
{
    return s->word_spacing[LITRYN_RANGE_DESIRED] != 100 ||
           s->glyph_scaling[LITRYN_RANGE_DESIRED] != 1000000 ||
           s->letter_spacing[LITRYN_RANGE_DESIRED] != 0;
}

/* Who supplies a composition field; the values are the editor wire's (a field's scope). */
typedef enum litryn_composition_scope
{
    LITRYN_COMPOSITION_ENGINE_SCOPE = 0,
    LITRYN_COMPOSITION_DOCUMENT_SCOPE = 1,
    LITRYN_COMPOSITION_PARAGRAPH_SCOPE = 3,
    LITRYN_COMPOSITION_LOCAL_SCOPE = 4,
    /* An enclosing paragraph scope's style or own options (LANGUAGE §6 step 4): nearer than
     * the document, farther than the paragraph's own style (litryn_composition_scope_nearness). */
    LITRYN_COMPOSITION_ENCLOSING_SCOPE = 5,
    LITRYN_COMPOSITION_SCOPE_COUNT /* Bounds a scope's value (2 is no scope: a text owner takes
                                    * no style, LANGUAGE §6). */
} litryn_composition_scope;

/* How many scopes supply a field, ranked by litryn_composition_scope_nearness. */
#define LITRYN_COMPOSITION_SCOPE_RANKS 5u

/* The scope of rank `rank` (below LITRYN_COMPOSITION_SCOPE_RANKS) from the nearest supplier, 0,
 * to the farthest. */
static inline litryn_composition_scope litryn_composition_scope_nearness(size_t rank)
{
    static const litryn_composition_scope order[LITRYN_COMPOSITION_SCOPE_RANKS] = {
        LITRYN_COMPOSITION_LOCAL_SCOPE, LITRYN_COMPOSITION_PARAGRAPH_SCOPE,
        LITRYN_COMPOSITION_ENCLOSING_SCOPE, LITRYN_COMPOSITION_DOCUMENT_SCOPE,
        LITRYN_COMPOSITION_ENGINE_SCOPE};
    return order[rank];
}

/* One enclosing paragraph scope of a nested element: its style (its own `style:`, a matching
 * `for:` style or a \block's subject; NULL for none) and its own options' call (null for none).
 * A generated paragraph (doc.block) or a text owner's built-in scope supplies its resolved
 * composition in `implicit` in place of an options call. Its differences from its style and
 * the outer scopes are inherited, with no source record of their own. `placed`, a table's: its
 * style's `align` says where the element stands, and nothing inherits it. */
typedef struct litryn_composition_layer
{
    bool placed;
    const char *style;
    litryn_authored_handle local;
    const litryn_composition_spec *implicit;
} litryn_composition_layer;

typedef struct litryn_composition_resolution
{
    litryn_document_config_outcome outcome;
    litryn_authored_handle subject;
    litryn_authored_origin origin;
    litryn_composition_spec spec;
    unsigned specified;
    litryn_composition_scope scopes[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_handle records[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_handle bindings[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_handle values[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_origin origins[LITRYN_COMPOSITION_FIELD_COUNT];
    /* Refusal only: the record being read and its field, FIELD_COUNT when none applies;
     * `unknown` holds a refused spelling that names no field of that record. `disordered`: the
     * field is a range part that the record wrote past its desired value (min above it, max below
     * it), or a desired value past min or max; the record is the nearest that wrote either. */
    size_t refused_parent, refused_field;
    bool disordered;
    char unknown[40];

    /* `protrusion-amounts` as written where its winner wrote it, a library's source included (its
     * value is null where the spec's table came from elsewhere: a base or a script's scope, or
     * none); and, refused, the part of one of its entries refused (1 `characters`, 2 `left`, 3
     * `right`, 4 an entry setting neither side), 0 for the list itself. */
    struct
    {
        const litryn_source *source;
        litryn_source_id id;
        const litryn_authored_result *authored;
        const litryn_publishing *publishing; /* Whose left-out entries are passed over. */
        litryn_authored_handle value;
    } amounts;

    unsigned amounts_part;
} litryn_composition_resolution;

/* One bounded sentence naming the refused field, its expected kind and range or the
 * fields its record accepts. No terminator is promised; returns the byte count. */
size_t litryn_composition_explain(const litryn_composition_resolution *, unsigned char *out,
                                  size_t capacity);

/* The exact source spelling of one setting value, within its closed range. A range part is its
 * absolute signed value: whole percents (word spacing), parts per million (glyph scaling) and
 * hundredths of a percent (letter spacing) leave this function as Ratio percentages. */
litryn_result litryn_composition_value_text(litryn_composition_field key, long value, char out[64]);
/* One field's value in the units of litryn_composition_value_text; a record field's is 0. */
long litryn_composition_value(const litryn_composition_spec *, litryn_composition_field);
/* Sets one field from a value in those units; a value outside the field's range, or a record
 * field, is refused and leaves the spec unchanged. */
litryn_document_config_outcome litryn_composition_set(litryn_composition_spec *,
                                                      litryn_composition_field, long value);
/* A composition record's options from typed values, each a field in the units of
 * litryn_composition_value_text, in the caller's order; a range's or the scoring record's parts are
 * written together where the first of them is: `align: justify, glyph-scaling: (min: 99%, max:
 * 101%)` (spaced) or `align:justify,...`. out_spec is the record's resolved meaning over the
 * defaults. A record field, a repeated field, a value out of range or a record that fails
 * validation is refused. */
litryn_result litryn_composition_options_text(const litryn_composition_field *fields,
                                              const long *values, size_t count, bool spaced,
                                              litryn_composition_spec *out_spec, char *out,
                                              size_t capacity);
/* One generated composition value, with the same admission as the source record: path is a field
 * (`align`) or a range's part (`glyph-scaling.max`). Exactly one of symbol and quantity is
 * given. The caller validates the whole spec after its last value. */
litryn_document_config_outcome litryn_composition_apply(litryn_composition_spec *, const char *path,
                                                        const unsigned char *symbol, size_t length,
                                                        const litryn_quantity *quantity);
litryn_composition_spec litryn_composition_defaults(void);
/* Holds a resolved spec's `protrusion-amounts` table in `tables`, as the resolution read it where
 * its winner wrote it; nothing where the spec names none or names one of a base or scope already
 * held. The table is read again from its source and must give the spec's digest. */
litryn_result litryn_composition_amounts_intern(litryn_allocator,
                                                const litryn_composition_resolution *,
                                                litryn_flow_budget *, litryn_protrusion_tables *);
/* Gives a hyphen penalty no supplier wrote its default by the spec's alignment: 100 justified, 5
 * otherwise. Whatever sets the alignment settles the spec; a written penalty is kept. */
void litryn_composition_settle(litryn_composition_spec *);
litryn_document_config_outcome litryn_composition_validate(const litryn_composition_spec *);
litryn_result litryn_composition_resolve(litryn_allocator, const litryn_source *, litryn_source_id,
                                         const litryn_authored_result *, litryn_flow_budget *,
                                         litryn_composition_resolution *);

litryn_result litryn_composition_resolve_publishing(litryn_allocator, const litryn_source *,
                                                    litryn_source_id,
                                                    const litryn_authored_result *,
                                                    litryn_flow_budget *, const litryn_publishing *,
                                                    size_t story, litryn_composition_resolution *);

/* Nonexecuting cascade, per field (LANGUAGE §6): document, each enclosing
 * paragraph scope from the outermost in, the named paragraph style, then the optional literal
 * local record. Output includes each supplying record/scope; it grants no mutation authority.
 * Source/authored/graph association is checked. */
/* Whether the graph's style `style` or a style it builds on writes some composition field
 * (LANGUAGE §6): an element styled by it then resolves its own composition. A library's style
 * is read from its own source. */
litryn_result litryn_composition_style_writes(const litryn_source *, litryn_source_id,
                                              const litryn_authored_result *, litryn_flow_budget *,
                                              const litryn_publishing *, const char *style,
                                              bool *out);
/* The composition properties the graph's style at index `style` and the styles it builds on write,
 * one bit per top-level litryn_composition_field: an element's styles set its composition per
 * property, the most specific setting each (LANGUAGE §6 "Resolution"). */
litryn_result litryn_composition_style_fields(const litryn_source *, litryn_source_id,
                                              const litryn_authored_result *, litryn_flow_budget *,
                                              const litryn_publishing *, size_t style,
                                              litryn_u32 *out);
/* An element's composition: the document's, or `base` when given (its enclosing scope's), then
 * the graph's styles `styles`, most specific first, each property from the first that sets it,
 * then its own options `local`. `placed`: their `align` says where the element stands, a table's,
 * and leaves its text the enclosing scope's. */
litryn_result litryn_composition_resolve_styles(litryn_allocator, const litryn_source *,
                                                litryn_source_id, const litryn_authored_result *,
                                                litryn_flow_budget *, const litryn_publishing *,
                                                size_t story, const litryn_composition_spec *base,
                                                const size_t *styles, size_t count, bool placed,
                                                litryn_authored_handle local,
                                                litryn_composition_resolution *);
litryn_result litryn_composition_resolve_scope(litryn_allocator, const litryn_source *,
                                               litryn_source_id, const litryn_authored_result *,
                                               litryn_flow_budget *, const litryn_publishing *,
                                               size_t story, const char *paragraph_style,
                                               litryn_authored_handle local,
                                               litryn_composition_resolution *);
/* As litryn_composition_resolve_scope for an element nested in `count` enclosing paragraph
 * scopes, outermost first: what the element's style and own options leave unset each field
 * takes from the nearest enclosing scope that sets it, then the story and the document. */
/* `implicit` supplies an implicit scope's composition as in litryn_composition_layer. */
litryn_result litryn_composition_resolve_enclosed(
    litryn_allocator, const litryn_source *, litryn_source_id, const litryn_authored_result *,
    litryn_flow_budget *, const litryn_publishing *, size_t story,
    const litryn_composition_layer *enclosing, size_t count, const char *paragraph_style,
    litryn_authored_handle local, const litryn_composition_spec *implicit,
    litryn_composition_resolution *);
/* As litryn_composition_resolve_scope over `base`, the composition its enclosing paragraph scope
 * resolved (each field's supplier there is not recorded): the element's style chain, then its
 * own options. The merged spec is validated as a whole, a range past its order refused at the
 * part this element wrote. */
litryn_result litryn_composition_resolve_over(
    litryn_allocator, const litryn_source *, litryn_source_id, const litryn_authored_result *,
    litryn_flow_budget *, const litryn_publishing *, const litryn_composition_spec *base,
    const char *paragraph_style, litryn_authored_handle local, litryn_composition_resolution *);

/* Set/reset one local composition override in a named declaration. A value is in the
 * units of litryn_composition_value_text. No inherited supplier is edited; no evaluation or
 * commitment. Individual values are checked by the same closed schema. Rendering separately
 * validates the resulting inherited combination, preserving source repair.
 * Original graph/source/authored/revision association is mandatory. */
litryn_result litryn_composition_style_plan(litryn_allocator, const litryn_source *,
                                            litryn_source_id, const litryn_authored_result *,
                                            const litryn_publishing *, litryn_u64 revision,
                                            const char *style, litryn_composition_field, long value,
                                            bool inherit, char *bytes, size_t capacity,
                                            litryn_publishing_style_plan *);

/* Whether a command of this form holds a composition among its own options (LANGUAGE §6 step 1):
 * a \\block, a heading, a list item, a caption or a table cell. */
bool litryn_composition_scope_takes(litryn_authored_core_form);

/* Every record that set each field for one paragraph scope, not only the winner:
 * present is a mask of litryn_composition_scope bits, origins hold the nearest value
 * at that scope. A later scope overriding with an equal value still appears, and a
 * field disabled at one scope shows that scope. Explicit queries only. */
typedef struct litryn_composition_chain
{
    unsigned present[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_origin origins[LITRYN_COMPOSITION_FIELD_COUNT][LITRYN_COMPOSITION_SCOPE_COUNT];
} litryn_composition_chain;

/* The field's source spelling, with its record for a range's part: `letter-spacing.min`. */
void litryn_composition_field_label(litryn_composition_field, char out[48]);

litryn_result litryn_composition_resolve_chain(
    litryn_allocator, const litryn_source *, litryn_source_id, const litryn_authored_result *,
    litryn_flow_budget *, const litryn_publishing *, size_t story,
    const litryn_composition_layer *enclosing, size_t count, const char *paragraph_style,
    litryn_authored_handle local, const litryn_composition_spec *implicit,
    litryn_composition_resolution *, litryn_composition_chain *);

/* One option a call writes itself (LANGUAGE §6): its name, its whole binding and its value. */
typedef struct litryn_option_written
{
    char name[40]; /* Empty when the name is longer, which no property's is. */
    litryn_authored_origin binding, value;
    litryn_authored_handle value_node;
} litryn_option_written;

/* The options `call` writes itself, in source order, appended to *out (of
 * litryn_option_written); its subject, its other positional arguments and its Content are none.
 * Given a record, its parts. A call with issues of its own, or an option with issues or written in
 * another file, refuses. */
litryn_result litryn_options_read(const litryn_source *, litryn_source_id,
                                  const litryn_authored_result *, litryn_authored_handle call,
                                  litryn_vector *out);

/* The bytes that say a call's positional argument: its own, or those behind its name where it is
 * the call's subject written by name (LANGUAGE §2: `style: Body`), *named then. */
litryn_result litryn_options_positional(const litryn_source *, litryn_source_id,
                                        const litryn_authored_result *,
                                        litryn_authored_handle argument, bool *named,
                                        litryn_authored_origin *out);

/* One option of a call written, or one part of its record: a spelling as source writes it, or
 * none to remove it. */
typedef struct litryn_option_change
{
    const char *name;
    const char *part; /* A part of the option's record, or NULL for the option whole. */
    const unsigned char *spelling;
    size_t length;
    const char *instead; /* An option of the call it is written in place of, which goes, or NULL:
                          * changes naming one option stand there in their order. */
    bool first; /* Added in front of the other options, after the subject and those of x, y,
                 * width and height that come before it. */
    bool exact; /* The spelling is the value's own bytes but for what changes in them, its comments
                 * too: it is written as it stands. */
} litryn_option_change;

/* The call's own options changed as one source edit (LANGUAGE §6, as written): an option or a
 * part written in place of its value, added where the option it stands `instead` of was, else after
 * the last option (the parts of one record together) or, `first`, before the others, or removed
 * with one separator; a record losing its last part goes whole, and a list losing its last entry
 * goes with its parentheses; a call with no list gains one after its name; an `\\align` that gains
 * another option or loses its own is written as a `\\block`, and a `\\block` left with its
 * alignment alone as an `\\align`. `subject`, when given, takes the place of the call's own (a
 * \\block's style), written by its name where that one is, or stands first in the list; an empty
 * one removes it. The list's spacing is followed, a new list's options written `name: value`, or
 * `name:value` when `compact`; every byte that does not change stays exact. A comment in what
 * changes, an option a change names written twice, a part of a value that is no record, or options
 * with issues refuse; one in the call's body is no matter. The edit's insertion points into *bytes;
 * it is empty when nothing changes. No evaluation or commitment. */
litryn_result litryn_options_plan(litryn_allocator, const litryn_source *, litryn_source_id,
                                  litryn_u64 revision, const litryn_authored_result *,
                                  litryn_authored_handle call, const char *subject,
                                  const litryn_option_change *, size_t count, litryn_vector *bytes,
                                  litryn_source_edit *out, bool compact);
/* The opening of a new paragraph scope, to its brace: `\\block(…){`, `\\align(…){` for its
 * alignment alone, or a bare cell's `\\cell(…){`; its `style`, or these options in their order,
 * each whole or the one part of a record. */
litryn_result litryn_options_opening(litryn_vector *, bool cell, const char *style,
                                     const litryn_option_change *, size_t count, bool compact);
/* Whether that edit leaves the call no options. */
litryn_result litryn_options_emptied(const litryn_authored_result *, litryn_authored_handle call,
                                     const litryn_source_edit *, bool *);
/* One composition field as such a change: its value spelled into `spelling`, a range's part as a
 * part of its option, or taken away (`inherit`). */
litryn_result litryn_composition_change(litryn_composition_field, long value, bool inherit,
                                        char spelling[64], litryn_option_change *);

/* Edge `side` (litryn_publishing_edge_name) of the edges option `name` that `call`
 * writes (an `inset`, a `wrap-gap`) as one change for litryn_options_plan, in *out: `spelled` its
 * length, or NULL to take that edge away. In a record written here the edge's part is written,
 * added or removed (the record with its last part), and four sides alike become one length again;
 * one length becomes the record of the four sides, the others that length as written (of the other
 * three, taking one away); with the option not written, the record of that edge. Taking away an
 * edge not written here, one side of a record named by left and right and by inside and outside,
 * and a value that is neither a length nor a record refuse; one read from \\let is its
 * relationship's (LITRYN_ERROR_RELATIONSHIP). An edge already written as `spelled` is no edit:
 * out->name is NULL. A spelling *out holds is `spelled`'s or in *record. */
litryn_result litryn_options_edge_side(const litryn_source *, litryn_source_id, litryn_u64 revision,
                                       const litryn_authored_result *, litryn_authored_handle call,
                                       const char *name, unsigned side,
                                       const unsigned char *spelled, size_t length, bool compact,
                                       litryn_vector *record, litryn_option_change *out);

/* A `protrusion-amounts` list (LANGUAGE §6) spelled from the editor's entries, appended to `out`:
 * each entry is a u64 left and a u64 right amount, thousandths from 0 to 1000 or
 * LITRYN_PROTRUSION_UNSET (one at least set), a u64 byte length and that many bytes of its
 * characters, strict UTF-8 without control characters, zero padded to a multiple of eight, all
 * words big-endian. `[(characters: ".,", right: 70%), …]`, one entry alone without brackets, the
 * characters' `"` and `\` escaped; no entries give no spelling. Anything else refuses, `out` as it
 * was. */
litryn_result litryn_protrusion_amounts_spell(const unsigned char *entries, size_t length,
                                              litryn_vector *out);

/* One language's hyphenation exceptions (LANGUAGE §6) written as the part of the \\document's
 * `hyphenate-exceptions:` record its tag names: `words` as typed, separated by commas or spaces,
 * each written as a string (`["tide-way", "harbour-master"]`); none removes the language's part,
 * and the record with its last (litryn_options_plan, whose edit this is). A source with no
 * \\document gives no edit, and, with words, *declare true and *bytes ending with the
 * `\\document(hyphenate-exceptions: …)` to declare (litryn_publishing_document_identity field 9). A
 * tag that is no name, a control character among the words or a \\document with issues refuses; the
 * words themselves are the graph's to check (3260). No evaluation or commitment. */
litryn_result litryn_exceptions_plan(litryn_allocator, const litryn_source *, litryn_source_id,
                                     litryn_u64 revision, const litryn_authored_result *,
                                     const char *language, size_t language_length,
                                     const char *words, size_t length, litryn_vector *bytes,
                                     litryn_source_edit *out, bool *declare, bool compact);

#endif
