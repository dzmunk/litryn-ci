#include "document_config.h"
#include "authored_value.h"
#include "library.h"
#include "presentation_value.h"
#include "value_matrix.h"
#include <stdio.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

static bool clean(litryn_authored_node_info n)
{
    return n.flags == 0 && n.issue_count == 0;
}

static litryn_result spelling(const litryn_source *source, litryn_source_id id,
                              const litryn_authored_result *authored, litryn_authored_handle node,
                              litryn_flow_budget *budget, char *out, size_t capacity)
{
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 3));
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &count));
    out[0] = 0;
    if (count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin origin;
    TRY(litryn_authored_result_name_segment(authored, name, 0, &origin));
    if (origin.length >= capacity)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    TRY(litryn_authored_result_copy_origin(authored, &origin, id, source, out));
    out[origin.length] = 0;
    return LITRYN_OK;
}

static litryn_result field(const litryn_authored_result *authored, litryn_authored_entry entry,
                           litryn_authored_entry_kind role, litryn_flow_budget *budget,
                           litryn_document_config_outcome *outcome, litryn_authored_handle *value)
{
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 2));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, entry.target, &n));
    if (entry.kind != role || n.kind != LITRYN_AUTHORED_BINDING || !clean(n) ||
        n.entry_count != 1 || n.child_count || n.reference_count)
    {
        *outcome = LITRYN_DOCUMENT_CONFIG_STRUCTURE;
        return LITRYN_OK;
    }
    litryn_authored_entry e;
    TRY(litryn_authored_result_entry(authored, entry.target, 0, &e));
    if (e.kind != LITRYN_AUTHORED_ENTRY_VALUE)
    {
        *outcome = LITRYN_DOCUMENT_CONFIG_STRUCTURE;
        return LITRYN_OK;
    }
    *value = e.target;
    return LITRYN_OK;
}

static litryn_result collect_config(const litryn_source *source, litryn_source_id id,
                                    const litryn_authored_result *authored,
                                    litryn_flow_budget *budget, litryn_document_config *out)
{
    if (!source || !authored || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    litryn_authored_handle none = litryn_authored_handle_null();
    litryn_authored_handle root = litryn_authored_result_root(authored);
    litryn_document_config r = {.subject = root,
                                .declaration = none,
                                .content = none,
                                .style_binding = none,
                                .style_value = none};
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 4));
    litryn_authored_configuration_info summary;
    TRY(litryn_authored_result_configuration(authored, root, &summary));
    TRY(litryn_authored_result_root_content(authored, &r.content));
    if (!summary.declaration_count)
    {
        *out = r;
        return LITRYN_OK;
    }
    if (!summary.structurally_valid)
    {
        r.outcome = LITRYN_DOCUMENT_CONFIG_STRUCTURE;
        *out = r;
        return LITRYN_OK;
    }
    litryn_authored_reference ref;
    TRY(litryn_authored_result_reference(authored, root, 1, &ref));
    if (ref.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r.declaration = ref.target;
    litryn_authored_node_info declaration;
    TRY(litryn_authored_result_node(authored, ref.target, &declaration));
    for (size_t i = 0; i < declaration.entry_count; ++i)
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(authored, ref.target, i, &entry));
        ++r.options;
        r.subject = entry.target;
        litryn_authored_handle value = none;
        TRY(field(authored, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, budget, &r.outcome, &value));
        if (r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            break;
        }
        char name[32];
        TRY(spelling(source, id, authored, entry.target, budget, name, sizeof(name)));
        r.source_bytes += strlen(name);
        if (!strcmp(name, "reading-order") || !strcmp(name, "size") || !strcmp(name, "width") ||
            !strcmp(name, "height") || !strcmp(name, "margin") || !strcmp(name, "bleed") ||
            !strcmp(name, "slug") || !strcmp(name, "paper") || !strcmp(name, "columns") ||
            !strcmp(name, "gutter") || !strcmp(name, "decorations") || !strcmp(name, "layers") ||
            !strcmp(name, "default-layer") || !strcmp(name, "binding") ||
            !strcmp(name, "numbering") || !strcmp(name, "first-page") || !strcmp(name, "title") ||
            !strcmp(name, "author") || !strcmp(name, "description") || !strcmp(name, "keywords") ||
            !strcmp(name, "non-printing") || !strcmp(name, "cmyk-profile") ||
            !strcmp(name, "baseline-grid") || !strcmp(name, "baseline-grid-start"))
        {
            /* Logical story order, and defaults for page producers: owned and checked by the
             * publishing graph. */
            continue;
        }
        /* `style` names the document's style, a declared one (amendment 12); the publishing graph
         * resolves it. Composition is that style's, so `\\document` has no other option here. */
        if (strcmp(name, "style"))
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            break;
        }
        if (!litryn_authored_handle_equal(r.style_value, none))
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_CONFLICT;
            break;
        }
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(authored, value, &n));
        r.subject = value;
        if (n.kind != LITRYN_AUTHORED_SYMBOL || !clean(n))
        {
            r.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                      : LITRYN_DOCUMENT_CONFIG_TYPE;
            break;
        }
        r.style_value = value;
        r.style_binding = entry.target;
    }
    *out = r;
    return LITRYN_OK;
}

/* The `\style` call at the document root whose subject spells `name`, or null. */
static litryn_result root_style(const litryn_source *source, litryn_source_id id,
                                const litryn_authored_result *authored, litryn_flow_budget *budget,
                                const char *name, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(authored, &root));
    litryn_authored_node_info content;
    TRY(litryn_authored_result_node(authored, root, &content));
    for (size_t i = 0; i < content.child_count; ++i)
    {
        litryn_authored_handle h;
        litryn_authored_node_info n;
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(authored, root, i, &h));
        TRY(litryn_authored_result_node(authored, h, &n));
        char command[16];
        if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !n.entry_count)
        {
            continue;
        }
        TRY(spelling(source, id, authored, h, budget, command, sizeof(command)));
        litryn_authored_entry first;
        litryn_authored_node_info subject;
        TRY(litryn_authored_result_entry(authored, h, 0, &first));
        TRY(litryn_authored_result_node(authored, first.target, &subject));
        if (strcmp(command, "style") || subject.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
            subject.entry_count != 1)
        {
            continue;
        }
        litryn_authored_entry value;
        char spelled[LITRYN_PUBLISHING_ID_BYTES];
        TRY(litryn_authored_result_entry(authored, first.target, 0, &value));
        TRY(spelling(source, id, authored, value.target, budget, spelled, sizeof(spelled)));
        if (!strcmp(spelled, name))
        {
            *out = h;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_document_style_local_chain(const litryn_source *source, litryn_source_id id,
                                                const litryn_authored_result *authored,
                                                const litryn_document_config *config,
                                                litryn_flow_budget *budget,
                                                litryn_authored_handle *chain, size_t *count)
{
    *count = 0;
    if (!config || litryn_authored_handle_equal(config->style_value, litryn_authored_handle_null()))
    {
        return LITRYN_OK;
    }
    char name[LITRYN_PUBLISHING_ID_BYTES];
    TRY(spelling(source, id, authored, config->style_value, budget, name, sizeof(name)));
    while (name[0] && *count < LITRYN_PUBLISHING_STYLE_DEPTH)
    {
        litryn_authored_handle h;
        TRY(root_style(source, id, authored, budget, name, &h));
        if (!litryn_authored_handle_is_valid(h))
        {
            *count = 0; /* Not this source's own: only the publishing graph resolves it. */
            return LITRYN_OK;
        }
        for (size_t k = 0; k < *count; ++k)
        {
            if (litryn_authored_handle_equal(chain[k], h))
            {
                *count = 0; /* A cycle; the graph reports it. */
                return LITRYN_OK;
            }
        }
        chain[(*count)++] = h;
        name[0] = 0;
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(authored, h, &n));
        for (size_t i = 0; i < n.entry_count; ++i)
        {
            litryn_authored_entry e;
            litryn_authored_node_info target;
            TRY(litryn_authored_result_entry(authored, h, i, &e));
            TRY(litryn_authored_result_node(authored, e.target, &target));
            char key[8];
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue;
            }
            TRY(spelling(source, id, authored, e.target, budget, key, sizeof(key)));
            if (!strcmp(key, "base"))
            {
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(authored, e.target, 0, &value));
                TRY(spelling(source, id, authored, value.target, budget, name, sizeof(name)));
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_document_config_collect(const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             litryn_flow_budget *budget,
                                             litryn_document_config *out)
{
    return collect_config(source, id, authored, budget, out);
}

litryn_result litryn_document_config_publishing(const litryn_source *source, litryn_source_id id,
                                                const litryn_authored_result *authored,
                                                litryn_flow_budget *budget,
                                                const litryn_publishing *publishing, size_t story,
                                                litryn_document_config *out)
{
    litryn_authored_handle body;
    TRY(litryn_publishing_bind(publishing, source, id, authored, story, &body));
    return collect_config(source, id, authored, budget, out);
}

static litryn_result origin(const litryn_authored_result *authored, litryn_authored_handle node,
                            litryn_flow_budget *budget, litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(authored, node, &n));
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, node, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_page_spec_validate(const litryn_page_spec *spec)
{
    if (!spec || !spec->present)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < LITRYN_PAGE_PROPERTY_COUNT; ++i)
    {
        litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = spec->values[i]};
        if (!litryn_quantity_is_valid(q) || q.as.length.em.numerator ||
            q.as.length.absolute.negative || (i < 2 && !q.as.length.absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = spec->values[axis]};
        size_t sides[2] = {axis ? LITRYN_PAGE_TOP : LITRYN_PAGE_LEFT,
                           axis ? LITRYN_PAGE_BOTTOM : LITRYN_PAGE_RIGHT};
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_quantity margin = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = spec->values[sides[i]]};
            litryn_quantity_outcome outcome;
            TRY(litryn_quantity_binary(size, margin, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &outcome,
                                       &size));
            if (outcome != LITRYN_QUANTITY_EVALUATED || size.as.length.absolute.negative ||
                !size.as.length.absolute.numerator)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

litryn_composition_spec litryn_composition_defaults(void)
{
    /* Word spacing 80% to 133% (LANGUAGE_12 §6); glyph scaling and letter spacing off. */
    return (litryn_composition_spec){.objective = 2,
                                     .scoring = {10},
                                     .word_spacing = {80, 100, 133},
                                     .glyph_scaling = {1000000, 1000000, 1000000},
                                     .letter_spacing = {0, 0, 0}};
}

static bool range_disorder(const litryn_composition_spec *s, size_t *group);

litryn_document_config_outcome litryn_composition_validate(const litryn_composition_spec *s)
{
    if (!s || (s->objective != 1 && s->objective != 2))
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    for (size_t i = 0; i < sizeof(s->scoring) / sizeof(*s->scoring); ++i)
    {
        if (s->scoring[i] > 1000000)
        {
            return LITRYN_DOCUMENT_CONFIG_BOUNDS;
        }
    }
    if (range_disorder(s, NULL))
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    if ((s->optimized && !s->justify && s->objective != 2) || (s->hyphenation && !s->optimized))
    {
        return LITRYN_DOCUMENT_CONFIG_COMBINATION;
    }
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

typedef struct composition_reader
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    litryn_flow_budget *budget;
    litryn_composition_resolution result;
    litryn_composition_scope scope;
    litryn_authored_handle record;
    litryn_composition_chain *chain; /* Explanation query only; otherwise NULL. */
} composition_reader;

/* Source spellings; a part's name is unique only within its parent record. The native
 * encodings (distances below and above the desired value) never reach source. */
static const char *const composition_names[] = {"objective",
                                                "align",
                                                "hyphenate",
                                                "word-spacing",
                                                "min",
                                                "desired",
                                                "max",
                                                "glyph-scaling",
                                                "min",
                                                "desired",
                                                "max",
                                                "letter-spacing",
                                                "min",
                                                "desired",
                                                "max",
                                                "protrusion",
                                                "scoring",
                                                "line-penalty",
                                                "auto-hyphen-penalty"};

static bool range_group(size_t key)
{
    return key == LITRYN_COMPOSITION_WORD_SPACING || key == LITRYN_COMPOSITION_GLYPH_SCALING ||
           key == LITRYN_COMPOSITION_LETTER_SPACING;
}

/* A field the composition record itself names, rather than a part of one of its records. */
static bool top_field(size_t key)
{
    return key <= LITRYN_COMPOSITION_WORD_SPACING || key == LITRYN_COMPOSITION_GLYPH_SCALING ||
           key == LITRYN_COMPOSITION_LETTER_SPACING || key == LITRYN_COMPOSITION_PROTRUSION ||
           key == LITRYN_COMPOSITION_SCORING;
}

/* A range's parts in their absolute units: whole percents, parts per million and hundredths of
 * a percent, with each part's default desired value and bounds; every part lies within the bounds,
 * and a resolved record keeps min <= desired <= max. */
typedef struct range_units
{
    long unit, desired, lowest, highest;
} range_units;

/* The range record a part belongs to. */
static size_t range_owner(size_t key)
{
    return key <= LITRYN_COMPOSITION_WORD_SPACING_MAX    ? LITRYN_COMPOSITION_WORD_SPACING
           : key <= LITRYN_COMPOSITION_GLYPH_SCALING_MAX ? LITRYN_COMPOSITION_GLYPH_SCALING
                                                         : LITRYN_COMPOSITION_LETTER_SPACING;
}

static range_units range_of(size_t group)
{
    return group == LITRYN_COMPOSITION_WORD_SPACING ? (range_units){100, 100, 50, 200}
           : group == LITRYN_COMPOSITION_GLYPH_SCALING
               ? (range_units){1000000, 1000000, 980000, 1020000}
               : (range_units){10000, 0, -500, 500};
}

/* An exact Ratio as its range's absolute unit; a finer or larger value is refused, never
 * rounded. */
static litryn_document_config_outcome range_value(size_t group, litryn_quantity value, long *out)
{
    if (value.kind != LITRYN_QUANTITY_RATIO)
    {
        return LITRYN_DOCUMENT_CONFIG_TYPE;
    }
    const litryn_quantity_rational r = value.as.ratio;
    const range_units u = range_of(group);
    if (!r.denominator || (litryn_u64)u.unit % r.denominator != 0 || r.numerator > 2000000)
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    /* At most 2e12 before this bound, so a 32-bit long never holds more than 2e6. */
    const litryn_u64 magnitude = r.numerator * ((litryn_u64)u.unit / r.denominator);
    if (magnitude > 2000000)
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    *out = r.negative ? -(long)magnitude : (long)magnitude;
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* Part i (LITRYN_RANGE_MIN, _DESIRED or _MAX) of a spec's range. */
static long range_get(const litryn_composition_spec *s, size_t group, size_t i)
{
    return group == LITRYN_COMPOSITION_WORD_SPACING    ? (long)s->word_spacing[i]
           : group == LITRYN_COMPOSITION_GLYPH_SCALING ? (long)s->glyph_scaling[i]
                                                       : (long)s->letter_spacing[i];
}

/* Within its range's bounds, so it fits the part's width. */
static void range_set(litryn_composition_spec *s, size_t group, size_t i, long v)
{
    if (group == LITRYN_COMPOSITION_WORD_SPACING)
    {
        s->word_spacing[i] = (litryn_i16)v;
    }
    else if (group == LITRYN_COMPOSITION_GLYPH_SCALING)
    {
        s->glyph_scaling[i] = (litryn_i32)v;
    }
    else
    {
        s->letter_spacing[i] = (litryn_i16)v;
    }
}

/* One range part's absolute value, within its range's bounds; the order of min, desired and max is
 * the whole record's, checked once the record is read (range_disorder). */
static litryn_document_config_outcome range_part(litryn_composition_spec *s, size_t key, long v)
{
    const size_t group = range_owner(key);
    const range_units u = range_of(group);
    if (v < u.lowest || v > u.highest)
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    /* Desired glyph scaling other than 100% would scale every glyph of every line; it is not built
     * (EDITOR_TYPOGRAPHY), so only its default is admitted. */
    if (key == LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED && v != u.desired)
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    range_set(s, group, key - group - 1, v);
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* Whether some range has a part outside its bounds, or min above desired or max below it; *group
 * names the first such range, when given. */
static bool range_disorder(const litryn_composition_spec *s, size_t *group)
{
    static const size_t groups[] = {LITRYN_COMPOSITION_WORD_SPACING,
                                    LITRYN_COMPOSITION_GLYPH_SCALING,
                                    LITRYN_COMPOSITION_LETTER_SPACING};
    for (size_t i = 0; i < 3; ++i)
    {
        const range_units u = range_of(groups[i]);
        const long min = range_get(s, groups[i], LITRYN_RANGE_MIN);
        const long desired = range_get(s, groups[i], LITRYN_RANGE_DESIRED);
        const long max = range_get(s, groups[i], LITRYN_RANGE_MAX);
        if (min < u.lowest || max > u.highest || min > desired || desired > max)
        {
            if (group)
            {
                *group = groups[i];
            }
            return true;
        }
    }
    return false;
}

static bool range_key(size_t key)
{
    return key > LITRYN_COMPOSITION_WORD_SPACING && key < LITRYN_COMPOSITION_PROTRUSION &&
           !range_group(key);
}

/* Terms of the demerit formula the engine fixes at zero; each keeps a precise refusal. */
static bool fixed_score_term(const char *name)
{
    static const char *const fixed[] = {
        "authored-hyphen-penalty", "fitness-demerits", "consecutive-hyphen-demerits",
        "final-hyphen-demerits",   "expansion-cost",   "tracking-cost"};
    for (size_t i = 0; i < sizeof(fixed) / sizeof(*fixed); ++i)
    {
        if (!strcmp(name, fixed[i]))
        {
            return true;
        }
    }
    return false;
}

/* `hyphenate` and `protrusion`: `true|false` (amendment 12). */
static litryn_result composition_boolean(composition_reader *b, litryn_authored_handle value,
                                         bool *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, value, &n));
    if (!clean(n) || n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        b->result.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                          : LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    litryn_u32 scalar = 0;
    TRY(litryn_authored_result_scalar(b->authored, value, &scalar));
    *out = scalar != 0;
    return LITRYN_OK;
}

static litryn_result composition_symbol(composition_reader *b, litryn_authored_handle value,
                                        const char *zero, const char *one, bool *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, value, &n));
    if (!clean(n) || n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        b->result.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                          : LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    char name[24];
    TRY(spelling(b->source, b->id, b->authored, value, b->budget, name, sizeof(name)));
    if (!strcmp(name, zero))
    {
        *out = false;
    }
    else if (one && !strcmp(name, one))
    {
        *out = true;
    }
    else
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    return LITRYN_OK;
}

/* An exact value to its field's fixed encoding; a finer or larger value is refused, never rounded.
 * Shared by the source reader and generated values, so the two have one admission. */
static litryn_document_config_outcome composition_quantity(litryn_composition_spec *s, size_t key,
                                                           litryn_quantity value, bool contextual)
{
    if (range_key(key))
    {
        long v = 0;
        const litryn_document_config_outcome o = range_value(range_owner(key), value, &v);
        return o != LITRYN_DOCUMENT_CONFIG_RESOLVED ? o : range_part(s, key, v);
    }
    if (key <= LITRYN_COMPOSITION_SCORING || key >= LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    if (value.kind != LITRYN_QUANTITY_SCALAR || contextual || value.as.scalar.denominator != 1)
    {
        return LITRYN_DOCUMENT_CONFIG_TYPE;
    }
    const litryn_quantity_rational r = value.as.scalar;
    if (r.negative || r.numerator > 1000000)
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    s->scoring[key - LITRYN_COMPOSITION_LINE_PENALTY] = (unsigned)r.numerator;
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* A number literal's exact value for the field `key`. */
static litryn_result composition_number(composition_reader *b, litryn_authored_handle value,
                                        size_t key)
{
    litryn_authored_node_info node;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, value, &node));
    if (!clean(node) || node.kind != LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate(b->allocator, b->source, b->id, b->authored, value, b->budget,
                                 &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    b->result.outcome = composition_quantity(&b->result.spec, key, q.value, q.contextual_units);
    return LITRYN_OK;
}

litryn_document_config_outcome litryn_composition_apply(litryn_composition_spec *s,
                                                        const char *path,
                                                        const unsigned char *symbol, size_t length,
                                                        const litryn_quantity *quantity)
{
    const char *dot = strchr(path, '.');
    const size_t head = dot ? (size_t)(dot - path) : strlen(path);
    size_t parent = LITRYN_COMPOSITION_FIELD_COUNT;
    for (size_t j = 0; j < LITRYN_COMPOSITION_FIELD_COUNT; ++j)
    {
        if (top_field(j) && strlen(composition_names[j]) == head &&
            !strncmp(path, composition_names[j], head))
        {
            parent = j;
            break;
        }
    }
    if (parent == LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    s->present = s->optimized = true;
    if (dot)
    {
        if (!quantity || (parent != LITRYN_COMPOSITION_SCORING && !range_group(parent)))
        {
            return LITRYN_DOCUMENT_CONFIG_TYPE;
        }
        for (size_t j = parent + 1; j <= parent + (range_group(parent) ? 3u : 2u); ++j)
        {
            if (!strcmp(dot + 1, composition_names[j]))
            {
                return composition_quantity(s, j, *quantity, false);
            }
        }
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    if (!symbol)
    {
        return LITRYN_DOCUMENT_CONFIG_TYPE;
    }
    char word[16] = {0};
    if (length >= sizeof(word))
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    memcpy(word, symbol, length);
    const char *zero = NULL;
    const char *one = NULL;
    bool *flag = NULL;
    switch (parent)
    {
        case LITRYN_COMPOSITION_OBJECTIVE:
            if (strcmp(word, "score-only") && strcmp(word, "fit-first"))
            {
                return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            s->objective = strcmp(word, "fit-first") ? 1 : 2;
            return LITRYN_DOCUMENT_CONFIG_RESOLVED;
        case LITRYN_COMPOSITION_ALIGNMENT:
            if (strcmp(word, "start") && strcmp(word, "justify") && strcmp(word, "center") &&
                strcmp(word, "end"))
            {
                return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            s->justify = !strcmp(word, "justify");
            s->placement = !strcmp(word, "center") ? LITRYN_COMPOSITION_PLACE_CENTER
                           : !strcmp(word, "end")  ? LITRYN_COMPOSITION_PLACE_END
                                                   : LITRYN_COMPOSITION_PLACE_START;
            return LITRYN_DOCUMENT_CONFIG_RESOLVED;
        case LITRYN_COMPOSITION_HYPHENATION:
            zero = "false", one = "true", flag = &s->hyphenation;
            break;
        case LITRYN_COMPOSITION_PROTRUSION:
            zero = "false", one = "true", flag = &s->protrusion;
            break;
        default:
            return LITRYN_DOCUMENT_CONFIG_TYPE;
    }
    if (strcmp(word, zero) && strcmp(word, one))
    {
        return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
    }
    *flag = !strcmp(word, one);
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

litryn_result litryn_composition_composer(const litryn_source *source, litryn_source_id id,
                                          const litryn_authored_result *authored,
                                          litryn_flow_budget *budget, litryn_authored_handle record,
                                          bool *present, bool *line_oriented,
                                          litryn_authored_handle *refused)
{
    litryn_authored_node_info n;
    *present = false;
    *refused = litryn_authored_handle_null();
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(authored, record, &n));
    /* A record, or a flat scope's own call (amendment 12). */
    const bool flat = n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    if (n.kind != LITRYN_AUTHORED_RECORD && !flat)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_document_config_outcome outcome = LITRYN_DOCUMENT_CONFIG_RESOLVED;
        litryn_authored_handle value = litryn_authored_handle_null();
        TRY(litryn_authored_result_entry(authored, record, i, &e));
        if (flat)
        {
            litryn_authored_node_info target;
            TRY(litryn_authored_result_node(authored, e.target, &target));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The subject or the body. */
            }
        }
        TRY(field(authored, e, flat ? LITRYN_AUTHORED_ENTRY_ARGUMENT : LITRYN_AUTHORED_ENTRY_FIELD,
                  budget, &outcome, &value));
        char key[40];
        char chosen[16];
        TRY(spelling(source, id, authored, e.target, budget, key, sizeof(key)));
        if (outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED || strcmp(key, "composer"))
        {
            continue;
        }
        TRY(spelling(source, id, authored, value, budget, chosen, sizeof(chosen)));
        if (!strcmp(chosen, "line") || !strcmp(chosen, "paragraph"))
        {
            *present = true;
            *line_oriented = !strcmp(chosen, "line");
        }
        else
        {
            *refused = value; /* A choice it does not offer. */
        }
    }
    return LITRYN_OK;
}

/* A record holding only a composer asks nothing of the composition spec, so it leaves it absent. */
static litryn_result beyond_composer(const composition_reader *b, litryn_authored_handle record,
                                     bool *out)
{
    litryn_authored_node_info n;
    *out = true;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, record, &n));
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        /* A flat style: some composition-class option besides the composer. */
        *out = false;
        for (size_t i = 0; i < n.entry_count && !*out; ++i)
        {
            litryn_authored_entry e;
            litryn_authored_node_info target;
            char key[40];
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_entry(b->authored, record, i, &e));
            TRY(litryn_authored_result_node(b->authored, e.target, &target));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue;
            }
            TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, key, sizeof(key)));
            *out = strcmp(key, "composer") &&
                   litryn_property_class_of((const unsigned char *)key, strlen(key)) ==
                       LITRYN_PROPERTY_COMPOSITION;
        }
        return LITRYN_OK;
    }
    if (n.kind != LITRYN_AUTHORED_RECORD || n.entry_count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_entry e;
    char name[40];
    TRY(litryn_authored_result_entry(b->authored, record, 0, &e));
    TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, name, sizeof(name)));
    *out = strcmp(name, "composer") != 0;
    return LITRYN_OK;
}

static litryn_result composition_record(composition_reader *b, litryn_authored_handle handle,
                                        size_t parent)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, handle, &n));
    /* A style's composition is its own flat options (amendment 12): the declaration's call, read
     * for its composition-class bindings only. */
    const bool flat =
        n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && parent == LITRYN_COMPOSITION_FIELD_COUNT;
    if (!flat &&
        (n.kind != LITRYN_AUTHORED_RECORD || !clean(n) || n.child_count || n.reference_count))
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(b->authored, handle, i, &e));
        if (flat)
        {
            litryn_authored_node_info target;
            char key[40];
            TRY(litryn_authored_result_node(b->authored, e.target, &target));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The subject. */
            }
            TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, key, sizeof(key)));
            const litryn_property_class kind =
                litryn_property_class_of((const unsigned char *)key, strlen(key));
            if (kind == LITRYN_PROPERTY_UNKNOWN && strcmp(key, "base") && strcmp(key, "for") &&
                litryn_option_class_of((const unsigned char *)key, strlen(key)) ==
                    LITRYN_OPTION_OTHER)
            {
                /* No property at all: refused here as the graph refuses it, and named alone. An
                 * element's identifying and element-only options stand beside its properties. */
                memcpy(b->result.unknown, key, sizeof(key));
                b->result.refused_parent = b->result.refused_field = LITRYN_COMPOSITION_FIELD_COUNT;
                b->result.subject = e.target;
                b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
                return LITRYN_OK;
            }
            if (kind != LITRYN_PROPERTY_COMPOSITION)
            {
                continue;
            }
        }
        b->result.subject = e.target;
        litryn_authored_handle value = litryn_authored_handle_null();
        TRY(field(b->authored, e,
                  flat ? LITRYN_AUTHORED_ENTRY_ARGUMENT : LITRYN_AUTHORED_ENTRY_FIELD, b->budget,
                  &b->result.outcome, &value));
        if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_OK;
        }
        char name[40];
        TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, name, sizeof(name)));
        /* The publishing graph owns the composer and its choice between paragraph and line. */
        if (parent == LITRYN_COMPOSITION_FIELD_COUNT && !strcmp(name, "composer"))
        {
            continue;
        }
        size_t key = LITRYN_COMPOSITION_FIELD_COUNT;
        b->result.refused_parent = parent;
        b->result.refused_field = LITRYN_COMPOSITION_FIELD_COUNT;
        for (size_t j = 0; j < LITRYN_COMPOSITION_FIELD_COUNT; ++j)
        {
            bool admitted = parent == LITRYN_COMPOSITION_FIELD_COUNT ? top_field(j)
                            : range_group(parent) ? j > parent && j <= parent + 3u
                                                  : j > parent && j <= parent + 2u;
            if (admitted && !strcmp(name, composition_names[j]))
            {
                key = j;
                break;
            }
        }
        if (key == LITRYN_COMPOSITION_FIELD_COUNT)
        {
            memcpy(b->result.unknown, name, sizeof(name));
            b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            return LITRYN_OK;
        }
        b->result.refused_field = key;
        if (b->result.specified & (1u << key))
        {
            b->result.outcome = LITRYN_DOCUMENT_CONFIG_CONFLICT;
            return LITRYN_OK;
        }
        b->result.specified |= 1u << key;
        b->result.scopes[key] = b->scope;
        b->result.records[key] = b->record;
        b->result.bindings[key] = e.target;
        b->result.values[key] = value;
        b->result.subject = value;
        TRY(origin(b->authored, value, b->budget, &b->result.origins[key]));
        if (b->chain)
        {
            b->chain->present[key] |= 1u << b->scope;
            b->chain->origins[key][b->scope] = b->result.origins[key];
        }
        litryn_composition_spec *s = &b->result.spec;
        bool ignored = false;
        switch (key)
        {
            case LITRYN_COMPOSITION_OBJECTIVE:
                TRY(composition_symbol(b, value, "score-only", "fit-first", &ignored));
                s->objective = ignored ? 2 : 1;
                break;
            case LITRYN_COMPOSITION_ALIGNMENT:
            {
                /* Four choices over one bool and one placement: center and end do not justify. */
                char chosen[16] = {0};
                litryn_authored_node_info info;
                TRY(litryn_authored_result_node(b->authored, value, &info));
                if (info.kind == LITRYN_AUTHORED_SYMBOL)
                {
                    TRY(spelling(b->source, b->id, b->authored, value, b->budget, chosen,
                                 sizeof(chosen)));
                }
                s->placement = !strcmp(chosen, "center") ? LITRYN_COMPOSITION_PLACE_CENTER
                               : !strcmp(chosen, "end")  ? LITRYN_COMPOSITION_PLACE_END
                                                         : LITRYN_COMPOSITION_PLACE_START;
                if (s->placement != LITRYN_COMPOSITION_PLACE_START)
                {
                    s->justify = false;
                }
                else
                {
                    TRY(composition_symbol(b, value, "start", "justify", &s->justify));
                }
                break;
            }
            case LITRYN_COMPOSITION_HYPHENATION:
                TRY(composition_boolean(b, value, &s->hyphenation));
                break;
            case LITRYN_COMPOSITION_PROTRUSION:
                TRY(composition_boolean(b, value, &s->protrusion));
                break;
            case LITRYN_COMPOSITION_SCORING:
            case LITRYN_COMPOSITION_WORD_SPACING:
            case LITRYN_COMPOSITION_GLYPH_SCALING:
            case LITRYN_COMPOSITION_LETTER_SPACING:
                /* Each part merges by name: an unlisted part keeps its inherited value. */
                TRY(composition_record(b, value, key));
                break;
            default:
                TRY(composition_number(b, value, key));
                break;
        }
        if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    /* A completed record's refusal context must not describe a later sibling. */
    b->result.refused_parent = b->result.refused_field = LITRYN_COMPOSITION_FIELD_COUNT;
    return LITRYN_OK;
}

size_t litryn_composition_explain(const litryn_composition_resolution *r, unsigned char *out,
                                  size_t capacity)
{
    if (r == NULL || (out == NULL && capacity != 0))
    {
        return 0;
    }
    char text[256];
    int n;
    const bool parented = r->refused_parent < LITRYN_COMPOSITION_FIELD_COUNT;
    const char *group = parented ? composition_names[r->refused_parent] : NULL;
    if (r->outcome == LITRYN_DOCUMENT_CONFIG_COMBINATION)
    {
        n = snprintf(text, sizeof(text),
                     "these composition settings cannot combine: score-only or justify is needed "
                     "for the requested line breaking");
    }
    else if (r->refused_field >= LITRYN_COMPOSITION_FIELD_COUNT)
    {
        if (r->unknown[0] == 0)
        {
            n = snprintf(text, sizeof(text),
                         "composition must be a record of the fields listed in VALUE_MATRIX");
        }
        else if (parented)
        {
            n = snprintf(text, sizeof(text),
                         r->refused_parent != LITRYN_COMPOSITION_SCORING
                             ? "composition `%s` has no field `%s`; it accepts min, desired, max"
                         : fixed_score_term(r->unknown)
                             ? "composition `%s` has no field `%s`; the engine fixes this term at "
                               "zero, so delete this field"
                             : "composition `%s` has no field `%s`; it accepts line-penalty, "
                               "auto-hyphen-penalty",
                         group, r->unknown);
        }
        else
        {
            n = snprintf(text, sizeof(text),
                         !strcmp(r->unknown, "line-breaking")
                             ? "composition has no field `%s`; every paragraph uses the one "
                               "optimized line breaker, so delete this field"
                             : "composition has no field `%s`",
                         r->unknown);
        }
    }
    else
    {
        char property[80];
        snprintf(property, sizeof(property), "%s%s%s", parented ? group : "", parented ? "." : "",
                 composition_names[r->refused_field]);
        const litryn_value_row *row = litryn_value_matrix_find("composition", property);
        if (r->outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT)
        {
            n = snprintf(text, sizeof(text), "composition `%s` is supplied more than once",
                         property);
        }
        else if (r->disordered && parented && range_group(r->refused_parent))
        {
            /* The merged record's three parts, as source spells them. */
            char parts[3][64];
            for (size_t i = 0; i < 3; ++i)
            {
                const litryn_composition_field part =
                    (litryn_composition_field)(r->refused_parent + 1 + i);
                if (litryn_composition_value_text(part, litryn_composition_value(&r->spec, part),
                                                  parts[i]) != LITRYN_OK)
                {
                    memcpy(parts[i], "?", 2);
                }
            }
            n = snprintf(
                text, sizeof(text),
                "composition `%s` must keep min <= desired <= max; here min is %s, desired "
                "%s and max %s",
                property, parts[LITRYN_RANGE_MIN], parts[LITRYN_RANGE_DESIRED],
                parts[LITRYN_RANGE_MAX]);
        }
        else
        {
            n = snprintf(text, sizeof(text), "composition `%s` expects %s", property,
                         row != NULL ? row->expected : "a value listed in VALUE_MATRIX");
        }
    }
    const size_t length = n <= 0 ? 0 : (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1;
    const size_t copied = length < capacity ? length : capacity;
    if (copied != 0)
    {
        memcpy(out, text, copied);
    }
    return copied;
}

/* After a cascade record: the fields it wrote join those inherited, and the merged record is
 * checked. A range whose min, desired and max no longer hold in order is refused at the part this
 * record wrote: its min or max past the desired value, else its desired value. */
static void settle(composition_reader *b, unsigned inherited)
{
    const unsigned own = b->result.specified;
    b->result.specified |= inherited;
    if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return;
    }
    b->result.outcome = litryn_composition_validate(&b->result.spec);
    size_t group = LITRYN_COMPOSITION_FIELD_COUNT;
    if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_BOUNDS ||
        !range_disorder(&b->result.spec, &group))
    {
        return;
    }
    const bool low = range_get(&b->result.spec, group, LITRYN_RANGE_MIN) >
                     range_get(&b->result.spec, group, LITRYN_RANGE_DESIRED);
    const size_t side = group + 1 + (low ? (size_t)LITRYN_RANGE_MIN : (size_t)LITRYN_RANGE_MAX);
    const size_t key = own & (1u << side) ? side : group + 1 + LITRYN_RANGE_DESIRED;
    b->result.refused_parent = group;
    b->result.refused_field = key;
    b->result.disordered = true;
    b->result.unknown[0] = 0;
    if (litryn_authored_handle_is_valid(b->result.values[key]) && (own & (1u << key)))
    {
        b->result.subject = b->result.values[key];
    }
}

static litryn_result
resolve_composition(litryn_allocator a, const litryn_source *source, litryn_source_id id,
                    const litryn_authored_result *authored, litryn_flow_budget *budget,
                    litryn_composition_resolution *out, const litryn_publishing *publishing,
                    size_t story, const char *paragraph_style, litryn_authored_handle local,
                    litryn_composition_chain *suppliers)
{
    if (!out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_config config;
    if (publishing && story == SIZE_MAX)
    {
        /* Without a paragraph style this is the document's style alone. */
        if (paragraph_style)
        {
            litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH];
            size_t count;
            TRY(litryn_publishing_named_style(publishing, source, id, authored, paragraph_style,
                                              records, &count, NULL));
        }
        TRY(litryn_document_config_collect(source, id, authored, budget, &config));
    }
    else
    {
        TRY(publishing ? litryn_document_config_publishing(source, id, authored, budget, publishing,
                                                           story, &config)
                       : litryn_document_config_collect(source, id, authored, budget, &config));
    }
    composition_reader b = {.allocator = a,
                            .source = source,
                            .id = id,
                            .authored = authored,
                            .budget = budget,
                            .chain = suppliers,
                            .result = {.refused_parent = LITRYN_COMPOSITION_FIELD_COUNT,
                                       .refused_field = LITRYN_COMPOSITION_FIELD_COUNT,
                                       .outcome = config.outcome,
                                       .subject = config.subject,
                                       .spec = litryn_composition_defaults()}};
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        b.result.records[i] = b.result.bindings[i] = b.result.values[i] =
            litryn_authored_handle_null();
    }
    if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
        !litryn_authored_handle_equal(config.style_value, litryn_authored_handle_null()) &&
        !publishing)
    {
        /* Without the graph, the document's style is this source's own declaration chain,
         * applied from base to leaf exactly as the graph's walk applies it. */
        litryn_authored_handle chain[LITRYN_PUBLISHING_STYLE_DEPTH];
        size_t count = 0;
        TRY(litryn_document_style_local_chain(source, id, authored, &config, budget, chain,
                                              &count));
        if (!count)
        {
            b.result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            b.result.subject = config.style_value;
        }
        b.scope = LITRYN_COMPOSITION_DOCUMENT_SCOPE;
        while (count && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            b.record = chain[--count];
            const unsigned inherited = b.result.specified;
            b.result.specified = 0;
            bool beyond = true;
            TRY(beyond_composer(&b, b.record, &beyond));
            b.result.spec.present = b.result.spec.present || beyond;
            b.result.spec.optimized = b.result.spec.optimized || beyond;
            b.result.subject = b.record;
            TRY(composition_record(&b, b.record, LITRYN_COMPOSITION_FIELD_COUNT));
            settle(&b, inherited);
        }
    }
    if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && publishing)
    {
        /* The original source/authored owner was checked above. Apply each
         * bounded declaration from base to leaf through the same schema owner.
         * Duplicate detection is local to a record, while exact suppliers and
         * values of inherited fields remain in the final resolution. */
        litryn_publishing_view model;
        TRY(litryn_publishing_get(publishing, &model));
        size_t paragraph_index = SIZE_MAX;
        if (paragraph_style)
        {
            for (size_t i = 0; i < model.style_count; ++i)
            {
                TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
                if (!strcmp(paragraph_style, model.styles[i].id))
                {
                    paragraph_index = i;
                    break;
                }
            }
            if (paragraph_index == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* The document's style is the root below the story's and the paragraph's (amendment 12). */
        const size_t roots[] = {model.document_style,
                                story == SIZE_MAX ? SIZE_MAX : model.stories[story].style,
                                paragraph_index};
        static const litryn_composition_scope scopes[] = {LITRYN_COMPOSITION_DOCUMENT_SCOPE,
                                                          LITRYN_COMPOSITION_STORY_SCOPE,
                                                          LITRYN_COMPOSITION_PARAGRAPH_SCOPE};
        for (size_t scope = 0; scope < 3 && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED;
             ++scope)
        {
            size_t chain[LITRYN_PUBLISHING_STYLE_DEPTH];
            size_t count = 0;
            for (size_t at = roots[scope]; at != SIZE_MAX; at = model.styles[at].base)
            {
                TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
                if (at >= model.style_count || count == LITRYN_PUBLISHING_STYLE_DEPTH)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                chain[count++] = at;
            }
            b.scope = scopes[scope];
            while (count && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
            {
                const litryn_publishing_style *style = &model.styles[chain[--count]];
                b.record = style->library ? style->library->composition : style->composition;
                if (!litryn_authored_handle_is_valid(b.record))
                {
                    continue;
                }
                /* A library's record is read from its own source; its handles stop here. */
                const litryn_authored_handle subject = b.result.subject;
                if (style->library)
                {
                    const litryn_library_view library =
                        litryn_library_module_view(style->library->module);
                    b.source = library.source;
                    b.id = library.source_id;
                    b.authored = library.authored;
                }
                const unsigned inherited = b.result.specified;
                b.result.specified = 0;
                bool beyond = true;
                TRY(beyond_composer(&b, b.record, &beyond));
                b.result.spec.present = b.result.spec.present || beyond;
                b.result.spec.optimized = b.result.spec.optimized || beyond;
                b.result.subject = b.record;
                TRY(composition_record(&b, b.record, LITRYN_COMPOSITION_FIELD_COUNT));
                if (style->library)
                {
                    for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
                    {
                        if (b.result.specified & (1u << field))
                        {
                            b.result.records[field] = b.result.bindings[field] =
                                b.result.values[field] = litryn_authored_handle_null();
                        }
                    }
                    b.result.subject = subject;
                    b.source = source;
                    b.id = id;
                    b.authored = authored;
                }
                settle(&b, inherited);
            }
            /* A story's own record is nearer than its style, and farther than a paragraph's. */
            if (!scope && story != SIZE_MAX &&
                b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
                litryn_authored_handle_is_valid(model.stories[story].composition))
            {
                const unsigned inherited = b.result.specified;
                b.record = model.stories[story].composition;
                b.result.specified = 0;
                bool beyond = true;
                TRY(beyond_composer(&b, b.record, &beyond));
                b.result.spec.present = b.result.spec.present || beyond;
                b.result.spec.optimized = b.result.spec.optimized || beyond;
                b.result.subject = b.record;
                TRY(composition_record(&b, b.record, LITRYN_COMPOSITION_FIELD_COUNT));
                settle(&b, inherited);
            }
        }
    }
    if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
        litryn_authored_handle_is_valid(local))
    {
        b.scope = LITRYN_COMPOSITION_LOCAL_SCOPE;
        b.record = local;
        const unsigned inherited = b.result.specified;
        b.result.specified = 0;
        bool beyond = true;
        TRY(beyond_composer(&b, local, &beyond));
        b.result.spec.present = b.result.spec.present || beyond;
        b.result.spec.optimized = b.result.spec.optimized || beyond;
        TRY(composition_record(&b, local, LITRYN_COMPOSITION_FIELD_COUNT));
        settle(&b, inherited);
    }
    if (b.result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        TRY(origin(authored, b.result.subject, budget, &b.result.origin));
    }
    *out = b.result;
    return LITRYN_OK;
}

litryn_result litryn_composition_resolve(litryn_allocator a, const litryn_source *source,
                                         litryn_source_id id,
                                         const litryn_authored_result *authored,
                                         litryn_flow_budget *budget,
                                         litryn_composition_resolution *out)
{
    return resolve_composition(a, source, id, authored, budget, out, NULL, 0, NULL,
                               litryn_authored_handle_null(), NULL);
}

litryn_result litryn_composition_resolve_publishing(
    litryn_allocator a, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, litryn_flow_budget *budget,
    const litryn_publishing *publishing, size_t story, litryn_composition_resolution *out)
{
    if (!publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return resolve_composition(a, source, id, authored, budget, out, publishing, story, NULL,
                               litryn_authored_handle_null(), NULL);
}

void litryn_composition_field_label(litryn_composition_field field, char out[48])
{
    const bool part = range_key((size_t)field);
    (void)snprintf(out, 48, "%s%s%s", part ? composition_names[range_owner((size_t)field)] : "",
                   part ? "." : "", composition_names[field]);
}

litryn_result
litryn_composition_resolve_chain(litryn_allocator a, const litryn_source *source,
                                 litryn_source_id id, const litryn_authored_result *authored,
                                 litryn_flow_budget *budget, const litryn_publishing *publishing,
                                 size_t story, const char *paragraph_style,
                                 litryn_authored_handle local, litryn_composition_resolution *out,
                                 litryn_composition_chain *chain)
{
    if (!publishing || !chain)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *chain = (litryn_composition_chain){0};
    return resolve_composition(a, source, id, authored, budget, out, publishing, story,
                               paragraph_style, local, chain);
}

litryn_result
litryn_composition_resolve_scope(litryn_allocator a, const litryn_source *source,
                                 litryn_source_id id, const litryn_authored_result *authored,
                                 litryn_flow_budget *budget, const litryn_publishing *publishing,
                                 size_t story, const char *paragraph_style,
                                 litryn_authored_handle local, litryn_composition_resolution *out)
{
    if (!publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return resolve_composition(a, source, id, authored, budget, out, publishing, story,
                               paragraph_style, local, NULL);
}

litryn_result litryn_document_language_resolve(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_document_config *config,
    const litryn_publishing *publishing, litryn_flow_budget *budget, litryn_document_language *out)
{
    if (!source || !authored || !config || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));

    litryn_document_language r = {.outcome = config->outcome,
                                  .value = litryn_authored_handle_null()};
    if (r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_authored_handle_equal(config->style_value, litryn_authored_handle_null()))
    {
        *out = r;
        return LITRYN_OK;
    }
    /* The nearest style of the document style's chain that sets `language` supplies it. */
    litryn_authored_handle record = litryn_authored_handle_null();
    if (!publishing)
    {
        /* Without the graph: this source's own chain, leaf first. */
        litryn_authored_handle chain[LITRYN_PUBLISHING_STYLE_DEPTH];
        size_t count = 0;
        TRY(litryn_document_style_local_chain(source, id, authored, config, budget, chain, &count));
        if (!count)
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
        }
        for (size_t k = 0; k < count && !litryn_authored_handle_is_valid(record); ++k)
        {
            litryn_authored_node_info n;
            TRY(litryn_authored_result_node(authored, chain[k], &n));
            for (size_t i = 0; i < n.entry_count; ++i)
            {
                litryn_authored_entry e;
                litryn_authored_node_info target;
                char key[16];
                TRY(litryn_authored_result_entry(authored, chain[k], i, &e));
                TRY(litryn_authored_result_node(authored, e.target, &target));
                if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                    target.kind != LITRYN_AUTHORED_BINDING)
                {
                    continue;
                }
                TRY(spelling(source, id, authored, e.target, budget, key, sizeof(key)));
                if (!strcmp(key, "language"))
                {
                    record = chain[k];
                }
            }
        }
    }
    litryn_publishing_view view = {.document_style = SIZE_MAX};
    if (publishing)
    {
        TRY(litryn_publishing_get(publishing, &view));
    }
    for (size_t at = view.document_style; at != SIZE_MAX; at = view.styles[at].base)
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_publishing_style *style = &view.styles[at];
        if (style->library)
        {
            for (size_t k = 0; k < style->library->typed_count; ++k)
            {
                const litryn_content_property *p = &style->library->typed[k];
                if (p->kind == LITRYN_PRESENTATION_LANGUAGE && p->as.text.length < sizeof(r.text))
                {
                    r.present = true; /* A library's: no source origin here to edit. */
                    memcpy(r.text, p->as.text.data, p->as.text.length);
                    r.length = p->as.text.length;
                }
            }
            if (r.present)
            {
                *out = r;
                return LITRYN_OK;
            }
            continue;
        }
        if (style->property_specified & (1u << LITRYN_PRESENTATION_LANGUAGE))
        {
            record = style->properties;
            break;
        }
    }
    if (!litryn_authored_handle_is_valid(record))
    {
        *out = r;
        return LITRYN_OK;
    }
    litryn_authored_node_info call;
    TRY(litryn_authored_result_node(authored, record, &call));
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(authored, record, i, &entry));
        litryn_authored_node_info target;
        TRY(litryn_authored_result_node(authored, entry.target, &target));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue; /* The style's subject. */
        }
        char name[32];
        TRY(spelling(source, id, authored, entry.target, budget, name, sizeof(name)));
        if (strcmp(name, "language"))
        {
            continue;
        }
        r.present = true;
        TRY(field(authored, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, budget, &r.outcome, &r.value));
        if (r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            break;
        }
        litryn_authored_node_info value;
        TRY(litryn_authored_result_node(authored, r.value, &value));
        if (!clean(value) || value.child_count || value.entry_count || value.reference_count)
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_STRUCTURE;
            break;
        }
        for (size_t j = 0; j < value.origin_count; ++j)
        {
            litryn_authored_origin origin;
            TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_origin(authored, r.value, j, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                r.origin = origin;
            }
        }
        if (value.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(spelling(source, id, authored, r.value, budget, (char *)r.text, sizeof(r.text)));
            r.length = strlen((const char *)r.text);
        }
        else if (value.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            litryn_vector decoded;
            TRY(litryn_vector_init(&decoded, allocator, 1, 1));
            bool valid = false;
            size_t copied = 0;
            litryn_result status = litryn_authored_decode_string(source, id, authored, r.value,
                                                                 budget, &decoded, &copied, &valid);
            if (status == LITRYN_OK)
            {
                if (!valid || decoded.length >= sizeof(r.text))
                {
                    r.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
                }
                else
                {
                    r.length = decoded.length;
                    if (r.length)
                    {
                        memcpy(r.text, decoded.data, r.length);
                    }
                }
            }
            litryn_vector_destroy(&decoded);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        else
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        }
        if (r.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
            !litryn_presentation_language(r.text, r.length))
        {
            r.outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        }
        if (r.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            break;
        }
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_composition_value_text(litryn_composition_field key, long value, char out[64])
{
    if (key > LITRYN_COMPOSITION_SCORING && key < LITRYN_COMPOSITION_FIELD_COUNT)
    {
        if (value < 0 || value > 1000000)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        snprintf(out, 64, "%ld", value);
        return LITRYN_OK;
    }
    if (range_key((size_t)key))
    {
        litryn_composition_spec check = {0};
        const range_units u = range_of(range_owner((size_t)key));
        if (range_part(&check, (size_t)key, value) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The exact shortest decimal percent of the part's unit. */
        const long per = u.unit / 100;
        const unsigned long magnitude = (unsigned long)(value < 0 ? -value : value);
        const unsigned long whole = magnitude / (unsigned long)per;
        unsigned long fraction = magnitude % (unsigned long)per;
        char digits[8] = {0};
        size_t count = 0;
        for (long scale = per / 10; scale >= 1 && fraction; scale /= 10)
        {
            digits[count++] = (char)('0' + fraction / (unsigned long)scale);
            fraction %= (unsigned long)scale;
        }
        snprintf(out, 64, count ? "%s%lu.%s%%" : "%s%lu%%", value < 0 ? "-" : "", whole, digits);
        return LITRYN_OK;
    }
    const char *zero = NULL;
    const char *one = NULL;
    switch (key)
    {
        case LITRYN_COMPOSITION_OBJECTIVE:
            if (value != 1 && value != 2)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            snprintf(out, 64, "%s", value == 1 ? "score-only" : "fit-first");
            return LITRYN_OK;
        case LITRYN_COMPOSITION_ALIGNMENT:
            if (value < 0 || value > 3)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            {
                static const char *const names[] = {"start", "justify", "center", "end"};
                snprintf(out, 64, "%s", names[value]);
            }
            return LITRYN_OK;
        case LITRYN_COMPOSITION_HYPHENATION:
        case LITRYN_COMPOSITION_PROTRUSION:
            zero = "false";
            one = "true";
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (value < 0 || value > 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    snprintf(out, 64, "%s", value ? one : zero);
    return LITRYN_OK;
}

long litryn_composition_value(const litryn_composition_spec *s, litryn_composition_field key)
{
    switch (key)
    {
        case LITRYN_COMPOSITION_OBJECTIVE:
            return (long)s->objective;
        case LITRYN_COMPOSITION_ALIGNMENT:
            return s->justify ? 1 : s->placement ? (long)s->placement + 1 : 0;
        case LITRYN_COMPOSITION_HYPHENATION:
            return s->hyphenation;
        case LITRYN_COMPOSITION_PROTRUSION:
            return s->protrusion;
        case LITRYN_COMPOSITION_LINE_PENALTY:
        case LITRYN_COMPOSITION_AUTOMATIC_PENALTY:
            return (long)s->scoring[key - LITRYN_COMPOSITION_LINE_PENALTY];
        default:
            return range_key((size_t)key)
                       ? range_get(s, range_owner((size_t)key), key - range_owner((size_t)key) - 1)
                       : 0;
    }
}

litryn_document_config_outcome litryn_composition_set(litryn_composition_spec *s,
                                                      litryn_composition_field key, long value)
{
    char text[64];
    if (!s || litryn_composition_value_text(key, value, text) != LITRYN_OK)
    {
        return LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    switch (key)
    {
        case LITRYN_COMPOSITION_OBJECTIVE:
            s->objective = (unsigned)value;
            break;
        case LITRYN_COMPOSITION_ALIGNMENT:
            s->justify = value == 1;
            s->placement = value > 1 ? (litryn_composition_placement)(value - 1)
                                     : LITRYN_COMPOSITION_PLACE_START;
            break;
        case LITRYN_COMPOSITION_HYPHENATION:
            s->hyphenation = value != 0;
            break;
        case LITRYN_COMPOSITION_PROTRUSION:
            s->protrusion = value != 0;
            break;
        case LITRYN_COMPOSITION_LINE_PENALTY:
        case LITRYN_COMPOSITION_AUTOMATIC_PENALTY:
            s->scoring[key - LITRYN_COMPOSITION_LINE_PENALTY] = (unsigned)value;
            break;
        default:
            return range_part(s, (size_t)key, value);
    }
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* A value that stands for a field when only its name matters, as when it is reset. */
static long composition_placeholder(size_t key)
{
    return key == LITRYN_COMPOSITION_OBJECTIVE ? 1
           : range_key(key)                    ? range_of(range_owner(key)).desired
                                               : 0;
}

static size_t composition_parent(size_t key)
{
    if (key > LITRYN_COMPOSITION_SCORING && key < LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_COMPOSITION_SCORING;
    }
    return range_key(key) ? range_owner(key) : LITRYN_COMPOSITION_FIELD_COUNT;
}

/* Plan one field of a single local record group: the outer composition record
 * (group FIELD_COUNT) or one nested group. Only that group's sibling fields
 * participate, so an empty nested record never borrows its parent's commas. */
static litryn_result
composition_group_plan(const litryn_source *source, const litryn_authored_result *authored,
                       litryn_u64 revision, const litryn_composition_resolution *local,
                       litryn_flow_budget *budget, size_t group, litryn_authored_origin owner,
                       litryn_authored_origin record, size_t field_key, bool inherit,
                       const char *record_name, const char *name, const char *encoded, char *bytes,
                       size_t capacity, litryn_publishing_style_plan *out)
{
    litryn_authored_origin values[LITRYN_COMPOSITION_FIELD_COUNT] = {{0}};
    litryn_authored_origin bindings[LITRYN_COMPOSITION_FIELD_COUNT] = {{0}};
    unsigned specified = 0;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        if ((local->specified & (1u << i)) && composition_parent(i) == group)
        {
            specified |= 1u << i;
            values[i] = local->origins[i];
            TRY(origin(authored, local->bindings[i], budget, &bindings[i]));
        }
    }
    if (!inherit && (specified & (1u << field_key)) && values[field_key].length == strlen(encoded))
    {
        char old[128];
        TRY(litryn_source_copy(source, revision, values[field_key].start, values[field_key].length,
                               old));
        if (!memcmp(old, encoded, values[field_key].length))
        {
            *out = (litryn_publishing_style_plan){0};
            return LITRYN_OK;
        }
    }
    return litryn_publishing_record_plan(
        source, revision, owner, record, values, bindings, NULL, LITRYN_COMPOSITION_FIELD_COUNT,
        specified, field_key, inherit, false, record_name, name, encoded, bytes, capacity, out);
}

static litryn_result
composition_plan_at(litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
                    const litryn_authored_result *authored, litryn_u64 revision,
                    litryn_authored_origin owner_arguments, litryn_authored_handle record_handle,
                    litryn_composition_field key, long value, bool inherit, bool flat, char *bytes,
                    size_t capacity, litryn_publishing_style_plan *out)
{
    if ((size_t)key >= LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char spelling[64];
    TRY(litryn_composition_value_text(key, inherit ? composition_placeholder((size_t)key) : value,
                                      spelling));
    /* Read only this declaration with the real schema. Do not require a valid
     * inherited combination merely to repair source. */
    litryn_flow_budget budget = {
        .max_visits = 65536, .max_bytes = 1048576, .max_depth = 16, .max_records = 65536};
    composition_reader reader = {.allocator = allocator,
                                 .source = source,
                                 .id = id,
                                 .authored = authored,
                                 .budget = &budget,
                                 .result = {.spec = litryn_composition_defaults()}};
    litryn_authored_origin record = {0};
    if (litryn_authored_handle_is_valid(record_handle))
    {
        TRY(composition_record(&reader, record_handle, LITRYN_COMPOSITION_FIELD_COUNT));
        if (reader.result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(origin(authored, record_handle, &budget, &record));
    }
    /* A flat style's composition options share its argument list (amendment 12). */
    const char *top = flat ? NULL : "composition";
    if (flat)
    {
        record = owner_arguments;
    }
    const litryn_composition_resolution *local = &reader.result;
    const size_t parent = composition_parent((size_t)key);
    if (parent == LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return composition_group_plan(source, authored, revision, local, &budget,
                                      LITRYN_COMPOSITION_FIELD_COUNT, owner_arguments, record,
                                      (size_t)key, inherit, top, composition_names[key], spelling,
                                      bytes, capacity, out);
    }
    const char *name = composition_names[key];
    const char *group_name = composition_names[parent];
    char nested[128];
    snprintf(nested, sizeof(nested), "(%s:%s)", name, spelling);
    if (!(local->specified & (1u << parent)))
    {
        if (inherit)
        {
            *out = (litryn_publishing_style_plan){0};
            return LITRYN_OK;
        }
        /* The record is introduced at this declaration with this one part. */
        return composition_group_plan(source, authored, revision, local, &budget,
                                      LITRYN_COMPOSITION_FIELD_COUNT, owner_arguments, record,
                                      parent, false, top, group_name, nested, bytes, capacity, out);
    }
    /* Each part merges by name: only this one is written or removed. */
    return composition_group_plan(source, authored, revision, local, &budget, parent, record,
                                  local->origins[parent], (size_t)key, inherit, group_name, name,
                                  spelling, bytes, capacity, out);
}

litryn_result litryn_composition_style_plan(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing *publishing,
    litryn_u64 revision, const char *style_id, litryn_composition_field key, long value,
    bool inherit, char *bytes, size_t capacity, litryn_publishing_style_plan *out)
{
    if (!source || revision != litryn_source_revision(source) || !style_id || !bytes || !out ||
        !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH];
    size_t count;
    TRY(litryn_publishing_named_style(publishing, source, id, authored, style_id, records, &count,
                                      NULL));
    litryn_publishing_view view;
    TRY(litryn_publishing_get(publishing, &view));
    const litryn_publishing_style *style = NULL;
    for (size_t i = 0; i < view.style_count; ++i)
    {
        if (!strcmp(style_id, view.styles[i].id))
        {
            style = &view.styles[i];
            break;
        }
    }
    if (!style || style->library || style->whole.source_entry) /* Or another file's. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return composition_plan_at(allocator, source, id, authored, revision, style->whole,
                               style->composition, key, value, inherit, true, bytes, capacity, out);
}

litryn_result litryn_composition_scope_plan(litryn_allocator allocator, const litryn_source *source,
                                            litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_u64 revision, litryn_authored_handle scope,
                                            litryn_composition_field key, long value, bool inherit,
                                            char *bytes, size_t capacity,
                                            litryn_publishing_style_plan *out)
{
    if (!source || !authored || !bytes || !out || !litryn_allocator_is_valid(allocator) ||
        revision != litryn_source_revision(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    litryn_authored_node_info node;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_node(authored, scope, &node));
    TRY(litryn_authored_result_construct(authored, scope, &construct));
    if (node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !clean(node) ||
        construct.core_form != LITRYN_AUTHORED_CORE_BLOCK || !construct.complete ||
        node.entry_count > 64)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_origin arguments = {0};
    for (size_t i = 0; i < node.origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(authored, scope, i, &at));
        if (at.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
        {
            arguments = at;
        }
    }
    if (!arguments.length)
    {
        /* An option-less `\\block{…}`: setting a field writes its list after the name, as
         * `\\block(hyphenate:false){…}`; resetting one changes nothing. */
        if ((size_t)key >= LITRYN_COMPOSITION_FIELD_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (inherit)
        {
            *out = (litryn_publishing_style_plan){0};
            return LITRYN_OK;
        }
        litryn_authored_origin name = {0};
        for (size_t i = 0; i < node.origin_count; ++i)
        {
            litryn_authored_origin at;
            TRY(litryn_authored_result_origin(authored, scope, i, &at));
            if (at.role == LITRYN_AUTHORED_ORIGIN_NAME)
            {
                name = at;
            }
        }
        char spelling[64];
        TRY(litryn_composition_value_text(key, value, spelling));
        const size_t parent = composition_parent((size_t)key);
        const int length =
            parent == LITRYN_COMPOSITION_FIELD_COUNT
                ? snprintf(bytes, capacity, "(%s:%s)", composition_names[key], spelling)
                : snprintf(bytes, capacity, "(%s:(%s:%s))", composition_names[parent],
                           composition_names[key], spelling);
        if (!name.length || name.source_entry || length < 0 || (size_t)length >= capacity)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = (litryn_publishing_style_plan){0};
        out->edits[0] = (litryn_source_edit){.start = name.start + name.length,
                                             .insert = (const unsigned char *)bytes,
                                             .insert_length = (size_t)length};
        out->count = 1;
        return LITRYN_OK;
    }
    if (arguments.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle record = litryn_authored_handle_null();
    litryn_flow_budget budget = {
        .max_visits = 65536, .max_bytes = 1048576, .max_depth = 16, .max_records = 65536};
    for (size_t i = 0; i < node.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(authored, scope, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(authored, entry.target, &argument));
        if (argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
        {
            continue; /* The scope's style, its subject. */
        }
        char name[40];
        TRY(spelling(source, id, authored, entry.target, &budget, name, sizeof(name)));
        if (litryn_property_class_of((const unsigned char *)name, strlen(name)) ==
            LITRYN_PROPERTY_COMPOSITION)
        {
            record = scope; /* Its composition is its own flat options (amendment 12). */
        }
    }
    return composition_plan_at(allocator, source, id, authored, revision, arguments, record, key,
                               value, inherit, true, bytes, capacity, out);
}

litryn_result litryn_composition_field_record(litryn_composition_field key, long value, char *bytes,
                                              size_t capacity, size_t *length)
{
    if (!bytes || !capacity || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char value_text[64];
    TRY(litryn_composition_value_text(key, value, value_text));
    const size_t parent = composition_parent((size_t)key);
    char encoded[192];
    int count;
    if (parent == LITRYN_COMPOSITION_FIELD_COUNT)
    {
        count = snprintf(encoded, sizeof(encoded), "(%s:%s)", composition_names[key], value_text);
    }
    else
    {
        count = snprintf(encoded, sizeof(encoded), "(%s:(%s:%s))", composition_names[parent],
                         composition_names[key], value_text);
    }
    if (count < 0 || (size_t)count >= sizeof(encoded) || (size_t)count >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(bytes, encoded, (size_t)count + 1);
    *length = (size_t)count;
    return LITRYN_OK;
}
