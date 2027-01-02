#include "document_config.h"
#include "authored_value.h"
#include "command_names.h"
#include "library.h"
#include "presentation_value.h"
#include "source_form.h"
#include "utf8.h"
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

/* Whether nothing is wrong with a call but what its options and its body hold. */
static bool call_clean(litryn_authored_node_info n)
{
    return (n.flags & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) == 0 && n.issue_count == 0;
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

/* Where a one-segment name is written, its bytes charged; empty when it is none. */
static litryn_result name_at(const litryn_authored_result *authored, litryn_authored_handle node,
                             litryn_flow_budget *budget, litryn_authored_origin *out)
{
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 3));
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &count));
    *out = (litryn_authored_origin){0};
    if (count != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(authored, name, 0, out));
    return litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_BYTES, out->length);
}

/* Whether two names' bytes are one name, read a piece at a time, however long. */
static litryn_result same_name(const litryn_source *source, litryn_source_id id,
                               const litryn_authored_result *authored, litryn_authored_origin a,
                               litryn_authored_origin b, bool *same)
{
    *same = a.length && a.length == b.length;
    for (size_t at = 0; *same && at < a.length;)
    {
        char x[64];
        char y[64];
        const size_t part = a.length - at < sizeof(x) ? a.length - at : sizeof(x);
        litryn_authored_origin pa = a;
        litryn_authored_origin pb = b;
        pa.start += at;
        pb.start += at;
        pa.length = pb.length = part;
        TRY(litryn_authored_result_copy_origin(authored, &pa, id, source, x));
        TRY(litryn_authored_result_copy_origin(authored, &pb, id, source, y));
        *same = !memcmp(x, y, part);
        at += part;
    }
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

litryn_result litryn_document_config_collect(const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             const litryn_publishing *publishing,
                                             litryn_flow_budget *budget,
                                             litryn_document_config *out)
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
    if (!summary.structurally_valid && !publishing)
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
    if (litryn_publishing_omits(publishing, authored, ref.target))
    {
        *out = r; /* Left out: the defaults hold. */
        return LITRYN_OK;
    }
    r.declaration = ref.target;
    litryn_authored_node_info declaration;
    TRY(litryn_authored_result_node(authored, ref.target, &declaration));
    for (size_t i = 0; i < declaration.entry_count; ++i)
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(authored, ref.target, i, &entry));
        if (litryn_publishing_omits(publishing, authored, entry.target))
        {
            continue;
        }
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
        if (strcmp(name, "style") &&
            (litryn_publishing_document_option(name) || litryn_publishing_property_inherits(name)))
        {
            /* Logical story order, defaults for page producers and the document style's own
             * properties: owned and checked by the publishing graph and the composition reader. */
            continue;
        }
        /* `style` names the style the document's builds on, a declared one; the publishing graph
         * resolves it. */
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

/* The `\style` call at the document root whose subject spells the name written at `name`, or
 * null. */
static litryn_result root_style(const litryn_source *source, litryn_source_id id,
                                const litryn_authored_result *authored, litryn_flow_budget *budget,
                                litryn_authored_origin name, litryn_authored_handle *out)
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
        litryn_authored_origin spelled;
        bool same = false;
        TRY(litryn_authored_result_entry(authored, first.target, 0, &value));
        TRY(name_at(authored, value.target, budget, &spelled));
        TRY(same_name(source, id, authored, spelled, name, &same));
        if (same)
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
                                                litryn_flow_budget *budget, litryn_vector *chain)
{
    if (!chain || chain->element_size != sizeof(litryn_authored_handle))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(chain);
    if (!config || !litryn_authored_handle_is_valid(config->declaration))
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(chain, &config->declaration, 1));
    litryn_authored_origin name = {0};
    if (litryn_authored_handle_is_valid(config->style_value))
    {
        TRY(name_at(authored, config->style_value, budget, &name));
    }
    while (name.length)
    {
        litryn_authored_handle h;
        TRY(root_style(source, id, authored, budget, name, &h));
        if (!litryn_authored_handle_is_valid(h))
        {
            litryn_vector_clear(chain); /* Not this source's own: only the graph resolves it. */
            return LITRYN_OK;
        }
        /* A style met again is a cycle, which the graph reports; the look is charged. */
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, chain->length));
        const litryn_authored_handle *met = chain->data;
        for (size_t k = 0; k < chain->length; ++k)
        {
            if (litryn_authored_handle_equal(met[k], h))
            {
                litryn_vector_clear(chain);
                return LITRYN_OK;
            }
        }
        TRY(litryn_vector_append(chain, &h, 1));
        name = (litryn_authored_origin){0};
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
                TRY(name_at(authored, value.target, budget, &name));
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_document_config_publishing(const litryn_source *source, litryn_source_id id,
                                                const litryn_authored_result *authored,
                                                litryn_flow_budget *budget,
                                                const litryn_publishing *publishing, size_t story,
                                                litryn_document_config *out)
{
    litryn_authored_handle body;
    TRY(litryn_publishing_bind(publishing, source, id, authored, story, &body));
    return litryn_document_config_collect(source, id, authored, publishing, budget, out);
}

static litryn_result origin(const litryn_authored_result *authored, litryn_authored_handle node,
                            litryn_flow_budget *budget, litryn_authored_origin *out)
{
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_result_whole(authored, node, out);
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

void litryn_composition_settle(litryn_composition_spec *s)
{
    /* Squared at each hyphen (TEXT_COMPOSITION "Scoring"): 5 lets ragged text hyphenate where that
     * saves a line about a quarter of its measure short; 100 sets justified text with the hyphens
     * TeX's two passes choose, in one (PARAGRAPH_OPTIMIZATION "Hyphen frequency"). */
    if (!s->hyphen_penalty_written)
    {
        s->scoring[1] = s->justify ? 100u : 5u;
    }
}

litryn_composition_spec litryn_composition_defaults(void)
{
    /* Hyphenation on, where the text's language has patterns (LANGUAGE §6); word spacing 80% to
     * 133%; glyph scaling and letter spacing off; the hyphen penalty unwritten, so ragged text's.
     */
    return (litryn_composition_spec){.hyphenation = true,
                                     .scoring = {10, 5},
                                     .word_spacing = {80, 100, 133},
                                     .glyph_scaling = {1000000, 1000000, 1000000},
                                     .letter_spacing = {0, 0, 0}};
}

static bool range_disorder(const litryn_composition_spec *s, size_t *group);

litryn_document_config_outcome litryn_composition_validate(const litryn_composition_spec *s)
{
    if (!s)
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
    bool
        placed; /* The styles read are an element's whose `align` places it: read, given to none. */
    /* Whose left-out options are not read (LANGUAGE "Problems and their stand-ins"): the graph
     * of `authored` while it is the document's own; NULL for a library's source. */
    const litryn_publishing *publishing;
    /* The option a plan sets, read though it is left out: what is wrong with it refuses the plan,
     * which would else write it a second time. NULL where nothing is set. */
    const char *set;
} composition_reader;

/* Source spellings; a part's name is unique only within its parent record. The native
 * encodings (distances below and above the desired value) never reach source. */
static const char *const composition_names[] = {"align",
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
                                                "auto-hyphen-penalty",
                                                "direction",
                                                "composer",
                                                "protrusion-amounts"};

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
           key == LITRYN_COMPOSITION_SCORING || key == LITRYN_COMPOSITION_DIRECTION ||
           key == LITRYN_COMPOSITION_COMPOSER || key == LITRYN_COMPOSITION_PROTRUSION_AMOUNTS;
}

/* A part of the `scoring` record. */
static bool scoring_part(size_t key)
{
    return key == LITRYN_COMPOSITION_LINE_PENALTY || key == LITRYN_COMPOSITION_AUTOMATIC_PENALTY;
}

/* A range's parts in their absolute units: whole percents, parts per million and hundredths of
 * a percent, with each part's default desired value and bounds; every part lies within the bounds,
 * and a resolved record keeps min <= desired <= max. */
typedef struct range_units
{
    long unit, desired, lowest, highest;
} range_units;

/* Each range by its option (the editor reads the names and units from this table). */
static const struct
{
    const char *name;
    litryn_composition_field group;
    range_units units;
} ranges[] = {
    {"word-spacing", LITRYN_COMPOSITION_WORD_SPACING, {100, 100, 50, 200}},
    {"glyph-scaling", LITRYN_COMPOSITION_GLYPH_SCALING, {1000000, 1000000, 980000, 1020000}},
    {"letter-spacing", LITRYN_COMPOSITION_LETTER_SPACING, {10000, 0, -500, 500}}};

/* The range record a part belongs to. */
static size_t range_owner(size_t key)
{
    return key <= LITRYN_COMPOSITION_WORD_SPACING_MAX    ? LITRYN_COMPOSITION_WORD_SPACING
           : key <= LITRYN_COMPOSITION_GLYPH_SCALING_MAX ? LITRYN_COMPOSITION_GLYPH_SCALING
                                                         : LITRYN_COMPOSITION_LETTER_SPACING;
}

static range_units range_of(size_t group)
{
    size_t i = 0;
    while (i + 1 < sizeof(ranges) / sizeof(*ranges) && (size_t)ranges[i].group != group)
    {
        ++i;
    }
    return ranges[i].units;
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
     * (TEXT_COMPOSITION), so only its default is admitted. */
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

/* `hyphenate` and `protrusion`: `true|false`. */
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

/* The `align` words over one bool and one placement (LANGUAGE §6), numbered by their order here
 * (LITRYN_COMPOSITION_ALIGNMENT's values; the editor names them from this table): `justify` sets
 * its last line at the start; `center-justify` centres a justified paragraph's unjustified lines
 * (its last, and each before a `\newline`) and `end-justify` sets them at the end; `full-justify`
 * justifies them; center and end do not justify. */
static const struct
{
    const char *word;
    bool justify;
    litryn_composition_placement placement;
} alignments[] = {{"start", false, LITRYN_COMPOSITION_PLACE_START},
                  {"justify", true, LITRYN_COMPOSITION_PLACE_START},
                  {"center", false, LITRYN_COMPOSITION_PLACE_CENTER},
                  {"end", false, LITRYN_COMPOSITION_PLACE_END},
                  {"center-justify", true, LITRYN_COMPOSITION_PLACE_CENTER},
                  {"full-justify", true, LITRYN_COMPOSITION_PLACE_JUSTIFIED},
                  {"end-justify", true, LITRYN_COMPOSITION_PLACE_END},
                  {"outside", false, LITRYN_COMPOSITION_PLACE_OUTSIDE},
                  {"inside", false, LITRYN_COMPOSITION_PLACE_INSIDE},
                  {"left", false, LITRYN_COMPOSITION_PLACE_LEFT},
                  {"right", false, LITRYN_COMPOSITION_PLACE_RIGHT}};

#define ALIGNMENTS (sizeof(alignments) / sizeof(*alignments))

/* Alignment `i` set; an unwritten hyphen penalty follows (litryn_composition_settle). */
static void align(litryn_composition_spec *s, size_t i)
{
    s->justify = alignments[i].justify && !s->fitted;
    s->placement = alignments[i].placement;
    litryn_composition_settle(s);
}

/* An `align` word read; true for a word this reads as none. */
static bool alignment(const char *word, litryn_composition_spec *s)
{
    for (size_t i = 0; i < ALIGNMENTS; ++i)
    {
        if (!strcmp(word, alignments[i].word))
        {
            align(s, i);
            return false;
        }
    }
    return true;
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
    if (!scoring_part(key))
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
    s->hyphen_penalty_written =
        s->hyphen_penalty_written || key == LITRYN_COMPOSITION_AUTOMATIC_PENALTY;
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
        case LITRYN_COMPOSITION_ALIGNMENT:
            if (alignment(word, s))
            {
                return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            return LITRYN_DOCUMENT_CONFIG_RESOLVED;
        case LITRYN_COMPOSITION_HYPHENATION:
            zero = "false", one = "true", flag = &s->hyphenation;
            break;
        case LITRYN_COMPOSITION_PROTRUSION:
            zero = "false", one = "true", flag = &s->protrusion;
            break;
        case LITRYN_COMPOSITION_DIRECTION:
            if (strcmp(word, "ltr") && strcmp(word, "rtl"))
            {
                return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            s->direction = strcmp(word, "rtl") ? LITRYN_COMPOSITION_LTR : LITRYN_COMPOSITION_RTL;
            return LITRYN_DOCUMENT_CONFIG_RESOLVED;
        case LITRYN_COMPOSITION_COMPOSER:
            if (strcmp(word, "paragraph") && strcmp(word, "line"))
            {
                return LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            s->composer = strcmp(word, "line") ? LITRYN_COMPOSER_PARAGRAPH : LITRYN_COMPOSER_LINE;
            return LITRYN_DOCUMENT_CONFIG_RESOLVED;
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

/* A `protrusion-amounts` side, `left` or `right`: an exact Ratio from 0% to 100% in tenths of a
 * percent, its thousandths; a finer or larger one is refused, never rounded. */
static litryn_result amount_side(composition_reader *b, litryn_authored_handle value,
                                 unsigned short *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, value, &n));
    b->result.subject = value;
    if (!clean(n) || n.kind != LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        b->result.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                          : LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate(b->allocator, b->source, b->id, b->authored, value, b->budget,
                                 &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_RATIO)
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    const litryn_quantity_rational r = q.value.as.ratio;
    if (!r.denominator || 1000 % r.denominator || r.numerator > r.denominator ||
        (r.negative && r.numerator))
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_BOUNDS;
        return LITRYN_OK;
    }
    *out = (unsigned short)(r.numerator * (1000 / r.denominator));
    return LITRYN_OK;
}

/* A `protrusion-amounts` entry's `characters`: a nonempty String of valid UTF-8, each scalar of it
 * appended to `out` with the entry's sides. */
static litryn_result amount_characters(composition_reader *b, litryn_authored_handle value,
                                       litryn_protrusion_amount sides, litryn_vector *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, value, &n));
    b->result.subject = value;
    if (!clean(n) || n.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        b->result.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                          : LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    litryn_vector text;
    TRY(litryn_vector_init(&text, b->allocator, 1, 1));
    size_t read = 0;
    bool valid = false;
    litryn_result r = litryn_authored_decode_string(b->source, b->id, b->authored, value, b->budget,
                                                    &text, &read, &valid);
    const unsigned char *bytes = text.data;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; r == LITRYN_OK && valid && i < text.length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, bytes[i]))
        {
            sides.scalar = litryn_utf8_decoded_scalar(&decoder);
            r = litryn_vector_append(out, &sides, 1);
        }
        valid = decoder.valid;
    }
    if (r == LITRYN_OK && (!valid || decoder.have || !text.length))
    {
        b->result.outcome = LITRYN_DOCUMENT_CONFIG_BOUNDS;
    }
    litryn_vector_destroy(&text);
    return r;
}

/* `protrusion-amounts: [(characters: ".,", right: 70%), …]` (LANGUAGE §6): each entry's characters
 * take its sides, at least one written, appended to `out` as written; one entry may stand without
 * brackets, and `[]` is none. A refusal is
 * located at what it refuses: the list, an entry, or one of its fields. */
static litryn_result amounts_read(composition_reader *b, litryn_authored_handle list,
                                  litryn_vector *out)
{
    static const char *const names[] = {"characters", "left", "right"};
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, list, &n));
    b->result.amounts_part = 0;
    litryn_authored_list listed;
    TRY(litryn_authored_list_read(b->authored, list, &listed));
    if (!listed.bare &&
        (!clean(n) || n.kind != LITRYN_AUTHORED_SEQUENCE || n.child_count || n.reference_count))
    {
        b->result.outcome = n.kind == LITRYN_AUTHORED_LUA ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                                          : LITRYN_DOCUMENT_CONFIG_TYPE;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < listed.count; ++i)
    {
        litryn_authored_entry item = {.kind = LITRYN_AUTHORED_ENTRY_ELEMENT};
        litryn_authored_node_info entry;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (!listed.bare)
        {
            TRY(litryn_authored_result_entry(b->authored, list, i, &item));
        }
        TRY(litryn_authored_list_item(b->authored, &listed, i, &item.target));
        if (litryn_publishing_omits(b->publishing, b->authored, item.target))
        {
            continue;
        }
        TRY(litryn_authored_result_node(b->authored, item.target, &entry));
        b->result.subject = item.target;
        b->result.amounts_part = 0;
        if (item.kind != LITRYN_AUTHORED_ENTRY_ELEMENT || entry.kind != LITRYN_AUTHORED_RECORD ||
            !clean(entry) || entry.child_count || entry.reference_count)
        {
            b->result.outcome = entry.kind == LITRYN_AUTHORED_LUA
                                    ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                    : LITRYN_DOCUMENT_CONFIG_TYPE;
            return LITRYN_OK;
        }
        litryn_authored_handle values[3] = {litryn_authored_handle_null(),
                                            litryn_authored_handle_null(),
                                            litryn_authored_handle_null()};
        litryn_protrusion_amount sides = {0, LITRYN_PROTRUSION_UNSET, LITRYN_PROTRUSION_UNSET};
        for (size_t k = 0; k < entry.entry_count; ++k)
        {
            litryn_authored_entry e;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_entry(b->authored, item.target, k, &e));
            if (litryn_publishing_omits(b->publishing, b->authored, e.target))
            {
                continue;
            }
            b->result.subject = e.target;
            litryn_authored_handle value = litryn_authored_handle_null();
            TRY(field(b->authored, e, LITRYN_AUTHORED_ENTRY_FIELD, b->budget, &b->result.outcome,
                      &value));
            if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
            {
                return LITRYN_OK;
            }
            char name[40];
            TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, name, sizeof(name)));
            size_t at = 0;
            while (at < 3 && strcmp(name, names[at]))
            {
                ++at;
            }
            if (at == 3)
            {
                memcpy(b->result.unknown, name, sizeof(name));
                b->result.refused_parent = LITRYN_COMPOSITION_PROTRUSION_AMOUNTS;
                b->result.refused_field = LITRYN_COMPOSITION_FIELD_COUNT;
                b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
                return LITRYN_OK;
            }
            b->result.amounts_part = (unsigned)at + 1;
            if (litryn_authored_handle_is_valid(values[at]))
            {
                b->result.outcome = LITRYN_DOCUMENT_CONFIG_CONFLICT;
                return LITRYN_OK;
            }
            values[at] = value;
            if (at)
            {
                TRY(amount_side(b, value, at == 1 ? &sides.left : &sides.right));
                if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
                {
                    return LITRYN_OK;
                }
            }
        }
        b->result.subject = item.target;
        if (!litryn_authored_handle_is_valid(values[0]))
        {
            b->result.amounts_part = 1;
            b->result.outcome = LITRYN_DOCUMENT_CONFIG_MISSING;
            return LITRYN_OK;
        }
        if (!litryn_authored_handle_is_valid(values[1]) &&
            !litryn_authored_handle_is_valid(values[2]))
        {
            b->result.amounts_part = 4;
            b->result.outcome = LITRYN_DOCUMENT_CONFIG_MISSING;
            return LITRYN_OK;
        }
        b->result.amounts_part = 1;
        TRY(amount_characters(b, values[0], sides, out));
        if (b->result.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    b->result.amounts_part = 0;
    b->result.subject = list;
    return LITRYN_OK;
}

/* A list read settled, and its digest: 0 for an empty one. */
static litryn_result amounts_settle(litryn_vector *amounts, litryn_u64 *digest)
{
    *digest = 0;
    if (!amounts->length)
    {
        return LITRYN_OK;
    }
    const size_t written = amounts->length;
    litryn_protrusion_amount *scratch = NULL;
    TRY(litryn_allocate(amounts->allocator, written * sizeof(*scratch),
                        _Alignof(litryn_protrusion_amount), (void **)&scratch));
    amounts->length = litryn_protrusion_settle(amounts->data, scratch, written);
    litryn_deallocate(amounts->allocator, scratch, written * sizeof(*scratch),
                      _Alignof(litryn_protrusion_amount));
    *digest = litryn_protrusion_digest(amounts->data, amounts->length);
    return LITRYN_OK;
}

/* The field `protrusion-amounts`: its table's digest in the spec, and where it is written. */
static litryn_result composition_amounts(composition_reader *b, litryn_authored_handle value)
{
    litryn_vector amounts;
    TRY(litryn_vector_init(&amounts, b->allocator, sizeof(litryn_protrusion_amount),
                           _Alignof(litryn_protrusion_amount)));
    litryn_result r = amounts_read(b, value, &amounts);
    litryn_u64 digest = 0;
    if (r == LITRYN_OK && b->result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        r = amounts_settle(&amounts, &digest);
    }
    litryn_vector_destroy(&amounts);
    if (r == LITRYN_OK && b->result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        b->result.spec.protrusion_amounts = digest;
        b->result.amounts.source = b->source;
        b->result.amounts.id = b->id;
        b->result.amounts.authored = b->authored;
        b->result.amounts.publishing = b->publishing;
        b->result.amounts.value = value;
    }
    return r;
}

litryn_result litryn_composition_amounts_intern(litryn_allocator a,
                                                const litryn_composition_resolution *resolved,
                                                litryn_flow_budget *budget,
                                                litryn_protrusion_tables *tables)
{
    if (!resolved || !tables || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!resolved->spec.protrusion_amounts ||
        !litryn_authored_handle_is_valid(resolved->amounts.value))
    {
        return LITRYN_OK;
    }
    composition_reader b = {.allocator = a,
                            .source = resolved->amounts.source,
                            .id = resolved->amounts.id,
                            .authored = resolved->amounts.authored,
                            .budget = budget,
                            .publishing = resolved->amounts.publishing};
    litryn_vector amounts;
    TRY(litryn_vector_init(&amounts, a, sizeof(litryn_protrusion_amount),
                           _Alignof(litryn_protrusion_amount)));
    litryn_result r = amounts_read(&b, resolved->amounts.value, &amounts);
    litryn_u64 digest = 0;
    if (r == LITRYN_OK)
    {
        r = b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED ? amounts_settle(&amounts, &digest)
                                                                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = digest == resolved->spec.protrusion_amounts
                ? litryn_protrusion_intern(tables, amounts.data, amounts.length, &digest)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_destroy(&amounts);
    return r;
}

/* Whether a record writes some composition field: a flat style's own call only where one of its
 * options is of the composition class (LANGUAGE §6), a record always. */
/* The composition properties a style's record writes, one bit per top-level field; every one
 * for a record that is not its declaration's flat options. */
static litryn_result composition_fields(const composition_reader *b, litryn_authored_handle record,
                                        litryn_u32 *out)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, record, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        *out |= (1u << LITRYN_COMPOSITION_FIELD_COUNT) - 1u;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info target;
        char key[40];
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(b->authored, record, i, &e));
        TRY(litryn_authored_result_node(b->authored, e.target, &target));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING ||
            litryn_publishing_omits(b->publishing, b->authored, e.target))
        {
            continue;
        }
        TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, key, sizeof(key)));
        if (litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
            LITRYN_PROPERTY_COMPOSITION)
        {
            continue;
        }
        for (size_t j = 0; j < LITRYN_COMPOSITION_FIELD_COUNT; ++j)
        {
            if (top_field(j) && !strcmp(key, composition_names[j]))
            {
                *out |= 1u << j;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result composition_record(composition_reader *b, litryn_authored_handle handle,
                                        size_t parent)
{
    litryn_authored_node_info n;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(b->authored, handle, &n));
    /* A style's composition is its own flat options: the declaration's call, read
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
        char written[40] = "";
        litryn_authored_node_info target;
        TRY(litryn_authored_result_node(b->authored, e.target, &target));
        const bool left_out = litryn_publishing_omits(b->publishing, b->authored, e.target);
        if (left_out && b->set && target.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, written,
                         sizeof(written)));
        }
        if (left_out && (!b->set || strcmp(written, b->set)))
        {
            continue;
        }
        if (flat)
        {
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The subject. */
            }
            TRY(spelling(b->source, b->id, b->authored, e.target, b->budget, written,
                         sizeof(written)));
            const litryn_property_class kind =
                litryn_property_class_of((const unsigned char *)written, strlen(written));
            if (kind == LITRYN_PROPERTY_UNKNOWN && strcmp(written, "base") &&
                strcmp(written, "for") && !litryn_publishing_document_option(written) &&
                litryn_option_class_of((const unsigned char *)written, strlen(written)) ==
                    LITRYN_OPTION_OTHER)
            {
                /* No property at all: refused here as the graph refuses it, and named alone. An
                 * element's identifying and element-only options stand beside its properties. */
                memcpy(b->result.unknown, written, sizeof(written));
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
        b->result.subject = value;
        litryn_composition_spec passed = b->result.spec;
        litryn_composition_spec *s = &passed;
        if (!b->placed || key != LITRYN_COMPOSITION_ALIGNMENT)
        {
            s = &b->result.spec;
            b->result.specified |= 1u << key;
            b->result.scopes[key] = b->scope;
            b->result.records[key] = b->record;
            b->result.bindings[key] = e.target;
            b->result.values[key] = value;
            TRY(origin(b->authored, value, b->budget, &b->result.origins[key]));
            if (b->chain)
            {
                b->chain->present[key] |= 1u << b->scope;
                b->chain->origins[key][b->scope] = b->result.origins[key];
            }
        }
        switch (key)
        {
            case LITRYN_COMPOSITION_ALIGNMENT:
            {
                /* The choices over one bool and one placement (alignment()). */
                char chosen[24] = {0};
                litryn_authored_node_info info;
                TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
                TRY(litryn_authored_result_node(b->authored, value, &info));
                if (!clean(info) || info.kind != LITRYN_AUTHORED_SYMBOL)
                {
                    b->result.outcome = info.kind == LITRYN_AUTHORED_LUA
                                            ? LITRYN_DOCUMENT_CONFIG_UNSUPPORTED
                                            : LITRYN_DOCUMENT_CONFIG_TYPE;
                    break;
                }
                TRY(spelling(b->source, b->id, b->authored, value, b->budget, chosen,
                             sizeof(chosen)));
                if (alignment(chosen, s))
                {
                    b->result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
                }
                break;
            }
            case LITRYN_COMPOSITION_HYPHENATION:
                TRY(composition_boolean(b, value, &s->hyphenation));
                break;
            case LITRYN_COMPOSITION_PROTRUSION:
                TRY(composition_boolean(b, value, &s->protrusion));
                break;
            case LITRYN_COMPOSITION_DIRECTION:
            {
                bool rtl = false;
                TRY(composition_symbol(b, value, "ltr", "rtl", &rtl));
                s->direction = rtl ? LITRYN_COMPOSITION_RTL : LITRYN_COMPOSITION_LTR;
                break;
            }
            case LITRYN_COMPOSITION_COMPOSER:
            {
                bool line = false;
                TRY(composition_symbol(b, value, "paragraph", "line", &line));
                s->composer = line ? LITRYN_COMPOSER_LINE : LITRYN_COMPOSER_PARAGRAPH;
                break;
            }
            case LITRYN_COMPOSITION_PROTRUSION_AMOUNTS:
                /* Replaced whole: a list never merges with an inherited one. */
                TRY(composition_amounts(b, value));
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
    if (r->refused_field >= LITRYN_COMPOSITION_FIELD_COUNT)
    {
        if (r->unknown[0] == 0)
        {
            n = snprintf(text, sizeof(text),
                         "composition must be a record of the fields listed in VALUE_MATRIX");
        }
        else if (parented && r->refused_parent == LITRYN_COMPOSITION_PROTRUSION_AMOUNTS)
        {
            n = snprintf(text, sizeof(text),
                         "composition `%s` entry has no field `%s`; it accepts characters, left, "
                         "right",
                         group, r->unknown);
        }
        else if (parented)
        {
            n = snprintf(text, sizeof(text),
                         r->refused_parent != LITRYN_COMPOSITION_SCORING
                             ? "composition `%s` has no field `%s`; it accepts min, desired, max"
                             : "composition `%s` has no field `%s`; it accepts line-penalty, "
                               "auto-hyphen-penalty",
                         group, r->unknown);
        }
        else
        {
            n = snprintf(text, sizeof(text), "composition has no field `%s`", r->unknown);
        }
    }
    else
    {
        /* A part of a `protrusion-amounts` entry is named as its row is. */
        static const char *const pieces[] = {"", ".characters", ".left", ".right", ""};
        const bool amounts = r->refused_field == LITRYN_COMPOSITION_PROTRUSION_AMOUNTS;
        char property[80];
        snprintf(property, sizeof(property), "%s%s%s%s", parented ? group : "", parented ? "." : "",
                 composition_names[r->refused_field],
                 amounts && r->amounts_part < 5 ? pieces[r->amounts_part] : "");
        const litryn_value_row *row = litryn_value_matrix_find("composition", property);
        if (r->outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT)
        {
            n = snprintf(text, sizeof(text), "composition `%s` is supplied more than once",
                         property);
        }
        else if (amounts && r->amounts_part == 0)
        {
            n = snprintf(text, sizeof(text),
                         "composition `%s` expects an entry, or a list of entries, each with "
                         "characters and left, right or both",
                         property);
        }
        else if (amounts && r->amounts_part == 4)
        {
            n = snprintf(text, sizeof(text),
                         "composition `%s` entry sets neither left nor right; write one or both",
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

/* One cascade record at b->scope: the fields it writes over those inherited. `subject`: the
 * record is the subject while it is read (a declaration's), else the previous one stays. */
static litryn_result cascade_record(composition_reader *b, litryn_authored_handle record,
                                    bool subject)
{
    b->record = record;
    const unsigned inherited = b->result.specified;
    b->result.specified = 0;
    litryn_u32 fields = 0;
    TRY(composition_fields(b, record, &fields));
    const bool writes = fields != 0;
    b->result.spec.present = b->result.spec.present || writes;
    b->result.spec.optimized = b->result.spec.optimized || writes;
    if (subject)
    {
        b->result.subject = record;
    }
    TRY(composition_record(b, record, LITRYN_COMPOSITION_FIELD_COUNT));
    settle(b, inherited);
    return LITRYN_OK;
}

static litryn_result find_style(const litryn_publishing_view *model, const char *id,
                                litryn_flow_budget *budget, size_t *out)
{
    for (size_t i = 0; i < model->style_count; ++i)
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (!strcmp(id, model->styles[i].id))
        {
            *out = i;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One style of a chain at the reader's scope. A library's record is read from its own source; its
 * handles stop here. */
static litryn_result cascade_one(composition_reader *b, const litryn_publishing_style *style)
{
    const litryn_source *source = b->source;
    const litryn_source_id id = b->id;
    const litryn_authored_result *authored = b->authored;
    const litryn_publishing *publishing = b->publishing;
    const litryn_authored_handle record =
        style->library ? style->library->composition : style->composition;
    if (!litryn_authored_handle_is_valid(record))
    {
        return LITRYN_OK;
    }
    if (!style->library)
    {
        return cascade_record(b, record, true);
    }
    const litryn_authored_handle subject = b->result.subject;
    const litryn_library_view library = litryn_library_module_view(style->library->module);
    b->source = library.source;
    b->id = library.source_id;
    b->authored = library.authored;
    b->publishing = NULL;
    b->record = record;
    const unsigned inherited = b->result.specified;
    b->result.specified = 0;
    litryn_u32 fields = 0;
    TRY(composition_fields(b, record, &fields));
    const bool writes = fields != 0;
    b->result.spec.present = b->result.spec.present || writes;
    b->result.spec.optimized = b->result.spec.optimized || writes;
    b->result.subject = record;
    TRY(composition_record(b, record, LITRYN_COMPOSITION_FIELD_COUNT));
    for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
    {
        if (b->result.specified & (1u << field))
        {
            b->result.records[field] = b->result.bindings[field] = b->result.values[field] =
                litryn_authored_handle_null();
        }
    }
    b->result.subject = subject;
    b->source = source;
    b->id = id;
    b->authored = authored;
    b->publishing = publishing;
    settle(b, inherited);
    return LITRYN_OK;
}

/* The style `root` (SIZE_MAX for none) and the styles it builds on, from base to leaf, at
 * `scope`: a chain of any length, held while it is applied. */
static litryn_result cascade_style(composition_reader *b, const litryn_publishing_view *model,
                                   size_t root, litryn_composition_scope scope)
{
    size_t count = 0;
    for (size_t at = root; at != SIZE_MAX; at = model->styles[at].base)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (at >= model->style_count || count == model->style_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not a row, or a cycle. */
        }
        ++count;
    }
    b->scope = scope;
    if (!count)
    {
        return LITRYN_OK;
    }
    /* Walked base first: a chain of up to 16 in place, as most are, a deeper one held. */
    size_t small[16];
    size_t *chain = small;
    if (count > sizeof(small) / sizeof(*small))
    {
        TRY(litryn_allocate(b->allocator, count * sizeof(*chain), _Alignof(size_t),
                            (void **)&chain));
    }
    size_t n = 0;
    for (size_t at = root; at != SIZE_MAX; at = model->styles[at].base)
    {
        chain[n++] = at;
    }
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && n && b->result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        r = cascade_one(b, &model->styles[chain[--n]]);
    }
    if (chain != small)
    {
        litryn_deallocate(b->allocator, chain, count * sizeof(*chain), _Alignof(size_t));
    }
    return r;
}

/* A script or a text owner supplies this scope over its style and enclosing scopes.
 * Each extra change is inherited and has no source record to edit. */
static void implicit_scope(composition_reader *b, const litryn_composition_spec *implicit)
{
    const litryn_composition_spec before = b->result.spec;
    b->result.spec = *implicit;
    b->result.spec.present = before.present;
    b->result.spec.optimized = before.optimized;
    for (size_t f = 0; f < LITRYN_COMPOSITION_FIELD_COUNT; ++f)
    {
        /* The built-in, tab-sensitive placement has no written alignment value. */
        if ((f == LITRYN_COMPOSITION_ALIGNMENT && before.placement != implicit->placement) ||
            litryn_composition_value(&before, (litryn_composition_field)f) !=
                litryn_composition_value(&b->result.spec, (litryn_composition_field)f))
        {
            b->result.scopes[f] = LITRYN_COMPOSITION_ENCLOSING_SCOPE;
            b->result.records[f] = b->result.bindings[f] = b->result.values[f] =
                litryn_authored_handle_null();
            b->result.origins[f] = (litryn_authored_origin){0};
        }
    }
    if (before.protrusion_amounts != implicit->protrusion_amounts)
    {
        const size_t f = LITRYN_COMPOSITION_PROTRUSION_AMOUNTS;
        b->result.scopes[f] = LITRYN_COMPOSITION_ENCLOSING_SCOPE;
        b->result.records[f] = b->result.bindings[f] = b->result.values[f] =
            b->result.amounts.value = litryn_authored_handle_null();
        b->result.origins[f] = (litryn_authored_origin){0};
    }
}

/* Whether another of an element's styles of the same specificity builds on styles[k]. */
static litryn_result refined_among(const litryn_publishing_view *model, const size_t *styles,
                                   size_t count, size_t k, litryn_flow_budget *budget, bool *out)
{
    *out = false;
    if (styles[k] >= model->style_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t j = 0; j < count && !*out; ++j)
    {
        if (j == k || styles[j] >= model->style_count ||
            model->styles[styles[j]].specificity != model->styles[styles[k]].specificity)
        {
            continue;
        }
        /* An acyclic chain of any length. */
        size_t at = model->styles[styles[j]].base;
        for (size_t steps = 0; steps < model->style_count && at < model->style_count && !*out;
             ++steps, at = model->styles[at].base)
        {
            TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            *out = at == styles[k];
        }
    }
    return LITRYN_OK;
}

static litryn_result
resolve_composition(litryn_allocator a, const litryn_source *source, litryn_source_id id,
                    const litryn_authored_result *authored, litryn_flow_budget *budget,
                    litryn_composition_resolution *out, const litryn_publishing *publishing,
                    size_t story, const litryn_composition_spec *base,
                    const litryn_composition_layer *enclosing, size_t enclosing_count,
                    const char *paragraph_style, const size_t *styles, size_t style_count,
                    bool placed, litryn_authored_handle local,
                    const litryn_composition_spec *implicit, litryn_composition_chain *suppliers)
{
    if (!out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_config config;
    if (publishing && story == SIZE_MAX && paragraph_style)
    {
        /* Without a paragraph style this is the document's style alone. */
        size_t named;
        TRY(litryn_publishing_named_style(publishing, source, id, authored, paragraph_style, &named,
                                          NULL));
    }
    TRY(publishing && story != SIZE_MAX
            ? litryn_document_config_publishing(source, id, authored, budget, publishing, story,
                                                &config)
            : litryn_document_config_collect(source, id, authored, publishing, budget, &config));
    composition_reader b = {.allocator = a,
                            .source = source,
                            .id = id,
                            .authored = authored,
                            .budget = budget,
                            .chain = suppliers,
                            .publishing = publishing,
                            .result = {.refused_parent = LITRYN_COMPOSITION_FIELD_COUNT,
                                       .refused_field = LITRYN_COMPOSITION_FIELD_COUNT,
                                       .outcome = config.outcome,
                                       .subject = config.subject,
                                       .spec = base ? *base : litryn_composition_defaults()}};
    if (publishing && !base)
    {
        litryn_publishing_view model;
        TRY(litryn_publishing_get(publishing, &model));
        b.result.spec.fitted = litryn_publishing_story_fitted(&model, story);
    }
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        b.result.records[i] = b.result.bindings[i] = b.result.values[i] =
            litryn_authored_handle_null();
    }
    b.result.amounts.value = litryn_authored_handle_null();
    if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
        litryn_authored_handle_is_valid(config.declaration) && !publishing && !base)
    {
        /* Without the graph, the document's style is this source's own declaration chain,
         * applied from base to leaf exactly as the graph's walk applies it. */
        litryn_vector chain;
        TRY(litryn_vector_init(&chain, a, sizeof(litryn_authored_handle),
                               _Alignof(litryn_authored_handle)));
        litryn_result r =
            litryn_document_style_local_chain(source, id, authored, &config, budget, &chain);
        size_t count = r == LITRYN_OK ? chain.length : 0;
        if (r == LITRYN_OK && !count)
        {
            b.result.outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            b.result.subject = config.style_value;
        }
        b.scope = LITRYN_COMPOSITION_DOCUMENT_SCOPE;
        const litryn_authored_handle *records = chain.data;
        while (r == LITRYN_OK && count && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            r = cascade_record(&b, records[--count], true);
        }
        litryn_vector_destroy(&chain);
        TRY(r);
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
            TRY(find_style(&model, paragraph_style, budget, &paragraph_index));
        }
        if (!base)
        {
            /* The document's style is the root below the paragraph's; a text
             * owner takes no style (LANGUAGE §6). */
            TRY(cascade_style(&b, &model, model.document_style, LITRYN_COMPOSITION_DOCUMENT_SCOPE));
        }
        /* Each enclosing paragraph scope, the outermost first (LANGUAGE §6 step 4). */
        for (size_t i = 0;
             i < enclosing_count && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED; ++i)
        {
            size_t at = SIZE_MAX;
            if (enclosing[i].style && enclosing[i].style[0])
            {
                TRY(find_style(&model, enclosing[i].style, budget, &at));
            }
            b.placed = enclosing[i].placed;
            TRY(cascade_style(&b, &model, at, LITRYN_COMPOSITION_ENCLOSING_SCOPE));
            b.placed = false;
            if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
                litryn_authored_handle_is_valid(enclosing[i].local))
            {
                b.scope = LITRYN_COMPOSITION_ENCLOSING_SCOPE;
                TRY(cascade_record(&b, enclosing[i].local, false));
            }
            if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && enclosing[i].implicit)
            {
                implicit_scope(&b, enclosing[i].implicit);
            }
        }
        /* An element's styles, the least specific first: per property the most specific that
         * sets it wins (LANGUAGE §6 "Resolution"); one another of its specificity builds on is
         * applied in that one's chain, which refines it. */
        b.placed = placed;
        for (size_t k = style_count;
             k-- > 0 && b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED;)
        {
            bool refined = false;
            TRY(refined_among(&model, styles, style_count, k, budget, &refined));
            if (!refined)
            {
                TRY(cascade_style(&b, &model, styles[k], LITRYN_COMPOSITION_PARAGRAPH_SCOPE));
            }
        }
        b.placed = false;
        TRY(cascade_style(&b, &model, paragraph_index, LITRYN_COMPOSITION_PARAGRAPH_SCOPE));
        if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && implicit)
        {
            implicit_scope(&b, implicit);
        }
    }
    if (b.result.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
        litryn_authored_handle_is_valid(local))
    {
        b.scope = LITRYN_COMPOSITION_LOCAL_SCOPE;
        TRY(cascade_record(&b, local, false));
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
    return resolve_composition(a, source, id, authored, budget, out, NULL, 0, NULL, NULL, 0, NULL,
                               NULL, 0, false, litryn_authored_handle_null(), NULL, NULL);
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
    return resolve_composition(a, source, id, authored, budget, out, publishing, story, NULL, NULL,
                               0, NULL, NULL, 0, false, litryn_authored_handle_null(), NULL, NULL);
}

litryn_result litryn_composition_style_writes(const litryn_source *source, litryn_source_id id,
                                              const litryn_authored_result *authored,
                                              litryn_flow_budget *budget,
                                              const litryn_publishing *publishing,
                                              const char *style, bool *out)
{
    if (!publishing || !style || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    size_t at = 0;
    while (at < model.style_count && strcmp(model.styles[at].id, style))
    {
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        ++at;
    }
    litryn_u32 fields = 0;
    TRY(litryn_composition_style_fields(source, id, authored, budget, publishing, at, &fields));
    *out = fields != 0;
    return LITRYN_OK;
}

litryn_result litryn_composition_style_fields(const litryn_source *source, litryn_source_id id,
                                              const litryn_authored_result *authored,
                                              litryn_flow_budget *budget,
                                              const litryn_publishing *publishing, size_t style,
                                              litryn_u32 *out)
{
    if (!publishing || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = 0;
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    size_t at = style;
    /* An acyclic chain of any length. */
    for (size_t steps = 0; steps < model.style_count && at < model.style_count;
         ++steps, at = model.styles[at].base)
    {
        const litryn_publishing_style *s = &model.styles[at];
        composition_reader b = {.source = source,
                                .id = id,
                                .authored = authored,
                                .budget = budget,
                                .publishing = s->library ? NULL : publishing};
        b.record = s->library ? s->library->composition : s->composition;
        if (!litryn_authored_handle_is_valid(b.record))
        {
            continue;
        }
        /* A library's record is read from its own source. */
        if (s->library)
        {
            const litryn_library_view library = litryn_library_module_view(s->library->module);
            b.source = library.source;
            b.id = library.source_id;
            b.authored = library.authored;
        }
        TRY(composition_fields(&b, b.record, out));
    }
    return LITRYN_OK;
}

void litryn_composition_field_label(litryn_composition_field field, char out[48])
{
    const bool part = range_key((size_t)field);
    (void)snprintf(out, 48, "%s%s%s", part ? composition_names[range_owner((size_t)field)] : "",
                   part ? "." : "", composition_names[field]);
}

litryn_result litryn_composition_resolve_chain(
    litryn_allocator a, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, litryn_flow_budget *budget,
    const litryn_publishing *publishing, size_t story, const litryn_composition_layer *enclosing,
    size_t count, const char *paragraph_style, litryn_authored_handle local,
    const litryn_composition_spec *implicit, litryn_composition_resolution *out,
    litryn_composition_chain *chain)
{
    if (!publishing || !chain || (count && !enclosing))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *chain = (litryn_composition_chain){0};
    return resolve_composition(a, source, id, authored, budget, out, publishing, story, NULL,
                               enclosing, count, paragraph_style, NULL, 0, false, local, implicit,
                               chain);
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
    return resolve_composition(a, source, id, authored, budget, out, publishing, story, NULL, NULL,
                               0, paragraph_style, NULL, 0, false, local, NULL, NULL);
}

litryn_result litryn_composition_resolve_enclosed(
    litryn_allocator a, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, litryn_flow_budget *budget,
    const litryn_publishing *publishing, size_t story, const litryn_composition_layer *enclosing,
    size_t count, const char *paragraph_style, litryn_authored_handle local,
    const litryn_composition_spec *implicit, litryn_composition_resolution *out)
{
    if (!publishing || (count && !enclosing))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return resolve_composition(a, source, id, authored, budget, out, publishing, story, NULL,
                               enclosing, count, paragraph_style, NULL, 0, false, local, implicit,
                               NULL);
}

litryn_result
litryn_composition_resolve_over(litryn_allocator a, const litryn_source *source,
                                litryn_source_id id, const litryn_authored_result *authored,
                                litryn_flow_budget *budget, const litryn_publishing *publishing,
                                const litryn_composition_spec *base, const char *paragraph_style,
                                litryn_authored_handle local, litryn_composition_resolution *out)
{
    if (!publishing || !base)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return resolve_composition(a, source, id, authored, budget, out, publishing, SIZE_MAX, base,
                               NULL, 0, paragraph_style, NULL, 0, false, local, NULL, NULL);
}

litryn_result
litryn_composition_resolve_styles(litryn_allocator a, const litryn_source *source,
                                  litryn_source_id id, const litryn_authored_result *authored,
                                  litryn_flow_budget *budget, const litryn_publishing *publishing,
                                  size_t story, const litryn_composition_spec *base,
                                  const size_t *styles, size_t count, bool placed,
                                  litryn_authored_handle local, litryn_composition_resolution *out)
{
    if (!publishing || (count && !styles))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return resolve_composition(a, source, id, authored, budget, out, publishing,
                               base ? SIZE_MAX : story, base, NULL, 0, NULL, styles, count, placed,
                               local, NULL, NULL);
}

/* Its tag, `length` bytes copied from `bytes` (or left for the caller to write, when NULL),
 * in place of any before. */
static litryn_result language_hold(litryn_document_language *language, const void *bytes,
                                   size_t length)
{
    litryn_deallocate(language->allocator, language->text, language->length, 1);
    language->text = NULL;
    language->length = 0;
    if (!length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(language->allocator, length, 1, (void **)&language->text));
    if (bytes)
    {
        memcpy(language->text, bytes, length);
    }
    language->length = length;
    return LITRYN_OK;
}

void litryn_document_language_destroy(litryn_document_language *language)
{
    if (language)
    {
        litryn_deallocate(language->allocator, language->text, language->length, 1);
        language->text = NULL;
        language->length = 0;
    }
}

/* The nearest style of a local chain, leaf first, that sets `language`, kept in *record. */
static litryn_result local_language(const litryn_source *source, litryn_source_id id,
                                    const litryn_authored_result *authored,
                                    litryn_flow_budget *budget, const litryn_authored_handle *chain,
                                    size_t count, litryn_authored_handle *record)
{
    for (size_t k = 0; k < count && !litryn_authored_handle_is_valid(*record); ++k)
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
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue;
            }
            TRY(spelling(source, id, authored, e.target, budget, key, sizeof(key)));
            if (!strcmp(key, "language"))
            {
                *record = chain[k];
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result language_resolve(const litryn_source *source, litryn_source_id id,
                                      const litryn_authored_result *authored,
                                      const litryn_document_config *config,
                                      const litryn_publishing *publishing,
                                      litryn_flow_budget *budget, litryn_allocator allocator,
                                      litryn_document_language *out)
{
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    out->outcome = config->outcome;
    if (out->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        !litryn_authored_handle_is_valid(config->declaration))
    {
        return LITRYN_OK;
    }
    /* The nearest style of the document style's chain that sets `language` supplies it. */
    litryn_authored_handle record = litryn_authored_handle_null();
    if (!publishing)
    {
        /* Without the graph: this source's own chain, leaf first. */
        litryn_vector chain;
        TRY(litryn_vector_init(&chain, allocator, sizeof(litryn_authored_handle),
                               _Alignof(litryn_authored_handle)));
        litryn_result r =
            litryn_document_style_local_chain(source, id, authored, config, budget, &chain);
        if (r == LITRYN_OK && !chain.length)
        {
            out->outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
        }
        r = r == LITRYN_OK
                ? local_language(source, id, authored, budget, chain.data, chain.length, &record)
                : r;
        litryn_vector_destroy(&chain);
        TRY(r);
    }
    litryn_publishing_view view = {.document_style = SIZE_MAX};
    if (publishing)
    {
        TRY(litryn_publishing_get(publishing, &view));
    }
    const litryn_publishing_style *style =
        litryn_publishing_style_sets(&view, view.document_style, LITRYN_PRESENTATION_LANGUAGE);
    TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    for (size_t k = 0; style && style->library && k < style->library->typed_count; ++k)
    {
        const litryn_content_property *p = &style->library->typed[k];
        if (p->kind == LITRYN_PRESENTATION_LANGUAGE)
        {
            out->present = true; /* A library's: no source origin here to edit. */
            TRY(language_hold(out, p->as.text.data, p->as.text.length));
        }
    }
    if (style && !style->library)
    {
        record = style->properties;
    }
    if (!litryn_authored_handle_is_valid(record))
    {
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
        out->present = true;
        TRY(field(authored, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, budget, &out->outcome,
                  &out->value));
        if (out->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            break;
        }
        litryn_authored_node_info value;
        TRY(litryn_authored_result_node(authored, out->value, &value));
        if (!clean(value) || value.child_count || value.entry_count || value.reference_count)
        {
            out->outcome = LITRYN_DOCUMENT_CONFIG_STRUCTURE;
            break;
        }
        TRY(origin(authored, out->value, budget, &out->origin));
        if (value.kind == LITRYN_AUTHORED_SYMBOL)
        {
            litryn_authored_origin written;
            TRY(name_at(authored, out->value, budget, &written));
            TRY(language_hold(out, NULL, written.length));
            if (written.length)
            {
                TRY(litryn_authored_result_copy_origin(authored, &written, id, source, out->text));
            }
        }
        else if (value.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            litryn_vector decoded;
            TRY(litryn_vector_init(&decoded, allocator, 1, 1));
            bool valid = false;
            size_t copied = 0;
            litryn_result status = litryn_authored_decode_string(source, id, authored, out->value,
                                                                 budget, &decoded, &copied, &valid);
            if (status == LITRYN_OK && !valid)
            {
                out->outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
            }
            else if (status == LITRYN_OK)
            {
                status = language_hold(out, decoded.data, decoded.length);
            }
            litryn_vector_destroy(&decoded);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        else
        {
            out->outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        }
        if (out->outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
            !litryn_presentation_language(out->text, out->length))
        {
            out->outcome = LITRYN_DOCUMENT_CONFIG_TYPE;
        }
        if (out->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            break;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_document_language_resolve(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_document_config *config,
    const litryn_publishing *publishing, litryn_flow_budget *budget, litryn_document_language *out)
{
    if (!source || !authored || !config || !out || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_language r = {.allocator = allocator, .value = litryn_authored_handle_null()};
    const litryn_result status =
        language_resolve(source, id, authored, config, publishing, budget, allocator, &r);
    if (status != LITRYN_OK)
    {
        litryn_document_language_destroy(&r);
        r = (litryn_document_language){.allocator = allocator,
                                       .value = litryn_authored_handle_null()};
    }
    *out = r;
    return status;
}

litryn_result litryn_composition_value_text(litryn_composition_field key, long value, char out[64])
{
    if (scoring_part((size_t)key))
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
        case LITRYN_COMPOSITION_ALIGNMENT:
            if (value < 0 || (unsigned long)value >= ALIGNMENTS)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            snprintf(out, 64, "%s", alignments[value].word);
            return LITRYN_OK;
        case LITRYN_COMPOSITION_HYPHENATION:
        case LITRYN_COMPOSITION_PROTRUSION:
            zero = "false";
            one = "true";
            break;
        case LITRYN_COMPOSITION_DIRECTION:
            /* From the text is no value: it is the absence of one. */
            if (value != LITRYN_COMPOSITION_LTR && value != LITRYN_COMPOSITION_RTL)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            snprintf(out, 64, "%s", value == LITRYN_COMPOSITION_LTR ? "ltr" : "rtl");
            return LITRYN_OK;
        case LITRYN_COMPOSITION_COMPOSER:
            zero = "paragraph";
            one = "line";
            break;
        case LITRYN_COMPOSITION_PROTRUSION_AMOUNTS:
            /* A table is written as its list; the one value a number spells is none. */
            if (value)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            snprintf(out, 64, "[]");
            return LITRYN_OK;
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
        case LITRYN_COMPOSITION_ALIGNMENT:
            for (size_t i = 0; i < ALIGNMENTS; ++i)
            {
                if (alignments[i].justify == s->justify && alignments[i].placement == s->placement)
                {
                    return (long)i;
                }
            }
            return 0;
        case LITRYN_COMPOSITION_HYPHENATION:
            return s->hyphenation;
        case LITRYN_COMPOSITION_PROTRUSION:
            return s->protrusion;
        case LITRYN_COMPOSITION_DIRECTION:
            return (long)s->direction;
        case LITRYN_COMPOSITION_COMPOSER:
            return (long)s->composer;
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
        case LITRYN_COMPOSITION_ALIGNMENT:
            align(s, (size_t)value);
            break;
        case LITRYN_COMPOSITION_HYPHENATION:
            s->hyphenation = value != 0;
            break;
        case LITRYN_COMPOSITION_PROTRUSION:
            s->protrusion = value != 0;
            break;
        case LITRYN_COMPOSITION_DIRECTION:
            s->direction = (litryn_composition_direction)value;
            break;
        case LITRYN_COMPOSITION_COMPOSER:
            s->composer = value ? LITRYN_COMPOSER_LINE : LITRYN_COMPOSER_PARAGRAPH;
            break;
        case LITRYN_COMPOSITION_PROTRUSION_AMOUNTS:
            s->protrusion_amounts = 0;
            break;
        case LITRYN_COMPOSITION_LINE_PENALTY:
        case LITRYN_COMPOSITION_AUTOMATIC_PENALTY:
            s->scoring[key - LITRYN_COMPOSITION_LINE_PENALTY] = (unsigned)value;
            s->hyphen_penalty_written =
                s->hyphen_penalty_written || key == LITRYN_COMPOSITION_AUTOMATIC_PENALTY;
            break;
        default:
            return range_part(s, (size_t)key, value);
    }
    return LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* A value that stands for a field when only its name matters, as when it is reset. */
static long composition_placeholder(size_t key)
{
    return key == LITRYN_COMPOSITION_DIRECTION ? 1
           : range_key(key)                    ? range_of(range_owner(key)).desired
                                               : 0;
}

static size_t composition_parent(size_t key)
{
    if (scoring_part(key))
    {
        return LITRYN_COMPOSITION_SCORING;
    }
    return range_key(key) ? range_owner(key) : LITRYN_COMPOSITION_FIELD_COUNT;
}

litryn_result litryn_composition_options_text(const litryn_composition_field *fields,
                                              const long *values, size_t count, bool spaced,
                                              litryn_composition_spec *out_spec, char *out,
                                              size_t capacity)
{
    if ((count && (!fields || !values)) || !out_spec || !out || !capacity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_spec spec = litryn_composition_defaults();
    spec.present = spec.optimized = true;
    unsigned seen = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t key = (size_t)fields[i];
        /* A record field has no value of its own; a field is written once. */
        if (key >= LITRYN_COMPOSITION_FIELD_COUNT || (seen & (1u << key)) ||
            litryn_composition_set(&spec, fields[i], values[i]) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        seen |= 1u << key;
    }
    if (litryn_composition_validate(&spec) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In the caller's order; a record's parts are written together where its first part is. */
    const char *const comma = spaced ? ", " : ",";
    const char *const colon = spaced ? ": " : ":";
    size_t used = 0;
    unsigned written = 0;
    out[0] = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t key = (size_t)fields[i];
        const size_t parent = composition_parent(key);
        if (written & (1u << key))
        {
            continue;
        }
        int n = snprintf(out + used, capacity - used, "%s%s%s", used ? comma : "",
                         composition_names[parent < LITRYN_COMPOSITION_FIELD_COUNT ? parent : key],
                         colon);
        if (n < 0 || (size_t)n >= capacity - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
        size_t first = used;
        for (size_t j = i; j < count; ++j)
        {
            const size_t part = (size_t)fields[j];
            if (j != i &&
                (parent == LITRYN_COMPOSITION_FIELD_COUNT || composition_parent(part) != parent))
            {
                continue;
            }
            char value[64];
            if (litryn_composition_value_text(fields[j], values[j], value) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            n = parent == LITRYN_COMPOSITION_FIELD_COUNT
                    ? snprintf(out + used, capacity - used, "%s", value)
                    : snprintf(out + used, capacity - used, "%s%s%s%s", used == first ? "(" : comma,
                               composition_names[part], colon, value);
            if (n < 0 || (size_t)n >= capacity - used)
            {
                return LITRYN_ERROR_LIMIT;
            }
            used += (size_t)n;
            written |= 1u << part;
        }
        if (parent != LITRYN_COMPOSITION_FIELD_COUNT)
        {
            if (used + 1 >= capacity)
            {
                return LITRYN_ERROR_LIMIT;
            }
            out[used++] = ')';
            out[used] = 0;
        }
    }
    *out_spec = spec;
    return LITRYN_OK;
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
        source, revision, owner, record, values, bindings, LITRYN_COMPOSITION_FIELD_COUNT,
        specified, field_key, inherit, false, record_name, name, encoded, bytes, capacity, out);
}

/* Whether the bytes at `at` hold a `--` comment; composition records hold no strings. */
static litryn_result holds_comment(const litryn_source *source, litryn_u64 revision,
                                   litryn_authored_origin at, bool *out)
{
    unsigned char held[512];
    if (at.length > sizeof(held))
    {
        *out = true; /* Only comments make one part's record this long: the part goes alone. */
        return LITRYN_OK;
    }
    TRY(litryn_source_copy(source, revision, at.start, at.length, held));
    *out = false;
    for (size_t i = 0; i + 1 < at.length; ++i)
    {
        *out = *out || (held[i] == '-' && held[i + 1] == '-');
    }
    return LITRYN_OK;
}

static litryn_result
composition_plan_at(litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
                    const litryn_authored_result *authored, const litryn_publishing *publishing,
                    litryn_u64 revision, litryn_authored_origin owner_arguments,
                    litryn_authored_handle record_handle, litryn_composition_field key, long value,
                    bool inherit, char *bytes, size_t capacity, litryn_publishing_style_plan *out)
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
    const size_t parent = composition_parent((size_t)key);
    litryn_flow_budget budget = {
        .max_visits = 65536, .max_bytes = 1048576, .max_depth = 16, .max_records = 65536};
    composition_reader reader = {
        .allocator = allocator,
        .source = source,
        .id = id,
        .authored = authored,
        .budget = &budget,
        .result = {.spec = litryn_composition_defaults()},
        .publishing = publishing,
        .set = composition_names[parent == LITRYN_COMPOSITION_FIELD_COUNT ? (size_t)key : parent]};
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
    /* A style's composition options share its argument list. */
    record = owner_arguments;
    const litryn_composition_resolution *local = &reader.result;
    if (parent == LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return composition_group_plan(source, authored, revision, local, &budget,
                                      LITRYN_COMPOSITION_FIELD_COUNT, owner_arguments, record,
                                      (size_t)key, inherit, NULL, composition_names[key], spelling,
                                      bytes, capacity, out);
    }
    const char *name = composition_names[key];
    const char *group_name = composition_names[parent];
    char nested[128];
    snprintf(nested, sizeof(nested), "(%s%s%s)", name,
             litryn_form_colon(litryn_form_compact(source, revision, owner_arguments, false)),
             spelling);
    if (!(local->specified & (1u << parent)))
    {
        if (inherit)
        {
            *out = (litryn_publishing_style_plan){0};
            return LITRYN_OK;
        }
        /* The record is introduced at this declaration with this one part. */
        return composition_group_plan(
            source, authored, revision, local, &budget, LITRYN_COMPOSITION_FIELD_COUNT,
            owner_arguments, record, parent, false, NULL, group_name, nested, bytes, capacity, out);
    }
    /* Each part merges by name: only this one is written or removed. Removing a record's last part
     * removes the record, `scoring:(line-penalty:10)` going whole rather than leaving
     * `scoring:()`; a record holding a comment keeps it and loses only the part. */
    unsigned parts = 0;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        if ((local->specified & (1u << i)) && composition_parent(i) == parent)
        {
            parts |= 1u << i;
        }
    }
    if (inherit && parts == 1u << (size_t)key)
    {
        bool remark;
        TRY(holds_comment(source, revision, local->origins[parent], &remark));
        if (!remark)
        {
            return composition_group_plan(source, authored, revision, local, &budget,
                                          LITRYN_COMPOSITION_FIELD_COUNT, owner_arguments, record,
                                          parent, true, NULL, group_name, nested, bytes, capacity,
                                          out);
        }
    }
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
    size_t named;
    TRY(litryn_publishing_named_style(publishing, source, id, authored, style_id, &named, NULL));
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
    return composition_plan_at(allocator, source, id, authored, publishing, revision, style->whole,
                               style->composition, key, value, inherit, bytes, capacity, out);
}

bool litryn_composition_scope_takes(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_BLOCK || form == LITRYN_AUTHORED_CORE_HEADING ||
           form == LITRYN_AUTHORED_CORE_ITEM || form == LITRYN_AUTHORED_CORE_CAPTION ||
           form == LITRYN_AUTHORED_CORE_CELL;
}

litryn_result litryn_composition_change(litryn_composition_field key, long value, bool inherit,
                                        char spelling[64], litryn_option_change *out)
{
    if ((size_t)key >= LITRYN_COMPOSITION_FIELD_COUNT || !spelling || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t parent = composition_parent((size_t)key);
    const bool part = parent != LITRYN_COMPOSITION_FIELD_COUNT;
    TRY(inherit ? LITRYN_OK : litryn_composition_value_text(key, value, spelling));
    *out = (litryn_option_change){.name = composition_names[part ? parent : (size_t)key],
                                  .part = part ? composition_names[key] : NULL,
                                  .spelling = inherit ? NULL : (const unsigned char *)spelling,
                                  .length = inherit ? 0 : strlen(spelling)};
    return LITRYN_OK;
}

litryn_result litryn_options_positional(const litryn_source *source, litryn_source_id id,
                                        const litryn_authored_result *authored,
                                        litryn_authored_handle argument, bool *named,
                                        litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    litryn_authored_entry held;
    litryn_authored_origin value;
    unsigned char first = 0;
    *named = false;
    TRY(litryn_authored_result_whole(authored, argument, out));
    TRY(litryn_authored_result_node(authored, argument, &info));
    if (info.entry_count != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_entry(authored, argument, 0, &held));
    TRY(litryn_authored_result_whole(authored, held.target, &value));
    /* The value of `(intro)` stands behind a parenthesis, that of `target: intro` behind a name. */
    if (value.start > out->start)
    {
        litryn_authored_origin byte = *out;
        byte.length = 1;
        TRY(litryn_authored_result_copy_origin(authored, &byte, id, source, &first));
    }
    *named = (first | 32) >= 'a' && (first | 32) <= 'z';
    *out = *named ? value : *out;
    return LITRYN_OK;
}

/* An entry of a parenthesised list: a call's argument or a record's field. */
typedef struct list_entry
{
    litryn_authored_origin whole, value; /* An argument written without a name has no value. */
    litryn_authored_handle value_node;
    bool positional; /* An argument without a name of its own: the subject, by name too. */
    char name[40];   /* Of an \\align's value, `align`, which the call's own name is. */
} list_entry;

/* Whether an entry is its call's subject (LANGUAGE §2): the first argument written without a name,
 * or the one written by the subject's. */
static bool entry_subject(const list_entry *items, size_t i)
{
    return items[i].positional && (!i || items[i].value.length);
}

/* The entries `owner` writes in its list, in source order: a call's arguments (its Content
 * left out) or a record's fields. Anything with issues, or written in another file, refuses. */
static litryn_result list_read(const litryn_source *source, litryn_source_id id,
                               const litryn_authored_result *authored, litryn_authored_handle owner,
                               bool call, litryn_flow_budget *budget, litryn_vector *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, owner, &n));
    if (!(call ? call_clean(n) : clean(n)) ||
        n.kind != (call ? LITRYN_AUTHORED_CONSTRUCT_INVOCATION : LITRYN_AUTHORED_RECORD))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(authored, owner, i, &e));
        if (call && e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info t;
        TRY(litryn_authored_result_node(authored, e.target, &t));
        if (e.kind != (call ? LITRYN_AUTHORED_ENTRY_ARGUMENT : LITRYN_AUTHORED_ENTRY_FIELD) ||
            !clean(t))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        list_entry item = {.value_node = litryn_authored_handle_null()};
        TRY(origin(authored, e.target, budget, &item.whole));
        if (t.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && call)
        {
            bool named;
            item.positional = true;
            TRY(litryn_options_positional(source, id, authored, e.target, &named, &item.value));
            item.value.length = named ? item.value.length : 0;
        }
        else if (t.kind == LITRYN_AUTHORED_BINDING && t.entry_count == 1)
        {
            litryn_authored_entry v;
            TRY(spelling(source, id, authored, e.target, budget, item.name, sizeof(item.name)));
            TRY(litryn_authored_result_entry(authored, e.target, 0, &v));
            if (v.kind != LITRYN_AUTHORED_ENTRY_VALUE)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            item.value_node = v.target;
            TRY(origin(authored, v.target, budget, &item.value));
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (item.whole.source_entry || item.value.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(out, &item, 1));
        /* A subject written by name is its call's first argument wherever the list holds it. */
        list_entry *const items = out->data;
        for (size_t at = out->length - 1; at && items[at - 1].whole.start > item.whole.start; --at)
        {
            items[at] = items[at - 1];
            items[at - 1] = item;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_options_read(const litryn_source *source, litryn_source_id id,
                                  const litryn_authored_result *authored,
                                  litryn_authored_handle call, litryn_vector *out)
{
    if (!source || !authored || !out || out->element_size != sizeof(litryn_option_written))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_flow_budget budget = {
        .max_visits = 65536, .max_bytes = 1048576, .max_depth = 16, .max_records = 65536};
    litryn_vector entries = {0};
    litryn_result r =
        litryn_vector_init(&entries, out->allocator, sizeof(list_entry), _Alignof(list_entry));
    litryn_authored_node_info node;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_node(authored, call, &node);
    }
    if (r == LITRYN_OK)
    {
        r = list_read(source, id, authored, call, node.kind != LITRYN_AUTHORED_RECORD, &budget,
                      &entries);
    }
    const list_entry *items = entries.data;
    for (size_t i = 0; r == LITRYN_OK && i < entries.length; ++i)
    {
        if (items[i].positional)
        {
            continue;
        }
        litryn_option_written written = {
            .binding = items[i].whole, .value = items[i].value, .value_node = items[i].value_node};
        memcpy(written.name, items[i].name, sizeof(written.name));
        r = litryn_vector_append(out, &written, 1);
    }
    litryn_vector_destroy(&entries);
    return r;
}

/* Whether code bytes hold a `--` comment outside a string (FRONTEND "Comments and Lua"). */
static bool code_comment(const unsigned char *bytes, size_t length)
{
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < length; ++i)
    {
        if (quoted)
        {
            quoted = escaped || bytes[i] != '"';
            escaped = !escaped && bytes[i] == '\\';
        }
        else if (bytes[i] == '"')
        {
            quoted = true;
        }
        else if (bytes[i] == '-' && i + 1 < length && bytes[i + 1] == '-')
        {
            return true;
        }
    }
    return false;
}

static litryn_result put(litryn_vector *out, const void *bytes, size_t length)
{
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* A value the editor spelled, in the list's spacing. */
static litryn_result put_value(litryn_vector *out, const void *value, size_t length, bool compact)
{
    const size_t at = out->length;
    TRY(put(out, value, length));
    out->length = compact ? at + litryn_form_tight((char *)out->data + at, length) : out->length;
    return LITRYN_OK;
}

/* A new binding, `name:value` in the list's spacing. */
static litryn_result put_binding(litryn_vector *out, const char *name, const char *colon,
                                 const void *value, size_t length)
{
    TRY(put(out, name, strlen(name)));
    TRY(put(out, colon, strlen(colon)));
    return put_value(out, value, length, !colon[1]);
}

/* An edge of a record, in one reading of its call. */
typedef struct edge_reading
{
    const litryn_source *source;
    litryn_source_id id;
    litryn_u64 revision;
    const litryn_authored_result *authored;
    unsigned side;
    const unsigned char *spelled; /* Its new length, or NULL to take it away. */
    size_t length;
} edge_reading;

/* Whether `written` is spelled as the edge's new length is; its bytes into `held`. */
static litryn_result edge_same(const edge_reading *r, litryn_authored_origin written,
                               litryn_vector *held, bool *out)
{
    *out = false;
    if (!r->spelled || written.length != r->length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(held, r->length));
    TRY(litryn_source_copy(r->source, r->revision, written.start, r->length, held->data));
    *out = !memcmp(held->data, r->spelled, r->length);
    return LITRYN_OK;
}

/* A name or an expression is edited where the value it reads is; any other value is no length. */
static litryn_result edge_length(const litryn_authored_result *authored, litryn_authored_handle h)
{
    litryn_authored_node_info value;
    TRY(litryn_authored_result_node(authored, h, &value));
    return value.kind == LITRYN_AUTHORED_NUMBER_LITERAL ? LITRYN_OK
           : value.kind == LITRYN_AUTHORED_STRING_LITERAL ||
                   value.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL ||
                   value.kind == LITRYN_AUTHORED_SENTINEL_LITERAL ||
                   value.kind == LITRYN_AUTHORED_COLOR_LITERAL ||
                   value.kind == LITRYN_AUTHORED_SEQUENCE || value.kind == LITRYN_AUTHORED_RECORD
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : LITRYN_ERROR_RELATIONSHIP;
}

/* The edge in the record `edges` the call writes: its part written, added or taken away; or, where
 * that leaves the four sides alike, their one length in place of the record. */
static litryn_result edge_in_record(const edge_reading *r, const litryn_option_written *edges,
                                    const char *name, litryn_vector *held,
                                    litryn_option_change *out)
{
    litryn_vector parts = {0};
    litryn_result status = litryn_vector_init(
        &parts, held->allocator, sizeof(litryn_option_written), _Alignof(litryn_option_written));
    status = status == LITRYN_OK
                 ? litryn_options_read(r->source, r->id, r->authored, edges->value_node, &parts)
                 : status;
    const litryn_option_written *const read = parts.data;
    const litryn_option_written *part = NULL;
    unsigned named = 1u << r->side; /* The edges the record then names. */
    bool alike = r->spelled != NULL;
    bool same = false;
    for (size_t i = 0; status == LITRYN_OK && i < parts.length; ++i)
    {
        const unsigned side = litryn_publishing_edge_named(read[i].name);
        named |= side < LITRYN_PUBLISHING_EDGE_COUNT ? 1u << side : 0u;
        part = side == r->side ? &read[i] : part;
        if (side != r->side && alike)
        {
            status = edge_same(r, read[i].value, held, &alike);
        }
    }
    const bool mixed = (named & 0x30u) != 0 && (named & 0xau) != 0; /* Both ways to name a side. */
    const bool four = named == 0xfu || named == 0x35u;
    if (status == LITRYN_OK && (mixed || (!r->spelled && !part)))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT; /* No side of this record, or not written here. */
    }
    status = status == LITRYN_OK && part ? edge_length(r->authored, part->value_node) : status;
    status = status == LITRYN_OK && part ? edge_same(r, part->value, held, &same) : status;
    if (status == LITRYN_OK && !same)
    {
        bool noted = false;
        held->length = 0;
        status = litryn_vector_reserve(held, edges->value.length);
        status = status == LITRYN_OK
                     ? litryn_source_copy(r->source, r->revision, edges->value.start,
                                          edges->value.length, held->data)
                     : status;
        noted = status == LITRYN_OK && code_comment(held->data, edges->value.length);
        *out = (litryn_option_change){
            .name = name,
            .part = alike && four && !noted ? NULL : litryn_publishing_edge_name(r->side),
            .spelling = r->spelled,
            .length = r->length};
    }
    litryn_vector_destroy(&parts);
    return status;
}

/* The edge where the call writes one length, `edges`: the record of the four sides, the others that
 * length as written, into `held`. */
static litryn_result edge_of_length(const edge_reading *r, const litryn_option_written *edges,
                                    const char *name, bool compact, litryn_vector *held,
                                    litryn_option_change *out)
{
    static const unsigned char sides[2][4] = {{0, 1, 2, 3}, {0, 2, 4, 5}};
    const litryn_authored_origin all = edges->value;
    litryn_vector written = {0};
    bool same = false;
    TRY(edge_length(r->authored, edges->value_node));
    TRY(edge_same(r, all, held, &same));
    if (same)
    {
        return LITRYN_OK;
    }
    litryn_result status = litryn_vector_init(&written, held->allocator, 1, 1);
    status = status == LITRYN_OK ? litryn_vector_reserve(&written, all.length) : status;
    status = status == LITRYN_OK
                 ? litryn_source_copy(r->source, r->revision, all.start, all.length, written.data)
                 : status;
    held->length = 0;
    for (size_t k = 0; status == LITRYN_OK && k < 4; ++k)
    {
        const unsigned side = sides[r->side > 3][k];
        const bool own = side == r->side;
        if (own && !r->spelled)
        {
            continue;
        }
        const char *const before = held->length ? litryn_form_comma(compact) : "(";
        status = put(held, before, strlen(before));
        status =
            status == LITRYN_OK
                ? put_binding(held, litryn_publishing_edge_name(side), litryn_form_colon(compact),
                              own ? r->spelled : written.data, own ? r->length : all.length)
                : status;
    }
    status = status == LITRYN_OK ? put(held, ")", 1) : status;
    litryn_vector_destroy(&written);
    if (status == LITRYN_OK)
    {
        *out = (litryn_option_change){.name = name, .spelling = held->data, .length = held->length};
    }
    return status;
}

litryn_result litryn_options_edge_side(const litryn_source *source, litryn_source_id id,
                                       litryn_u64 revision, const litryn_authored_result *authored,
                                       litryn_authored_handle call, const char *name, unsigned side,
                                       const unsigned char *spelled, size_t length, bool compact,
                                       litryn_vector *record, litryn_option_change *out)
{
    if (!source || !authored || !name || side >= LITRYN_PUBLISHING_EDGE_COUNT || !record ||
        record->element_size != 1 || !out || !spelled != !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_option_change){0};
    record->length = 0;
    const edge_reading reading = {source, id, revision, authored, side, spelled, length};
    litryn_vector options = {0};
    litryn_result r = litryn_vector_init(&options, record->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    r = r == LITRYN_OK ? litryn_options_read(source, id, authored, call, &options) : r;
    const litryn_option_written *own = options.data;
    const litryn_option_written *edges = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < options.length; ++i)
    {
        edges = !strcmp(own[i].name, name) ? &own[i] : edges;
    }
    litryn_authored_node_info value = {0};
    r = r == LITRYN_OK && edges ? litryn_authored_result_node(authored, edges->value_node, &value)
                                : r;
    if (r == LITRYN_OK && !edges)
    {
        r = spelled ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT; /* Not written here. */
        *out = (litryn_option_change){.name = name,
                                      .part = litryn_publishing_edge_name(side),
                                      .spelling = spelled,
                                      .length = length};
    }
    else if (r == LITRYN_OK)
    {
        r = value.kind == LITRYN_AUTHORED_RECORD
                ? edge_in_record(&reading, edges, name, record, out)
                : edge_of_length(&reading, edges, name, compact, record, out);
    }
    litryn_vector_destroy(&options);
    return r;
}

/* The options a list is left with: how many, whether a comment stands among them, and the value of
 * an `align`, in the bytes written. */
typedef struct options_left
{
    size_t count;
    bool comment;
    size_t align, align_length;
} options_left;

typedef struct options_writer
{
    const litryn_source *source;
    litryn_source_id id;
    litryn_u64 revision;
    const litryn_authored_result *authored;
    litryn_allocator allocator;
    bool compact; /* How a list that has no spacing of its own yet spaces its options. */
    bool block;   /* The call is a \\block or an \\align: each option is written with its name, and
                   * `left` tells what stays. */
    options_left left;
    litryn_flow_budget budget;
} options_writer;

/* What becomes of one entry of a list; its new bytes (a value, a record or a subject) are
 * `length` bytes at `start` of the level's pieces. */
typedef enum entry_fate
{
    ENTRY_KEEP,
    ENTRY_VALUE, /* Its value replaced: a spelling, or its record rewritten. */
    ENTRY_REMOVE,
    ENTRY_OTHER,  /* Another option written in its place. */
    ENTRY_SUBJECT /* A subject written without its name, replaced by the new one. */
} entry_fate;

typedef struct entry_plan
{
    entry_fate fate;
    bool exact; /* Its value rewritten from its own bytes: a comment is kept or has been refused. */
    size_t start, length;
} entry_plan;

/* A change's key at a level: its option at the call's, its part in a record's. */
static const char *change_key(const litryn_option_change *c, const char *record)
{
    return record ? (c->name && !strcmp(c->name, record) ? c->part : NULL)
                  : (c->part ? NULL : c->name);
}

static litryn_result list_write(options_writer *w, litryn_authored_handle owner,
                                litryn_authored_origin list, const char *record,
                                const char *subject, const litryn_option_change *changes,
                                size_t count, litryn_vector *out, bool *empty);

static bool writes(const list_entry *items, size_t n, const char *name)
{
    size_t i = 0;
    while (i < n && (items[i].positional || strcmp(items[i].name, name) != 0))
    {
        ++i;
    }
    return i < n;
}

/* Whether a change is written at this level in place of option `name`: an option of its own that is
 * not written yet. */
static bool stands_in(const litryn_option_change *c, const char *record, const char *name,
                      const list_entry *items, size_t n)
{
    const char *key = change_key(c, record);
    return key && c->instead && c->spelling && !strcmp(c->instead, name) && !writes(items, n, key);
}

/* Each entry's fate under this level's changes, its new bytes appended to *pieces. */
static litryn_result entry_plans(options_writer *w, const list_entry *items, size_t n,
                                 const char *record, const char *subject,
                                 const litryn_option_change *changes, size_t count,
                                 litryn_vector *pieces, litryn_vector *plans)
{
    for (size_t i = 0; i < n; ++i)
    {
        entry_plan plan = {.fate = ENTRY_KEEP, .start = pieces->length};
        const litryn_option_change *whole = NULL;
        bool other = false; /* Another option is written in its place, or it goes for one. */
        bool taken = false;
        bool parts = false;
        for (size_t c = 0; !items[i].positional && items[i].name[0] && c < count; ++c)
        {
            const char *key = change_key(&changes[c], record);
            other =
                other || (key && changes[c].instead && !strcmp(changes[c].instead, items[i].name));
            taken = taken || stands_in(&changes[c], record, items[i].name, items, n);
            if (key && !strcmp(key, items[i].name))
            {
                if (whole)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT; /* Two changes of one option. */
                }
                whole = &changes[c];
            }
            parts =
                parts || (!record && changes[c].part && !strcmp(changes[c].name, items[i].name));
        }
        if ((whole && parts) || (other && (whole || parts)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; (whole || parts || other) && j < n; ++j)
        {
            if (j != i && !items[j].positional && !strcmp(items[j].name, items[i].name))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Written twice: which one is unknown. */
            }
        }
        if (entry_subject(items, i) && subject && !record)
        {
            /* An empty subject removes it; one written by name keeps the name. */
            plan.fate = !*subject               ? ENTRY_REMOVE
                        : items[i].value.length ? ENTRY_VALUE
                                                : ENTRY_SUBJECT;
            TRY(put(pieces, subject, strlen(subject)));
        }
        else if (whole)
        {
            plan.fate = whole->spelling ? ENTRY_VALUE : ENTRY_REMOVE;
            plan.exact = whole->exact;
            TRY(put(pieces, whole->spelling, whole->spelling ? whole->length : 0));
        }
        else if (other)
        {
            plan.fate = taken ? ENTRY_OTHER : ENTRY_REMOVE;
        }
        else if (parts)
        {
            litryn_authored_node_info value;
            TRY(litryn_authored_result_node(w->authored, items[i].value_node, &value));
            if (value.kind != LITRYN_AUTHORED_RECORD)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A part of a value that is no record. */
            }
            bool gone = false;
            TRY(put(pieces, "(", 1));
            TRY(list_write(w, items[i].value_node, items[i].value, items[i].name, NULL, changes,
                           count, pieces, &gone));
            TRY(put(pieces, ")", 1));
            plan.fate = gone ? ENTRY_REMOVE : ENTRY_VALUE;
            plan.exact = true;
        }
        plan.length = pieces->length - plan.start;
        TRY(litryn_vector_append(plans, &plan, 1));
    }
    return LITRYN_OK;
}

/* How a list parts its options: a comma, or a comma and the bytes that start a line where its last
 * option starts one; and what follows a name. */
typedef struct list_spacing
{
    const char *comma, *colon;
    const unsigned char *line;
    size_t line_length;
} list_spacing;

/* The length of the line ending and indentation before the option at `at` of a list's bytes, 0 when
 * it does not start its line. */
static size_t own_line(const unsigned char *bytes, size_t at)
{
    size_t start = at;
    while (start && (bytes[start - 1] == ' ' || bytes[start - 1] == '\t'))
    {
        --start;
    }
    if (!start || (bytes[start - 1] != '\n' && bytes[start - 1] != '\r'))
    {
        return 0;
    }
    --start;
    start -= start && bytes[start] == '\n' && bytes[start - 1] == '\r' ? 1 : 0;
    return at - start;
}

/* The value of the option `name`, just written at the end of `out`, kept where that is `align`. */
static void note_align(options_left *left, const char *name, const litryn_vector *out,
                       size_t length)
{
    if (litryn_form_aligns(name, strlen(name)))
    {
        left->align = out->length - length;
        left->align_length = length;
    }
}

/* Where a box's option stands in front of the others, from 1, and BOX_ORDER for any other. */
enum
{
    BOX_ORDER = 5
};

static unsigned box_order(const char *name)
{
    static const char *const order[BOX_ORDER - 1] = {"x", "y", "width", "height"};
    unsigned k = 0;
    while (k < BOX_ORDER - 1 && strcmp(name, order[k]))
    {
        ++k;
    }
    return k + 1;
}

/* Options and parts not written yet, in the order the changes give them, the parts of one new
 * record together: those that stand `first` and come from `from` to before `to` in a box's order,
 * or with `to` 0 the ones after the last entry. */
static litryn_result additions(const list_entry *items, size_t n, const char *record, unsigned from,
                               unsigned to, const litryn_option_change *changes, size_t count,
                               const list_spacing *spacing, litryn_vector *out, options_left *left)
{
    const char *const sep = spacing->comma;
    const char *const colon = spacing->colon;
    for (size_t c = 0; c < count; ++c)
    {
        const char *key = change_key(&changes[c], record);
        const char *grouped = !record && changes[c].part ? changes[c].name : NULL;
        const char *named = key ? key : grouped;
        const unsigned order = named && changes[c].first ? box_order(named) : 0;
        bool present = !named || (to ? order < from || order >= to : order) ||
                       writes(items, n, named) ||
                       (changes[c].instead && writes(items, n, changes[c].instead));
        for (size_t d = 0; !present && grouped && d < c; ++d)
        {
            present = changes[d].part && !strcmp(changes[d].name, grouped) && changes[d].spelling;
        }
        if (present || (key && !changes[c].spelling) || (grouped && !changes[c].spelling))
        {
            continue;
        }
        if (left->count++)
        {
            TRY(put(out, sep, spacing->line_length ? 1 : strlen(sep)));
            TRY(put(out, spacing->line, spacing->line_length));
        }
        if (key)
        {
            TRY(put_binding(out, key, colon, changes[c].spelling, changes[c].length));
            note_align(left, key, out, changes[c].length);
            continue;
        }
        TRY(put_binding(out, grouped, colon, "(", 1));
        for (size_t d = c, parts = 0; d < count; ++d)
        {
            if (changes[d].part && !strcmp(changes[d].name, grouped) && changes[d].spelling)
            {
                TRY(parts++ ? put(out, sep, strlen(sep)) : LITRYN_OK);
                TRY(put_binding(out, changes[d].part, colon, changes[d].spelling,
                                changes[d].length));
            }
        }
        TRY(put(out, ")", 1));
    }
    return LITRYN_OK;
}

/* The interior of `list` (its bytes between the parentheses) with this level's changes,
 * appended to *out: a kept entry and the separator before it exact, a separator before a kept
 * entry only when one is written before it. *empty when no entry is left and the list holds no
 * comment that would go with it. */
static litryn_result list_body(const unsigned char *bytes, litryn_authored_origin list,
                               const list_entry *items, size_t n, const entry_plan *plans,
                               const unsigned char *pieces, const char *record, const char *subject,
                               const litryn_option_change *changes, size_t count, options_writer *w,
                               litryn_vector *out, bool *empty)
{
    const size_t lo = list.start + 1;
    const size_t hi = list.start + list.length - 1;
    /* The list's own spacing: `, ` after a comma, `: ` after a name, each as the other is where
     * only that is written, and as `compact` asks where neither is. */
    const char *sep = NULL;
    const char *colon = NULL;
    for (size_t i = 0; i < n; ++i)
    {
        const size_t end = i ? items[i - 1].whole.start + items[i - 1].whole.length : lo;
        if (i && !(sep && sep[1]))
        {
            sep = litryn_form_comma(items[i].whole.start < end + 2 ||
                                    bytes[end - list.start] != ',' ||
                                    bytes[end + 1 - list.start] != ' ');
        }
        if (items[i].value.length && items[i].value.start != items[i].whole.start &&
            !(colon && colon[1]))
        {
            bool spaced = false;
            for (size_t k = items[i].whole.start; k < items[i].value.start; ++k)
            {
                spaced = spaced || bytes[k - list.start] == ' ';
            }
            colon = litryn_form_colon(!spaced);
        }
    }
    const char *const written_sep = sep;
    sep = sep ? sep : litryn_form_comma(colon ? !colon[1] : w->compact);
    colon = colon ? colon : litryn_form_colon(written_sep ? !written_sep[1] : w->compact);
    options_left left = {0}; /* The entries and the subject written so far. */
    bool written = false;
    for (size_t i = 0; i < n; ++i)
    {
        written = written || entry_subject(items, i);
    }
    /* One added stands on a line of its own where each option of the list does, else on the line of
     * the one before it, as in a list wrapped by hand. */
    const size_t last = n ? items[n - 1].whole.start - list.start : 0;
    size_t alone = own_line(bytes, last);
    for (size_t i = 1; alone && i + 1 < n; ++i)
    {
        alone = own_line(bytes, items[i].whole.start - list.start) ? alone : 0;
    }
    const list_spacing spacing = {
        .comma = sep, .colon = colon, .line = bytes + last - alone, .line_length = alone};
    unsigned begun = 1; /* What stands first is written up to here in a box's order. */
    TRY(put(out, bytes + 1, (n ? items[0].whole.start : hi) - lo));
    if (subject && *subject && !record && !written)
    {
        TRY(put(out, subject, strlen(subject)));
        left.count = 1;
    }
    for (size_t i = 0; i < n; ++i)
    {
        const list_entry *e = &items[i];
        const unsigned char *at = bytes + (e->whole.start - list.start);
        const size_t gap_start = i ? items[i - 1].whole.start + items[i - 1].whole.length : lo;
        const unsigned char *gap = bytes + (gap_start - list.start);
        const size_t gap_length = e->whole.start - gap_start;
        const entry_plan *plan = &plans[i];
        const bool kept = plan->fate != ENTRY_REMOVE;
        /* A replaced or removed value, a removed entry and a dropped separator lose their
         * bytes: none may hold a comment. */
        if ((i && !(kept && left.count) && code_comment(gap, gap_length)) ||
            (!kept && code_comment(at, e->whole.length)) ||
            ((plan->fate == ENTRY_SUBJECT || plan->fate == ENTRY_OTHER) &&
             code_comment(at, e->whole.length)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (begun <= BOX_ORDER && !record && !entry_subject(items, i))
        {
            const unsigned order = e->positional ? BOX_ORDER : box_order(e->name);
            const unsigned to = order < BOX_ORDER ? order : BOX_ORDER + 1;
            if (to > begun)
            {
                TRY(additions(items, n, record, begun, to, changes, count, &spacing, out, &left));
                begun = to;
            }
        }
        if (!kept)
        {
            continue;
        }
        if (left.count && !i)
        {
            /* Behind a new subject: on a line of its own where it was on one. */
            const size_t line = own_line(bytes, e->whole.start - list.start);
            TRY(put(out, sep, line ? 1 : strlen(sep)));
            TRY(put(out, at - line, line));
        }
        else if (left.count)
        {
            TRY(put(out, gap, gap_length));
        }
        ++left.count;
        if (w->block && !e->positional && e->value.start == e->whole.start &&
            plan->fate != ENTRY_OTHER)
        {
            TRY(put_binding(out, e->name, colon, NULL, 0));
        }
        if (plan->fate == ENTRY_KEEP)
        {
            TRY(put(out, at, e->whole.length));
            note_align(&left, e->positional ? "" : e->name, out,
                       e->whole.start + e->whole.length - e->value.start);
            continue;
        }
        if (plan->fate == ENTRY_SUBJECT)
        {
            TRY(put(out, pieces + plan->start, plan->length));
            continue;
        }
        if (plan->fate == ENTRY_OTHER)
        {
            size_t standing = 0;
            for (size_t c = 0; c < count; ++c)
            {
                if (stands_in(&changes[c], record, e->name, items, n))
                {
                    const char *key = change_key(&changes[c], record);
                    TRY(standing++ ? put(out, sep, strlen(sep)) : LITRYN_OK);
                    TRY(put_binding(out, key, colon, changes[c].spelling, changes[c].length));
                    note_align(&left, key, out, changes[c].length);
                }
            }
            left.count += standing - 1;
            continue;
        }
        /* The binding's name and separator, its new value, then what follows the value. */
        const size_t value_at = e->value.start - e->whole.start;
        const size_t after = value_at + e->value.length;
        if (!plan->exact && code_comment(at + value_at, e->value.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(put(out, at, value_at));
        TRY(put_value(out, pieces + plan->start, plan->length, !plan->exact && !colon[1]));
        note_align(&left, e->positional ? "" : e->name, out, plan->length);
        TRY(put(out, at + after, e->whole.length - after));
    }
    if (begun <= BOX_ORDER)
    {
        TRY(additions(items, n, record, begun, BOX_ORDER + 1, changes, count, &spacing, out,
                      &left));
    }
    TRY(additions(items, n, record, 0, 0, changes, count, &spacing, out, &left));
    const size_t tail = n ? items[n - 1].whole.start + items[n - 1].whole.length : hi;
    TRY(put(out, bytes + (tail - list.start), hi - tail));
    left.comment = code_comment(bytes + 1, list.length - 2);
    *empty = !left.count && !left.comment;
    w->left = record ? w->left : left;
    return LITRYN_OK;
}

static litryn_result list_write(options_writer *w, litryn_authored_handle owner,
                                litryn_authored_origin list, const char *record,
                                const char *subject, const litryn_option_change *changes,
                                size_t count, litryn_vector *out, bool *empty)
{
    if (list.length < 2 || list.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector old = {0};
    litryn_vector entries = {0};
    litryn_vector plans = {0};
    litryn_vector pieces = {0};
    litryn_result r = litryn_vector_init(&old, w->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&entries, w->allocator, sizeof(list_entry), _Alignof(list_entry));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&plans, w->allocator, sizeof(entry_plan), _Alignof(entry_plan));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&pieces, w->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&old, list.length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_flow_charge(&w->budget, LITRYN_FLOW_LIMIT_BYTES, list.length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(w->source, w->revision, list.start, list.length, old.data);
    }
    const unsigned char *bytes = old.data;
    if (r == LITRYN_OK && (bytes[0] != '(' || bytes[list.length - 1] != ')'))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = list_read(w->source, w->id, w->authored, owner, !record, &w->budget, &entries);
    }
    const list_entry *items = entries.data;
    for (size_t i = 0; r == LITRYN_OK && i < entries.length; ++i)
    {
        const size_t end = items[i].whole.start + items[i].whole.length;
        if (items[i].whole.start <= list.start || end >= list.start + list.length ||
            (i && items[i].whole.start < items[i - 1].whole.start + items[i - 1].whole.length) ||
            (items[i].value.length && (items[i].value.start < items[i].whole.start ||
                                       items[i].value.start + items[i].value.length > end)))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK)
    {
        r = entry_plans(w, items, entries.length, record, subject, changes, count, &pieces, &plans);
    }
    if (r == LITRYN_OK)
    {
        r = list_body(bytes, list, items, entries.length, plans.data, pieces.data, record, subject,
                      changes, count, w, out, empty);
    }
    litryn_vector_destroy(&pieces);
    litryn_vector_destroy(&plans);
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&old);
    return r;
}

/* Whether a byte stands inside a word of an option list: a name, a number with its unit. */
static bool word_byte(unsigned char b)
{
    return b >= 0x80 || (b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') ||
           (b >= 'A' && b <= 'Z') || b == '.' || b == '-' || b == '_' || b == '%';
}

/* The `length` bytes at `at` of `text` made the list of a call written anew from its name `word`,
 * five letters; no list where they are none. */
static litryn_result call_named(litryn_vector *text, const char *word, size_t at, size_t length)
{
    TRY(litryn_vector_reserve(text, length + 7));
    unsigned char *const bytes = text->data;
    memmove(bytes + 6, bytes + at, length);
    memcpy(bytes, word, 5);
    bytes[5] = '(';
    bytes[6 + length] = ')';
    text->length = length ? length + 7 : 5;
    return LITRYN_OK;
}

litryn_result litryn_options_plan(litryn_allocator allocator, const litryn_source *source,
                                  litryn_source_id id, litryn_u64 revision,
                                  const litryn_authored_result *authored,
                                  litryn_authored_handle call, const char *subject,
                                  const litryn_option_change *changes, size_t count,
                                  litryn_vector *bytes, litryn_source_edit *out, bool compact)
{
    if (!litryn_allocator_is_valid(allocator) || !source || !authored || !bytes || !out ||
        (count && !changes) || bytes->element_size != 1 ||
        revision != litryn_source_revision(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t c = 0; c < count; ++c)
    {
        if (!changes[c].name || !*changes[c].name || (changes[c].part && !*changes[c].part) ||
            (changes[c].length && !changes[c].spelling) ||
            (changes[c].spelling && !changes[c].length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    options_writer w = {
        .source = source,
        .id = id,
        .revision = revision,
        .authored = authored,
        .allocator = allocator,
        .compact = compact,
        .budget = {
            .max_visits = 65536, .max_bytes = 1048576, .max_depth = 16, .max_records = 65536}};
    litryn_authored_node_info node;
    TRY(litryn_authored_result_node(authored, call, &node));
    if (node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !call_clean(node))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_origin list = {0};
    litryn_authored_origin name = {0};
    for (size_t i = 0; i < node.origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(authored, call, i, &at));
        list = at.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? at : list;
        name = at.role == LITRYN_AUTHORED_ORIGIN_NAME ? at : name;
    }
    char word[LITRYN_COMMAND_NAME_BYTES] = {0};
    if (name.length < sizeof(word) && !name.source_entry)
    {
        TRY(litryn_source_copy(source, revision, name.start, name.length, word));
    }
    w.block = litryn_command_is_block(word, strlen(word));
    const bool align = w.block && litryn_form_aligns(word, strlen(word));
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, allocator, 1, 1);
    litryn_source_edit edit = {0};
    bool empty = false;
    if (r == LITRYN_OK && !list.length)
    {
        /* No list: one written after the name holds the subject and the options set. */
        w.left.count = subject && *subject;
        r = !name.length || name.source_entry ? LITRYN_ERROR_INVALID_ARGUMENT : put(&text, "(", 1);
        if (r == LITRYN_OK && subject)
        {
            r = put(&text, subject, strlen(subject));
        }
        const list_spacing spacing = {.comma = litryn_form_comma(compact),
                                      .colon = litryn_form_colon(compact)};
        for (int rest = 0; r == LITRYN_OK && rest < 2; ++rest)
        {
            r = additions(NULL, 0, NULL, 1, rest ? 0 : BOX_ORDER + 1, changes, count, &spacing,
                          &text, &w.left);
        }
        if (r == LITRYN_OK && w.left.count)
        {
            r = put(&text, ")", 1);
            edit = (litryn_source_edit){.start = name.start + name.length,
                                        .insert_length = text.length};
        }
    }
    else if (r == LITRYN_OK)
    {
        r = list_write(&w, call, list, NULL, subject, changes, count, &text, &empty);
    }
    /* A paragraph's alignment alone is written `\\align(center)`, anything else `\\block(…)`. */
    const bool alone = w.block && w.left.count == 1 && w.left.align_length != 0 && !w.left.comment;
    const size_t end = list.length ? list.start + list.length : name.start + name.length;
    if (r == LITRYN_OK && align && !alone)
    {
        const size_t from = list.length ? 0 : 1; /* Past a new list's own parenthesis. */
        const size_t held = empty || !w.left.count ? 0 : text.length - 2 * from;
        r = call_named(&text, "block", from, held);
        edit = (litryn_source_edit){
            .start = name.start, .delete_length = end - name.start, .insert_length = text.length};
    }
    else if (r == LITRYN_OK && list.length && empty)
    {
        /* A list left empty goes whole: the declaration's line end ends its name. */
        edit = (litryn_source_edit){.start = list.start, .delete_length = list.length};
        text.length = 0;
    }
    else if (r == LITRYN_OK && list.length)
    {
        /* One edit, from the first word that changes to the last: its Undo selects what an author
         * would, a whole value and not the digits that differ. */
        const size_t length = list.length - 2;
        unsigned char *old = NULL;
        r = litryn_allocate(allocator, length ? length : 1, 1, (void **)&old);
        if (r == LITRYN_OK)
        {
            r = litryn_source_copy(source, revision, list.start + 1, length, old);
        }
        const unsigned char *now = text.data;
        size_t now_length = text.length;
        if (align)
        {
            now += w.left.align;
            now_length = w.left.align_length;
        }
        size_t prefix = 0;
        size_t suffix = 0;
        while (r == LITRYN_OK && prefix < length && prefix < now_length &&
               old[prefix] == now[prefix])
        {
            ++prefix;
        }
        while (r == LITRYN_OK && suffix < length - prefix && suffix < now_length - prefix &&
               old[length - 1 - suffix] == now[now_length - 1 - suffix])
        {
            ++suffix;
        }
        while (prefix && word_byte(now[prefix - 1]) &&
               ((prefix < length && word_byte(old[prefix])) ||
                (prefix < now_length && word_byte(now[prefix]))))
        {
            --prefix;
        }
        while (suffix && word_byte(now[now_length - suffix]) &&
               ((suffix < length && word_byte(old[length - 1 - suffix])) ||
                (suffix < now_length && word_byte(now[now_length - 1 - suffix]))))
        {
            --suffix;
        }
        if (r == LITRYN_OK)
        {
            const size_t changed = now_length - prefix - suffix;
            edit = (litryn_source_edit){.start = list.start + 1 + prefix,
                                        .delete_length = length - prefix - suffix,
                                        .insert_length = changed};
            if (!alone || align)
            {
                memmove(text.data, now + prefix, changed);
                text.length = changed;
            }
        }
        if (old)
        {
            litryn_deallocate(allocator, old, length ? length : 1, 1);
        }
    }
    if (r == LITRYN_OK && alone && !align && (edit.delete_length || edit.insert_length))
    {
        r = call_named(&text, "align", w.left.align, w.left.align_length);
        edit = (litryn_source_edit){
            .start = name.start, .delete_length = end - name.start, .insert_length = text.length};
    }
    if (r == LITRYN_OK)
    {
        bytes->length = 0;
        r = put(bytes, text.data, text.length);
    }
    if (r == LITRYN_OK)
    {
        edit.insert = edit.insert_length ? bytes->data : NULL;
        *out = edit;
    }
    litryn_vector_destroy(&text);
    return r;
}

litryn_result litryn_options_opening(litryn_vector *bytes, bool cell, const char *style,
                                     const litryn_option_change *changes, size_t count,
                                     bool compact)
{
    const char *const colon = litryn_form_colon(compact);
    const bool align =
        !cell && !style && count == 1 && litryn_form_aligns(changes->name, strlen(changes->name));
    const char *const prefix = cell ? "\\cell(" : align ? "\\align(" : "\\block(";
    TRY(litryn_form_put(bytes, prefix, strlen(prefix)));
    TRY(style ? litryn_form_put(bytes, style, strlen(style)) : LITRYN_OK);
    for (size_t i = 0; !style && i < count; ++i)
    {
        const litryn_option_change *const c = &changes[i];
        const char *const pieces[] = {i ? litryn_form_comma(compact) : "",
                                      align ? "" : c->name,
                                      align ? "" : colon,
                                      c->part ? "(" : "",
                                      c->part ? c->part : "",
                                      c->part ? colon : ""};
        for (size_t p = 0; p < sizeof(pieces) / sizeof(*pieces); ++p)
        {
            TRY(litryn_form_put(bytes, pieces[p], strlen(pieces[p])));
        }
        TRY(litryn_form_put(bytes, (const char *)c->spelling, c->length));
        TRY(litryn_form_put(bytes, ")", c->part != NULL));
    }
    return litryn_form_put(bytes, "){", 2);
}

litryn_result litryn_options_emptied(const litryn_authored_result *authored,
                                     litryn_authored_handle call, const litryn_source_edit *edit,
                                     bool *out)
{
    litryn_authored_origin list;
    TRY(litryn_form_list(authored, call, &list));
    /* What the edit writes to the list's end closes none. */
    const unsigned char *const bytes = edit->insert;
    *out = list.length && edit->start <= list.start &&
           edit->start + edit->delete_length == list.start + list.length &&
           (!edit->insert_length || bytes[edit->insert_length - 1] != ')');
    return LITRYN_OK;
}

/* Whether `b` separates words as Properties takes them: a comma or a space. */
static bool word_gap(char b)
{
    return b == ',' || b == ' ' || b == '\t' || b == '\r' || b == '\n';
}

/* The words as a list of strings, `["a", "b"]`, each with `"` and `\` escaped; none is no
 * spelling. A control character refuses. */
static litryn_result word_list(const char *words, size_t length, litryn_vector *out)
{
    size_t count = 0;
    for (size_t at = 0; at < length;)
    {
        if (word_gap(words[at]))
        {
            ++at;
            continue;
        }
        TRY(count ? litryn_vector_append(out, ", \"", 3) : litryn_vector_append(out, "[\"", 2));
        ++count;
        for (; at < length && !word_gap(words[at]); ++at)
        {
            const unsigned char b = (unsigned char)words[at];
            if (b < 0x20 || b == 0x7f)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (b == '"' || b == '\\')
            {
                TRY(litryn_vector_append(out, "\\", 1));
            }
            TRY(litryn_vector_append(out, &b, 1));
        }
        TRY(litryn_vector_append(out, "\"", 1));
    }
    return count ? litryn_vector_append(out, "]", 1) : LITRYN_OK;
}

/* `t` thousandths as a percentage, `50%` or `50.5%`. */
static litryn_result percent(litryn_vector *out, unsigned t)
{
    char text[16];
    const int n = t % 10 ? snprintf(text, sizeof(text), "%u.%u%%", t / 10, t % 10)
                         : snprintf(text, sizeof(text), "%u%%", t / 10);
    return n > 0 ? litryn_vector_append(out, text, (size_t)n) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_protrusion_amounts_spell(const unsigned char *entries, size_t length,
                                              litryn_vector *out)
{
    if ((length && !entries) || !out || out->element_size != 1 || length % 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t mark = out->length;
    litryn_result r = length ? litryn_vector_append(out, "[", 1) : LITRYN_OK;
    size_t written = 0;
    for (size_t at = 0; r == LITRYN_OK && at < length; ++written)
    {
        litryn_u64 words[3] = {0};
        for (size_t w = 0; w < 3 && at + 24 <= length; ++w)
        {
            for (size_t i = 0; i < 8; ++i)
            {
                words[w] = words[w] << 8 | entries[at + w * 8 + i];
            }
        }
        const litryn_u64 room = at + 24 <= length ? length - at - 24 : 0;
        const bool sided[2] = {words[0] <= 1000, words[1] <= 1000};
        if (at + 24 > length || words[2] == 0 || words[2] > room ||
            room - words[2] < (8 - words[2] % 8) % 8 ||
            (!sided[0] && words[0] != LITRYN_PROTRUSION_UNSET) ||
            (!sided[1] && words[1] != LITRYN_PROTRUSION_UNSET) || (!sided[0] && !sided[1]))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const unsigned char *bytes = entries + at + 24;
        const size_t count = (size_t)words[2];
        at += 24 + count + (8 - count % 8) % 8;
        r = litryn_vector_append(out,
                                 mark + 1 == out->length ? "(characters: \"" : ", (characters: \"",
                                 mark + 1 == out->length ? 14 : 16);
        /* Strict UTF-8, no control character; `"` and `\\` escaped. */
        litryn_utf8_decoder decoder = {.valid = true};
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            const unsigned char b = bytes[i];
            litryn_utf8_decode_byte(&decoder, b);
            if (!decoder.valid || b < 0x20 || b == 0x7f)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else if (b == '"' || b == '\\')
            {
                r = litryn_vector_append(out, "\\", 1);
            }
            r = r == LITRYN_OK ? litryn_vector_append(out, &b, 1) : r;
        }
        r = r == LITRYN_OK && decoder.have ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        r = r == LITRYN_OK ? litryn_vector_append(out, "\"", 1) : r;
        for (size_t side = 0; r == LITRYN_OK && side < 2; ++side)
        {
            if (sided[side])
            {
                r = litryn_vector_append(out, side ? ", right: " : ", left: ", side ? 9 : 8);
                r = r == LITRYN_OK ? percent(out, (unsigned)words[side]) : r;
            }
        }
        r = r == LITRYN_OK ? litryn_vector_append(out, ")", 1) : r;
    }
    r = r == LITRYN_OK && length ? litryn_vector_append(out, "]", 1) : r;
    if (r == LITRYN_OK && written == 1)
    {
        /* One entry stands alone, as the editor writes every one-item list (LANGUAGE "Values"). */
        unsigned char *bytes = out->data;
        memmove(bytes + mark, bytes + mark + 1, out->length - mark - 2);
        out->length -= 2;
    }
    if (r != LITRYN_OK)
    {
        out->length = mark;
    }
    return r;
}

litryn_result litryn_exceptions_plan(litryn_allocator allocator, const litryn_source *source,
                                     litryn_source_id id, litryn_u64 revision,
                                     const litryn_authored_result *authored, const char *language,
                                     size_t language_length, const char *words, size_t length,
                                     litryn_vector *bytes, litryn_source_edit *out, bool *declare,
                                     bool compact)
{
    char tag[64];
    bool name = language && language_length && language_length < sizeof(tag) &&
                ((language[0] | 0x20) >= 'a' && (language[0] | 0x20) <= 'z');
    for (size_t i = 1; name && i < language_length; ++i)
    {
        const char b = language[i];
        name = ((b | 0x20) >= 'a' && (b | 0x20) <= 'z') || (b >= '0' && b <= '9') || b == '-';
    }
    if (!name || !authored || !bytes || !out || !declare || (length && !words) ||
        bytes->element_size != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(tag, language, language_length);
    tag[language_length] = 0;
    *out = (litryn_source_edit){0};
    *declare = false;
    litryn_vector list;
    TRY(litryn_vector_init(&list, allocator, 1, 1));
    litryn_result r = word_list(words, length, &list);
    /* The \document, when the source declares one. */
    const litryn_authored_handle root = litryn_authored_result_root(authored);
    litryn_authored_configuration_info summary = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_configuration(authored, root, &summary);
    }
    litryn_authored_reference document = {0};
    if (r == LITRYN_OK && summary.declaration_count)
    {
        r = summary.structurally_valid
                ? litryn_authored_result_reference(authored, root, 1, &document)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        r = r == LITRYN_OK && document.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
    }
    if (r == LITRYN_OK && summary.declaration_count)
    {
        const litryn_option_change change = {.name = "hyphenate-exceptions",
                                             .part = tag,
                                             .spelling = list.length ? list.data : NULL,
                                             .length = list.length};
        r = litryn_options_plan(allocator, source, id, revision, authored, document.target, NULL,
                                &change, 1, bytes, out, compact);
    }
    else if (r == LITRYN_OK && list.length)
    {
        /* None: a new \document, declared with the record. */
        const size_t mark = bytes->length;
        static const char head[] = "\\document(hyphenate-exceptions: (";
        r = litryn_vector_append(bytes, head, sizeof(head) - 1);
        r = r == LITRYN_OK ? litryn_vector_append(bytes, tag, language_length) : r;
        r = r == LITRYN_OK ? litryn_vector_append(bytes, ": ", 2) : r;
        r = r == LITRYN_OK ? litryn_vector_append(bytes, list.data, list.length) : r;
        r = r == LITRYN_OK ? litryn_vector_append(bytes, "))", 2) : r;
        *declare = r == LITRYN_OK;
        bytes->length = r == LITRYN_OK ? bytes->length : mark;
    }
    litryn_vector_destroy(&list);
    return r;
}
