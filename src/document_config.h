#ifndef LITRYN_DOCUMENT_CONFIG_H
#define LITRYN_DOCUMENT_CONFIG_H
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
    LITRYN_DOCUMENT_CONFIG_COMBINATION,
    LITRYN_DOCUMENT_CONFIG_BOUNDS
} litryn_document_config_outcome;

typedef struct litryn_document_config
{
    litryn_document_config_outcome outcome;
    litryn_authored_handle subject, declaration, content;
    /* `style: name`, the document's declared style; the publishing graph resolves it. */
    litryn_authored_handle style_binding, style_value;
    size_t options, source_bytes;
} litryn_document_config;

/* Current single-source association; allocation-free bounded outer dispatch.
 * Operational failure leaves output untouched. Semantic refusal publishes handles
 * only; borrowed source/authored owners must remain alive during this call. */
litryn_result litryn_document_config_collect(const litryn_source *, litryn_source_id,
                                             const litryn_authored_result *, litryn_flow_budget *,
                                             litryn_document_config *);

/* Without a publishing graph, the document's style read from this source alone: the root
 * `\\style` call the document names, then its local bases, leaf first (at most
 * LITRYN_PUBLISHING_STYLE_DEPTH). Empty when it names none, or a style this source does not
 * declare (a library's), which only the graph resolves. */
litryn_result litryn_document_style_local_chain(const litryn_source *, litryn_source_id,
                                                const litryn_authored_result *,
                                                const litryn_document_config *,
                                                litryn_flow_budget *, litryn_authored_handle *chain,
                                                size_t *count);

/* Explicit publishing-only root defaults. Requires the exact admitted graph and
 * selected story association. The ordinary collector still refuses layout. */
litryn_result litryn_document_config_publishing(const litryn_source *, litryn_source_id,
                                                const litryn_authored_result *,
                                                litryn_flow_budget *, const litryn_publishing *,
                                                size_t story, litryn_document_config *);

/* Bounded source-only document-default language query. Local style suppliers are
 * not traversed or changed. Longer valid tags remain renderable but this settings
 * view refuses them explicitly rather than truncating. */
typedef struct litryn_document_language
{
    litryn_document_config_outcome outcome;
    bool present;
    litryn_authored_handle value;
    litryn_authored_origin origin;
    unsigned char text[256];
    size_t length;
} litryn_document_language;

/* The document's language: the nearest `language` along its style's chain, read through the
 * publishing graph (a library style's has no editable origin). */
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
 * Justification has three range records that merge by name (LANGUAGE_12 §6): word spacing,
 * glyph scaling and letter spacing, each `(min:, desired:, max:)`; a part writes only itself, and
 * every resolved record keeps min <= desired <= max. Every line is set at the desired values; a
 * justified line then adjusts within min and max. Optical margin alignment (protrusion) accepts
 * off or on. */
typedef enum litryn_composition_field
{
    LITRYN_COMPOSITION_OBJECTIVE,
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
    LITRYN_COMPOSITION_FIELD_COUNT
} litryn_composition_field;

typedef enum litryn_composition_placement
{
    LITRYN_COMPOSITION_PLACE_START, /* The paragraph's writing direction decides the edge. */
    LITRYN_COMPOSITION_PLACE_CENTER,
    LITRYN_COMPOSITION_PLACE_END
} litryn_composition_placement;

typedef struct litryn_composition_spec
{
    bool present, optimized, justify, hyphenation, protrusion;
    litryn_composition_placement placement; /* Where an unjustified line sits in its measure. */
    unsigned objective; /* 1 score-only, 2 fit-first; independent of runtime limits. */
    /* Line penalty and automatic hyphen penalty, nonnegative exact integers, each at most
     * 1,000,000. The formula's other terms are fixed at zero (EDITOR_TYPOGRAPHY). */
    unsigned scoring[2];
    /* Each range's absolute min, desired and max (LITRYN_RANGE_MIN, _DESIRED, _MAX): word spacing
     * in whole percents of a space's natural advance (50% to 200%), glyph scaling in parts per
     * million of a glyph's advance (98% to 102%), letter spacing in hundredths of a percent of the
     * face's own U+0020 advance, unexpanded (-5% to 5%). A valid spec has min <= desired <= max.
     * A range whose min and max equal its desired value adjusts nothing. Word and letter spacing
     * fit 16 bits, so the spec is no larger than its parts need. */
    litryn_i16 word_spacing[3], letter_spacing[3];
    litryn_i32 glyph_scaling[3];
} litryn_composition_spec;

enum
{
    LITRYN_RANGE_MIN,
    LITRYN_RANGE_DESIRED,
    LITRYN_RANGE_MAX
};

/* A valid range's distances from its desired value up to its max and down to its min, in its own
 * unit: the capacities justification measures from the desired value. `range` is a spec's array. */
#define LITRYN_RANGE_STRETCH(range) \
    ((unsigned)((long)(range)[LITRYN_RANGE_MAX] - (long)(range)[LITRYN_RANGE_DESIRED]))
#define LITRYN_RANGE_SHRINK(range) \
    ((unsigned)((long)(range)[LITRYN_RANGE_DESIRED] - (long)(range)[LITRYN_RANGE_MIN]))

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

typedef enum litryn_composition_scope
{
    LITRYN_COMPOSITION_ENGINE_SCOPE,
    LITRYN_COMPOSITION_DOCUMENT_SCOPE,
    LITRYN_COMPOSITION_STORY_SCOPE,
    LITRYN_COMPOSITION_PARAGRAPH_SCOPE,
    LITRYN_COMPOSITION_LOCAL_SCOPE
} litryn_composition_scope;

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
/* One generated composition value, with the same admission as the source record: path is a field
 * (`align`) or a range's part (`glyph-scaling.max`). Exactly one of symbol and quantity is
 * given. The caller validates the whole spec after its last value. */
litryn_document_config_outcome litryn_composition_apply(litryn_composition_spec *, const char *path,
                                                        const unsigned char *symbol, size_t length,
                                                        const litryn_quantity *quantity);
litryn_composition_spec litryn_composition_defaults(void);
litryn_document_config_outcome litryn_composition_validate(const litryn_composition_spec *);
litryn_result litryn_composition_resolve(litryn_allocator, const litryn_source *, litryn_source_id,
                                         const litryn_authored_result *, litryn_flow_budget *,
                                         litryn_composition_resolution *);

litryn_result litryn_composition_resolve_publishing(litryn_allocator, const litryn_source *,
                                                    litryn_source_id,
                                                    const litryn_authored_result *,
                                                    litryn_flow_budget *, const litryn_publishing *,
                                                    size_t story, litryn_composition_resolution *);

/* Nonexecuting cascade: document, story style, named paragraph style, then
 * optional literal local record. Output includes each supplying record/scope;
 * it grants no mutation authority. Source/authored/graph association is checked. */
/* The `composer:` of a composition record, when it has a valid one; `refused` is a value that
 * offers no choice it takes, null otherwise. */
litryn_result litryn_composition_composer(const litryn_source *, litryn_source_id,
                                          const litryn_authored_result *, litryn_flow_budget *,
                                          litryn_authored_handle record, bool *present,
                                          bool *line_oriented, litryn_authored_handle *refused);
litryn_result litryn_composition_resolve_scope(litryn_allocator, const litryn_source *,
                                               litryn_source_id, const litryn_authored_result *,
                                               litryn_flow_budget *, const litryn_publishing *,
                                               size_t story, const char *paragraph_style,
                                               litryn_authored_handle local,
                                               litryn_composition_resolution *);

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

/* Planning only: caller must separately prove mutation authority over this Style.
 * The schema owner certifies literal fields, separators and current association. */
litryn_result litryn_composition_scope_plan(litryn_allocator, const litryn_source *,
                                            litryn_source_id, const litryn_authored_result *,
                                            litryn_u64 revision, litryn_authored_handle scope,
                                            litryn_composition_field, long value, bool inherit,
                                            char *, size_t, litryn_publishing_style_plan *);

/* Every record that set each field for one paragraph scope, not only the winner:
 * present is a mask of litryn_composition_scope bits, origins hold the nearest value
 * at that scope. A later scope overriding with an equal value still appears, and a
 * field disabled at one scope shows that scope. Explicit queries only. */
typedef struct litryn_composition_chain
{
    unsigned present[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_authored_origin origins[LITRYN_COMPOSITION_FIELD_COUNT][5];
} litryn_composition_chain;

/* The field's source spelling, with its record for a range's part: `letter-spacing.min`. */
void litryn_composition_field_label(litryn_composition_field, char out[48]);

litryn_result litryn_composition_resolve_chain(
    litryn_allocator, const litryn_source *, litryn_source_id, const litryn_authored_result *,
    litryn_flow_budget *, const litryn_publishing *, size_t story, const char *paragraph_style,
    litryn_authored_handle local, litryn_composition_resolution *, litryn_composition_chain *);
litryn_result litryn_composition_field_record(litryn_composition_field, long, char *, size_t,
                                              size_t *);

#endif
