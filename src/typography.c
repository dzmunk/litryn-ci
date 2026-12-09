#include "authored_value.h"
#include "document_config.h"
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "resource_digest.h"
#include "source_cursor.h"
#include "typography_build.h"
#include "utf8.h"

#include "space_kind.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef litryn_typography_builder builder;
typedef litryn_typography_shape shape;

/* Every semantic refusal stops the same operation-local build. No partial table
 * is exposed, and ordinary query/allocator errors keep their litryn_result. */
#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED) \
        { \
            return status_; \
        } \
    } while (0)

static const litryn_semantic_index *index_of(const builder *b)
{
    return b->request->semantics ? b->request->semantics
                                 : litryn_publishing_semantics(b->request->publishing);
}

/* An expression in Content or a style. The graph supplies shared values; none exists without it. */
static litryn_result evaluate_named(builder *b, litryn_authored_handle value,
                                    litryn_quantity_evaluation *out)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    return litryn_quantity_evaluate_named(b->result->allocator, b->request->source,
                                          b->request->source_id, b->request->authored, value, names,
                                          b->budget, out);
}

static litryn_result refuse(builder *b, litryn_typography_outcome outcome,
                            litryn_authored_handle node, litryn_typography_property property)
{
    b->resolution.outcome = outcome;
    b->resolution.subject = node;
    b->resolution.property = property;
    return LITRYN_OK;
}

static litryn_result structure_error(builder *b, litryn_authored_handle node)
{
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE, node,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static bool own_issue(litryn_authored_node_info info)
{
    const litryn_u32 inherited = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                                 ((info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0
                                      ? LITRYN_AUTHORED_NODE_INCOMPLETE
                                      : 0u);
    return info.issue_count != 0 || (info.flags & ~inherited) != 0;
}

static litryn_result whole(builder *b, litryn_authored_handle node, litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(b->request->authored, node, i, &origin));
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
            return LITRYN_OK;
        }
    }
    return structure_error(b, node);
}

static litryn_result copy_origin(builder *b, litryn_authored_origin origin, void *out)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    TRY(litryn_authored_result_copy_origin(b->request->authored, &origin, b->request->source_id,
                                           b->request->source, out));
    b->resolution.work.source_bytes += origin.length;
    return LITRYN_OK;
}

static litryn_result name(builder *b, litryn_authored_handle node, char *bytes, size_t capacity,
                          bool *fits)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.name_queries;
    litryn_authored_name value;
    size_t count;
    TRY(litryn_authored_result_name(b->request->authored, node, &value));
    TRY(litryn_authored_result_name_segment_count(b->request->authored, value, &count));
    *fits = false;
    if (count == 1)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_name_segment(b->request->authored, value, 0, &origin));
        if (origin.length < capacity)
        {
            TRY(copy_origin(b, origin, bytes));
            bytes[origin.length] = '\0';
            *fits = true;
        }
    }
    return LITRYN_OK;
}

/* A name that may be qualified by a \use: `id` or `house.id`, written with its dot. */
static litryn_result qualified_name(builder *b, litryn_authored_handle node, char *bytes,
                                    size_t capacity, bool *fits)
{
    litryn_authored_name value;
    size_t count;
    TRY(litryn_authored_result_name(b->request->authored, node, &value));
    TRY(litryn_authored_result_name_segment_count(b->request->authored, value, &count));
    if (count != 2)
    {
        return name(b, node, bytes, capacity, fits);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.name_queries;
    litryn_authored_origin first;
    litryn_authored_origin second;
    TRY(litryn_authored_result_name_segment(b->request->authored, value, 0, &first));
    TRY(litryn_authored_result_name_segment(b->request->authored, value, 1, &second));
    *fits = first.length + 1 + second.length < capacity;
    if (*fits)
    {
        TRY(copy_origin(b, first, bytes));
        bytes[first.length] = '.';
        TRY(copy_origin(b, second, bytes + first.length + 1));
        bytes[first.length + 1 + second.length] = '\0';
    }
    return LITRYN_OK;
}

static litryn_result append_candidate(builder *b, litryn_typography_property property,
                                      litryn_typography_contribution kind,
                                      litryn_authored_handle supplier, litryn_authored_handle value)
{
    const candidate item = {
        .property = property,
        .rank = kind == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION ? LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT
                : kind == LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION  ? LITRYN_TYPOGRAPHY_NAMED_STYLE
                                                                : LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE,
        .kind = kind,
        .supplier = supplier,
        .value = value};
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->candidates, &item, 1));
    ++b->resolution.work.candidates;
    return LITRYN_OK;
}

/* Both source containers supply the same finite property vocabulary. */
/* A text line property's decoration bit and its line. */
static litryn_u32 line_bit(litryn_typography_property property)
{
    return property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? LITRYN_TYPOGRAPHY_UNDERLINE
           : property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? LITRYN_TYPOGRAPHY_OVERLINE
                                                         : LITRYN_TYPOGRAPHY_STRIKE;
}

static litryn_typography_line *line_of(litryn_typography_values *values,
                                       litryn_typography_property property)
{
    return property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? &values->underline
           : property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? &values->overline
                                                         : &values->strike;
}

/* A property sets or clears its own line, and leaves the others as inherited; `true` is the
 * face's line in the text's colour. */
static void set_line(litryn_typography_context *context, litryn_typography_property property,
                     bool on)
{
    const litryn_u32 bit = line_bit(property);
    context->values.decoration =
        on ? context->values.decoration | bit : context->values.decoration & ~bit;
    *line_of(&context->values, property) = (litryn_typography_line){0};
}

static litryn_result merge_text_line(builder *b, const candidate *item,
                                     litryn_typography_context *context,
                                     const litryn_line_value *written);

/* `underline:`, `overline:` or `strike:` written as a line (LANGUAGE_12 §5, §6): a paint, a line's
 * name or a record of its paint, width, offset and dash, merging by part with the line it
 * overrides, or with the face's line in the text's colour where none is drawn. */
static litryn_result resolve_text_line(builder *b, const candidate *item,
                                       litryn_typography_context *context)
{
    enum
    {
        TEXT_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_OFFSET | LITRYN_LINE_DASH
    };

    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_value line;
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, item->value, TEXT_LINE,
                             names ? &scope.lines : NULL, names, b->budget, &line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at, item->property);
    }
    if (e.named && ((line.written & ~(unsigned)TEXT_LINE) ||
                    ((line.written & LITRYN_LINE_PAINT) && !line.painted)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    const litryn_authored_handle paint =
        e.outcome == LITRYN_LINE_NOT_LINE ? item->value : e.values[0];
    if (litryn_authored_handle_is_valid(paint))
    {
        litryn_color_evaluation col;
        TRY(litryn_color_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                  b->request->authored, paint, names ? &scope.colors : NULL, names,
                                  b->budget, &col));
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                          col.outcome == LITRYN_COLOR_INVALID ? col.at : paint, item->property);
        }
        line.written |= LITRYN_LINE_PAINT;
        line.rgb = col.rgb;
        line.ink = col.ink;
    }
    return merge_text_line(b, item, context, &line);
}

/* A text line's written parts over the line it overrides (resolve_text_line), its paint resolved:
 * `rgb` and `ink` where `written` holds its paint. */
static litryn_result merge_text_line(builder *b, const candidate *item,
                                     litryn_typography_context *context,
                                     const litryn_line_value *written)
{
    const litryn_line_value line = *written;
    const litryn_u32 bit = line_bit(item->property);
    litryn_typography_line next = (context->values.decoration & bit)
                                      ? *line_of(&context->values, item->property)
                                      : (litryn_typography_line){0};
    if (line.written & LITRYN_LINE_PAINT)
    {
        next.color = LITRYN_TYPOGRAPHY_COLOR_SET | line.rgb;
        next.ink = line.ink;
    }
    if (line.written & LITRYN_LINE_WIDTH)
    {
        next.width = line.width;
        next.set |= LITRYN_TYPOGRAPHY_LINE_WIDTH;
    }
    if (line.written & LITRYN_LINE_OFFSET)
    {
        next.offset = line.offset;
        next.set |= LITRYN_TYPOGRAPHY_LINE_OFFSET;
    }
    if (line.written & LITRYN_LINE_DASH)
    {
        /* `dash: []` is solid. */
        if (line.dash_count > LITRYN_TYPOGRAPHY_DASHES)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
        }
        next.dash_count = line.dash_count;
        memcpy(next.dash, line.dash, line.dash_count * sizeof(line.dash[0]));
        next.set = line.dash_count ? next.set | LITRYN_TYPOGRAPHY_LINE_DASH
                                   : next.set & ~(unsigned)LITRYN_TYPOGRAPHY_LINE_DASH;
    }
    context->values.decoration |= bit;
    *line_of(&context->values, item->property) = next;
    return LITRYN_OK;
}

/* The typography property of a presentation property; PROPERTY_COUNT for none. */
static litryn_typography_property typography_property(litryn_presentation_property id)
{
    static const litryn_typography_property properties[] = {
        LITRYN_TYPOGRAPHY_FONT_FAMILY,
        LITRYN_TYPOGRAPHY_FONT_SIZE,
        LITRYN_TYPOGRAPHY_LANGUAGE,
        LITRYN_TYPOGRAPHY_FONT_WEIGHT,
        LITRYN_TYPOGRAPHY_FONT_STYLE,
        LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
        LITRYN_TYPOGRAPHY_OVERLINE_LINE,
        LITRYN_TYPOGRAPHY_TEXT_COLOR,
        LITRYN_TYPOGRAPHY_CAPS,
        LITRYN_TYPOGRAPHY_FIGURES,
        LITRYN_TYPOGRAPHY_FIGURE_SPACING,
        LITRYN_TYPOGRAPHY_LIGATURES,
        LITRYN_TYPOGRAPHY_DISCRETIONARY_LIGATURES,
        LITRYN_TYPOGRAPHY_KERNING,
        LITRYN_TYPOGRAPHY_FRACTIONS,
        LITRYN_TYPOGRAPHY_ORDINALS,
        LITRYN_TYPOGRAPHY_SWASH,
        LITRYN_TYPOGRAPHY_STYLISTIC_SETS,
        LITRYN_TYPOGRAPHY_TRACKING,
        LITRYN_TYPOGRAPHY_MATH_FONT,
        LITRYN_TYPOGRAPHY_STRIKE_LINE,
        LITRYN_TYPOGRAPHY_OVERPRINT,
        LITRYN_TYPOGRAPHY_TEXT_STROKE};
    _Static_assert(sizeof(properties) / sizeof(*properties) == LITRYN_PRESENTATION_PROPERTY_COUNT,
                   "one typography property per presentation property");
    return (size_t)id < sizeof(properties) / sizeof(*properties) ? properties[id]
                                                                 : LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
}

static litryn_result collect_property(builder *b, litryn_authored_entry entry,
                                      litryn_authored_entry_kind role,
                                      litryn_typography_contribution kind)
{
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->resolution.work.property_bindings;
    char spelling[32] = {0}; /* `discretionary-ligatures`, the longest name, fits. */
    bool fits = false;
    litryn_authored_node_info binding;
    TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
    if (entry.kind != role || binding.kind != LITRYN_AUTHORED_BINDING || binding.entry_count != 1 ||
        binding.child_count != 0 || binding.reference_count != 0)
    {
        return structure_error(b, entry.target);
    }
    TRY(name(b, entry.target, spelling, sizeof(spelling), &fits));
    litryn_typography_property property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    if (fits)
    {
        property = typography_property(
            litryn_presentation_property_name((const unsigned char *)spelling, strlen(spelling)));
    }
    if (property == LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target, property);
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
    if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE)
    {
        return structure_error(b, entry.target);
    }
    TRY(append_candidate(b, property, kind, entry.target, value.target));
    return LITRYN_OK;
}

/* The paragraph box (LANGUAGE_12 §6), read as a frame's paint is (fill, stroke, corner) and its
 * inset and box-width. A value that is wrong is located at it; a refusal leaves the box unread. */
enum
{
    BOX_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_DASH | LITRYN_LINE_CAP |
        LITRYN_LINE_JOIN | LITRYN_LINE_ALIGN
};

static bool box_refused(const builder *b)
{
    return b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED;
}

static litryn_result box_none(builder *b, litryn_authored_handle h, bool *none)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    *none = false;
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, h, &sentinel));
        *none = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    }
    return LITRYN_OK;
}

static void merge_text_stroke(litryn_typography_context *context, const litryn_line_value *written);

/* `text-stroke:` (LANGUAGE_12 §5, §6): `none`, a paint, a line's name or a record of its paint,
 * width and join, merging by part with the stroke it overrides; a paint left out is the text's
 * colour and a width left out 1pt. */
static litryn_result resolve_text_stroke(builder *b, const candidate *item,
                                         litryn_typography_context *context)
{
    enum
    {
        TEXT_STROKE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN
    };

    bool none = false;
    TRY(box_none(b, item->value, &none));
    if (none)
    {
        context->values.stroked = false;
        context->values.text_stroke = (litryn_typography_line){0};
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_value line;
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, item->value, TEXT_STROKE,
                             names ? &scope.lines : NULL, names, b->budget, &line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at, item->property);
    }
    if (e.named && ((line.written & ~(unsigned)TEXT_STROKE) ||
                    ((line.written & LITRYN_LINE_PAINT) && !line.painted)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    const litryn_authored_handle paint =
        e.outcome == LITRYN_LINE_NOT_LINE ? item->value : e.values[0];
    if (litryn_authored_handle_is_valid(paint))
    {
        litryn_color_evaluation col;
        TRY(litryn_color_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                  b->request->authored, paint, names ? &scope.colors : NULL, names,
                                  b->budget, &col));
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                          col.outcome == LITRYN_COLOR_INVALID ? col.at : paint, item->property);
        }
        line.written |= LITRYN_LINE_PAINT;
        line.rgb = col.rgb;
        line.ink = col.ink;
    }
    merge_text_stroke(context, &line);
    return LITRYN_OK;
}

/* A text stroke's written parts over the stroke it overrides (resolve_text_stroke), its paint
 * resolved: `rgb` and `ink` where `written` holds its paint. A library's style's arrives so. */
static void merge_text_stroke(litryn_typography_context *context, const litryn_line_value *written)
{
    const litryn_line_value line = *written;
    litryn_typography_line next =
        context->values.stroked ? context->values.text_stroke : (litryn_typography_line){0};
    if (line.written & LITRYN_LINE_PAINT)
    {
        next.color = LITRYN_TYPOGRAPHY_COLOR_SET | line.rgb;
        next.ink = line.ink;
    }
    if (line.written & LITRYN_LINE_WIDTH)
    {
        next.width = line.width;
        next.set |= LITRYN_TYPOGRAPHY_LINE_WIDTH;
    }
    if (line.written & LITRYN_LINE_JOIN)
    {
        next.join = line.join;
        next.set |= LITRYN_TYPOGRAPHY_LINE_JOIN;
    }
    context->values.stroked = true;
    context->values.text_stroke = next;
}

void litryn_typography_printed(const litryn_typography_values *values, litryn_u32 *color,
                               litryn_ink *ink)
{
    const unsigned char o = values->overprint;
    *color = values->color;
    *ink = values->ink;
    if (o == LITRYN_TYPOGRAPHY_OVERPRINT_UNSET)
    {
        return;
    }
    if (!*color)
    {
        *color = LITRYN_TYPOGRAPHY_COLOR_SET;
        *ink = (litryn_ink){.space = LITRYN_INK_CMYK,
                            .flags = LITRYN_INK_BLACK,
                            .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    ink->flags |= o == LITRYN_TYPOGRAPHY_OVERPRINT_FILL || o == LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                      ? LITRYN_INK_OVERPRINT
                      : LITRYN_INK_KNOCKOUT;
}

bool litryn_typography_stroke_printed(const litryn_typography_values *values, litryn_u32 *color,
                                      litryn_ink *ink)
{
    *color = 0;
    *ink = (litryn_ink){0};
    if (!values->stroked)
    {
        return false;
    }
    *color = values->text_stroke.color ? values->text_stroke.color : values->color;
    *ink = values->text_stroke.color ? values->text_stroke.ink : values->ink;
    if (!*color)
    {
        /* The built-in black by name, so how it prints has a colour to travel with. */
        *color = LITRYN_TYPOGRAPHY_COLOR_SET;
        *ink = (litryn_ink){.space = LITRYN_INK_CMYK,
                            .flags = LITRYN_INK_BLACK,
                            .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    const unsigned char o = values->overprint;
    ink->flags &= (unsigned char)~(LITRYN_INK_OVERPRINT | LITRYN_INK_KNOCKOUT);
    ink->flags |= o == LITRYN_TYPOGRAPHY_OVERPRINT_STROKE || o == LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                      ? LITRYN_INK_OVERPRINT
                      : LITRYN_INK_KNOCKOUT;
    return true;
}

/* A paint: a colour, a tint, `none` (*painted false) or, for a fill, a gradient. */
static litryn_result box_paint(builder *b, litryn_authored_handle h, bool fill, bool *painted,
                               unsigned rgb[3], litryn_ink *ink, litryn_gradient *gradient)
{
    bool none;
    TRY(box_none(b, h, &none));
    *painted = !none;
    if (none)
    {
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_gradient read = {0};
    litryn_color_evaluation col = {0};
    TRY(litryn_gradient_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                 b->request->authored, h, names ? &scope.gradients : NULL,
                                 names ? &scope.colors : NULL, names, b->budget, &read, &col));
    if (col.outcome == LITRYN_COLOR_INVALID || (col.outcome == LITRYN_COLOR_EVALUATED && !fill))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                      col.outcome == LITRYN_COLOR_INVALID ? col.at : h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (col.outcome == LITRYN_COLOR_EVALUATED)
    {
        *gradient = read;
        col.rgb = read.rgb[0];
        col.ink = read.ink[0];
    }
    else
    {
        TRY(litryn_color_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                  b->request->authored, h, names ? &scope.colors : NULL, names,
                                  b->budget, &col));
        if (col.outcome != LITRYN_COLOR_EVALUATED)
        {
            return refuse(
                b,
                col.outcome == LITRYN_COLOR_INVALID ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                                    : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                col.outcome == LITRYN_COLOR_INVALID ? col.at : h, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (col.rgb >> (16 - 8 * i)) & 0xffu;
    }
    *ink = col.ink;
    return LITRYN_OK;
}

/* A length of the box: absolute, zero or more (positive when `positive`). */
static litryn_result box_length(builder *b, litryn_authored_handle h, bool positive,
                                litryn_quantity_length *out)
{
    litryn_quantity_evaluation e;
    TRY(evaluate_named(b, h, &e));
    if (e.outcome != LITRYN_QUANTITY_EVALUATED || e.value.kind != LITRYN_QUANTITY_LENGTH)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (e.value.as.length.absolute.negative || e.value.as.length.em.numerator ||
        (positive && !e.value.as.length.absolute.numerator))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = e.value.as.length;
    return LITRYN_OK;
}

static const litryn_publishing_value *graph_value(const litryn_publishing_view *view,
                                                  const char *name, size_t length);

/* A box's record (`corner:`, `inset:`, `stroke:` by edge) written as the name of a `\\let` record
 * (LANGUAGE_12 §3, any record may be named): that record's expression, read exactly as if written
 * in place, so what it holds is located where the `\\let` writes it. Anything else, a library's
 * record among it (its reader's own bytes are in the library), is `h` as written. */
static litryn_result named_box_record(builder *b, litryn_authored_handle h,
                                      litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    char spelled[LITRYN_PUBLISHING_ID_BYTES];
    bool fits = false;
    if (n.kind != LITRYN_AUTHORED_SYMBOL || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    TRY(name(b, h, spelled, sizeof(spelled), &fits));
    litryn_publishing_view view;
    if (!fits || litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = graph_value(&view, spelled, strlen(spelled));
    if (v && v->kind == LITRYN_PUBLISHING_VALUE_RECORD &&
        litryn_authored_handle_is_valid(v->expression))
    {
        *out = v->expression;
    }
    return LITRYN_OK;
}

/* A record of named parts, each a length, merging by part with zero: `inset` (top, right, bottom,
 * left) and `corner` (top-left, top-right, bottom-right, bottom-left); one length is every part. An
 * unknown or repeated part is located at its binding. */
static litryn_result box_parts(builder *b, litryn_authored_handle h, const char *const parts[4],
                               litryn_quantity_length out[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    TRY(named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(box_length(b, h, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    out[0] = out[1] = out[2] = out[3] = zero;
    unsigned written = 0;
    for (size_t i = 0; i < n.entry_count && !box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(parts[k], key)))
        {
            ++k;
        }
        if (k == 4 || (written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        written |= 1u << k;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        TRY(box_length(b, value.target, false, &out[k]));
    }
    return LITRYN_OK;
}

/* One line of the box: a paint, a line's name or a line record of a box's parts, merging by part
 * with the default line (1pt, solid, butt, mitred, centred) into `g`'s stroke. */
static litryn_result box_line(builder *b, litryn_authored_handle h, litryn_publishing_graphic *g)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, h, BOX_LINE, names ? &scope.lines : NULL, names,
                             b->budget, &g->line, &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (e.named && (g->line.written & ~(unsigned)BOX_LINE))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_handle paint = e.outcome == LITRYN_LINE_NOT_LINE ? h : e.values[0];
    bool stroked = false;
    if (e.outcome == LITRYN_LINE_EVALUATED && e.named && (g->line.written & LITRYN_LINE_PAINT))
    {
        stroked = g->line.painted;
        for (size_t i = 0; i < 3; ++i)
        {
            g->stroke_rgb[i] = (g->line.rgb >> (16 - 8 * i)) & 0xffu;
        }
        g->stroke_ink = g->line.ink;
    }
    if (g->line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = g->line.width;
    }
    if (litryn_authored_handle_is_valid(paint))
    {
        litryn_gradient unused = {0};
        TRY(box_paint(b, paint, false, &stroked, g->stroke_rgb, &g->stroke_ink, &unused));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke:` as a record of the box's edges (top, right, bottom, left), each a line: a record whose
 * first part names an edge. Mixing edges with anything else, or an edge written twice, is located
 * at the first entry that departs. *edged false: no edge record. */
static litryn_result box_edges(builder *b, litryn_authored_handle h, litryn_paragraph_box *box,
                               bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    TRY(named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count && !box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(edges[k], key)))
        {
            ++k;
        }
        if (i == 0 && k == 4)
        {
            return LITRYN_OK; /* A line record, or no stroke at all: its reader decides. */
        }
        if (k == 4 || (box->edges.written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        litryn_publishing_graphic one = {
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        TRY(box_line(b, value.target, &one));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = one.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    *edged = !box_refused(b);
    return LITRYN_OK;
}

typedef struct native_option native_option;

/* The graph's value or record field named `name` (`length` bytes), or NULL (LANGUAGE_12 §12). */
static const litryn_publishing_value *graph_value(const litryn_publishing_view *view,
                                                  const char *name, size_t length)
{
    for (size_t i = 0; i < view->value_count + view->field_count; ++i)
    {
        const litryn_publishing_value *v =
            i < view->value_count ? &view->values[i] : &view->fields[i - view->value_count];
        if (strlen(v->id) == length && !memcmp(v->id, name, length))
        {
            return v;
        }
    }
    return NULL;
}

static litryn_result native_paint(builder *b, const native_option *o, const char *key, bool fill,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient);
static litryn_result native_line(builder *b, const native_option *o, const char *key,
                                 litryn_publishing_graphic *g);
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged);
static litryn_result native_parts(builder *b, const native_option *o, const char *key,
                                  const char *const parts[4], litryn_quantity_length out[4]);

/* The box a block scope's found properties make (shape->box, shape->box_set), into `out`; with
 * `own`, each property bit `own->set` holds is a generated element's own option instead, named
 * by `own->keys` (LANGUAGE_12 §9a). */
typedef struct native_box
{
    const native_option *option;
    unsigned set;
    const char *keys[LITRYN_PUBLISHING_BOX_PROPERTIES];
} native_box;

static litryn_result box_read_with(builder *b, const shape *s, const native_box *own,
                                   litryn_paragraph_box *out)
{
    static const char *const corners[4] = {"top-left", "top-right", "bottom-right", "bottom-left"};
    static const char *const sides[4] = {"top", "right", "bottom", "left"};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    *out = (litryn_paragraph_box){
        .paint = {.page = SIZE_MAX,
                  .sequence = SIZE_MAX,
                  .shape = SIZE_MAX,
                  .kind = LITRYN_PUBLISHING_RECTANGLE,
                  .lengths = {zero,
                              zero,
                              zero,
                              zero,
                              {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}},
                  .corner = {.radius = {zero, zero, zero, zero}}},
        .inset = {zero, zero, zero, zero},
        .width = zero};
    const litryn_authored_handle *v = s->box;
    const unsigned mine = own ? own->set : 0;
    const unsigned set = s->box_set | mine;
    if (set & (1u << LITRYN_PUBLISHING_BOX_FILL))
    {
        bool painted;
        if (mine & (1u << LITRYN_PUBLISHING_BOX_FILL))
        {
            TRY(native_paint(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_FILL], true, &painted,
                             out->paint.rgb, &out->paint.ink, &out->paint.gradient));
        }
        else
        {
            TRY(box_paint(b, v[LITRYN_PUBLISHING_BOX_FILL], true, &painted, out->paint.rgb,
                          &out->paint.ink, &out->paint.gradient));
        }
        out->paint.paints |= painted ? LITRYN_PUBLISHING_FILLED : 0u;
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_STROKE)))
    {
        if (mine & (1u << LITRYN_PUBLISHING_BOX_STROKE))
        {
            const char *key = own->keys[LITRYN_PUBLISHING_BOX_STROKE];
            TRY(native_edges(b, own->option, key, out, &out->edged));
            if (!out->edged && !box_refused(b))
            {
                TRY(native_line(b, own->option, key, &out->paint));
            }
        }
        else
        {
            TRY(box_edges(b, v[LITRYN_PUBLISHING_BOX_STROKE], out, &out->edged));
            if (!out->edged && !box_refused(b))
            {
                TRY(box_line(b, v[LITRYN_PUBLISHING_BOX_STROKE], &out->paint));
            }
        }
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_CORNER)))
    {
        out->paint.corner.form = 1;
        if (mine & (1u << LITRYN_PUBLISHING_BOX_CORNER))
        {
            TRY(native_parts(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_CORNER], corners,
                             out->paint.corner.radius));
        }
        else
        {
            TRY(box_parts(b, v[LITRYN_PUBLISHING_BOX_CORNER], corners, out->paint.corner.radius));
        }
    }
    if (!box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_INSET)))
    {
        if (mine & (1u << LITRYN_PUBLISHING_BOX_INSET))
        {
            TRY(native_parts(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_INSET], sides,
                             out->inset));
        }
        else
        {
            TRY(box_parts(b, v[LITRYN_PUBLISHING_BOX_INSET], sides, out->inset));
        }
    }
    if (!box_refused(b) && (s->box_set & (1u << LITRYN_PUBLISHING_BOX_WIDTH)))
    {
        const litryn_authored_handle h = v[LITRYN_PUBLISHING_BOX_WIDTH];
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(b->request->authored, h, &n));
        char word[8] = {0};
        bool fits = false;
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(name(b, h, word, sizeof(word), &fits));
        }
        if (fits && (!strcmp(word, "text") || !strcmp(word, "column")))
        {
            out->width_kind = !strcmp(word, "text") ? 1 : 0;
        }
        else
        {
            /* A length, or a shared value's name holding one; any other word is out of range. */
            litryn_quantity_evaluation e;
            TRY(evaluate_named(b, h, &e));
            if (n.kind == LITRYN_AUTHORED_SYMBOL && e.outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->width_kind = 2;
            TRY(box_length(b, h, true, &out->width));
        }
    }
    return LITRYN_OK;
}

static litryn_result box_read(builder *b, const shape *s, litryn_paragraph_box *out)
{
    return box_read_with(b, s, NULL, out);
}

/* A generated table's, row's or cell's option (LANGUAGE_12 §9a): its node's settings at `key`, a
 * record's parts and a list's entries at dotted keys below it (`stroke.top.width`). Its values have
 * the source's meaning and admission; a refusal names no source, only the call that built it. */
struct native_option
{
    const litryn_content_value *value;
    litryn_content_handle node;
};

static bool native_find(const native_option *o, const char *key, litryn_content_setting *out)
{
    return litryn_content_setting_find(o->value, o->node, key, out);
}

/* How many settings sit below `key` (`key.…`), and whether `key` itself is one. */
static litryn_result native_below(builder *b, const native_option *o, const char *key,
                                  size_t *below, bool *whole)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(o->value, o->node, &info));
    const size_t length = strlen(key);
    *below = 0;
    *whole = false;
    for (size_t i = 0; i < info.setting_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_setting s;
        TRY(litryn_content_setting_at(o->value, o->node, i, &s));
        if (!strncmp(s.key, key, length))
        {
            *whole |= s.key[length] == 0;
            *below += s.key[length] == '.';
        }
    }
    return LITRYN_OK;
}

static litryn_result native_refuse(builder *b, litryn_typography_outcome outcome)
{
    return refuse(b, outcome, litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static bool native_word(const litryn_content_setting *s, const char *word)
{
    return s->kind == LITRYN_CONTENT_SETTING_SYMBOL && s->text_length == strlen(word) &&
           !memcmp(s->text, word, s->text_length);
}

/* The word a setting names among `words` (NULL-terminated): its index; another word, or no
 * word, is out of range. */
static litryn_result native_choice(builder *b, const litryn_content_setting *s,
                                   const char *const *words, unsigned char *out)
{
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (native_word(s, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return native_refuse(b, s->kind == LITRYN_CONTENT_SETTING_SYMBOL
                                ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
}

/* A length as box_length reads one: absolute, zero or more (positive when `positive`). */
static litryn_result native_length(builder *b, const litryn_content_setting *s, bool positive,
                                   litryn_quantity_length *out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_LENGTH)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    const litryn_quantity_length l = s->quantity.as.length;
    if (l.absolute.negative || l.em.numerator || (positive && !l.absolute.numerator))
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = l;
    return LITRYN_OK;
}

/* A whole number from 0 to `limit`, as table_integer reads one. */
static litryn_result native_integer(builder *b, const litryn_content_setting *s, unsigned limit,
                                    unsigned *out)
{
    const litryn_quantity_rational r = s->quantity.as.scalar;
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_SCALAR ||
        r.negative || r.denominator != 1 || r.numerator > limit)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = (unsigned)r.numerator;
    return LITRYN_OK;
}

/* A paint, as box_paint reads one: an `(r:, g:, b:)` colour, or by name `none` (*painted false), a
 * built-in colour, or the document's `\\let` colour or, for a fill, gradient of that name. */
static litryn_result native_paint(builder *b, const native_option *o, const char *key, bool fill,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient)
{
    litryn_content_setting s;
    if (native_find(o, key, &s) && s.kind == LITRYN_CONTENT_SETTING_COLOR)
    {
        /* As a source record reads: its channels the preview, printed as RGB. */
        *painted = true;
        for (size_t i = 0; i < 3; ++i)
        {
            rgb[i] = (s.color >> (16 - 8 * i)) & 0xffu;
        }
        *ink = (litryn_ink){0};
        return LITRYN_OK;
    }
    if (!native_find(o, key, &s) || s.kind != LITRYN_CONTENT_SETTING_SYMBOL)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    *painted = !native_word(&s, "none");
    if (!*painted)
    {
        return LITRYN_OK;
    }
    char name[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (s.text_length >= sizeof(name))
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    memcpy(name, s.text, s.text_length);
    litryn_u32 color = 0;
    litryn_ink printed = {0};
    litryn_publishing_view paper_view;
    if (!strcmp(name, "paper") && b->request->publishing &&
        litryn_publishing_get(b->request->publishing, &paper_view) == LITRYN_OK &&
        paper_view.paper_set)
    {
        /* The document's paper colour (LANGUAGE_12 §5), printed as no ink. */
        (void)litryn_color_builtin(name, &color, &printed);
        color = paper_view.paper_rgb;
    }
    else if (!litryn_color_builtin(name, &color, &printed))
    {
        litryn_publishing_view view;
        if (!b->request->publishing ||
            litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.value_count + view.field_count));
        const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
        if (!v)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        if (v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT && fill)
        {
            *gradient = v->gradient;
            color = v->gradient.rgb[0];
            printed = v->gradient.ink[0];
        }
        else if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR)
        {
            color = v->rgb;
            printed = v->ink;
        }
        else
        {
            return native_refuse(b, v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT
                                        ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                        : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (color >> (16 - 8 * i)) & 0xffu;
    }
    *ink = printed;
    return LITRYN_OK;
}

/* One line, as box_line reads one: `none`, a paint's name, a `\\let` line's name standing for the
 * whole line, or a line record's parts at `key.paint`, `key.width`, `key.dash.1`…, `key.cap`,
 * `key.join` and `key.align`, merging by part with the default line in `g`. */
static litryn_result native_line(builder *b, const native_option *o, const char *key,
                                 litryn_publishing_graphic *g)
{
    size_t below = 0;
    bool whole = false;
    TRY(native_below(b, o, key, &below, &whole));
    if (whole == (below != 0))
    {
        /* A line is its name or its parts, never both. */
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    g->line = (litryn_line_value){0};
    char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
    bool paint = false, stroked = false;
    litryn_content_setting s;
    if (whole)
    {
        TRY(native_find(o, key, &s) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_publishing_view view;
        const litryn_publishing_value *v = NULL;
        if (s.kind == LITRYN_CONTENT_SETTING_SYMBOL && b->request->publishing &&
            litryn_publishing_get(b->request->publishing, &view) == LITRYN_OK)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                                   view.value_count + view.field_count));
            v = graph_value(&view, (const char *)s.text, s.text_length);
            v = v && v->kind == LITRYN_PUBLISHING_VALUE_LINE ? v : NULL;
        }
        if (v)
        {
            g->line = v->line;
            if (g->line.written & ~(unsigned)BOX_LINE)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            if (g->line.written & LITRYN_LINE_PAINT)
            {
                stroked = g->line.painted;
                for (size_t i = 0; i < 3; ++i)
                {
                    g->stroke_rgb[i] = (g->line.rgb >> (16 - 8 * i)) & 0xffu;
                }
                g->stroke_ink = g->line.ink;
            }
        }
        else
        {
            paint = true;
            (void)snprintf(path, sizeof(path), "%s", key);
        }
    }
    else
    {
        static const char *const caps[] = {"butt", "round", "square", NULL};
        static const char *const joins[] = {"miter", "round", "bevel", NULL};
        static const char *const aligns[] = {"center", "inside", "outside", NULL};
        static const char *const words[] = {"cap", "join", "align"};
        unsigned char *into[] = {&g->line.cap, &g->line.join, &g->line.align};
        const char *const *choices[] = {caps, joins, aligns};
        static const unsigned bits[] = {LITRYN_LINE_CAP, LITRYN_LINE_JOIN, LITRYN_LINE_ALIGN};
        size_t read = 0;
        (void)snprintf(path, sizeof(path), "%s.paint", key);
        paint = native_find(o, path, &s);
        read += paint;
        (void)snprintf(path, sizeof(path), "%s.width", key);
        if (native_find(o, path, &s))
        {
            ++read;
            TRY(native_length(b, &s, true, &g->line.width));
            g->line.written |= LITRYN_LINE_WIDTH;
        }
        for (size_t k = 0; k < 3; ++k)
        {
            (void)snprintf(path, sizeof(path), "%s.%s", key, words[k]);
            if (native_find(o, path, &s))
            {
                ++read;
                TRY(native_choice(b, &s, choices[k], into[k]));
                g->line.written |= bits[k];
            }
        }
        for (size_t k = 0; k < LITRYN_LINE_DASHES; ++k)
        {
            (void)snprintf(path, sizeof(path), "%s.dash.%zu", key, k + 1);
            if (!native_find(o, path, &s))
            {
                break;
            }
            ++read;
            TRY(native_length(b, &s, true, &g->line.dash[k]));
            g->line.dash_count = k + 1;
            g->line.written |= LITRYN_LINE_DASH;
        }
        if (read != below)
        {
            /* A part no line has, or a dash past a gap. */
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        if (paint)
        {
            g->line.written |= LITRYN_LINE_PAINT;
            (void)snprintf(path, sizeof(path), "%s.paint", key);
        }
    }
    if (g->line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = g->line.width;
    }
    if (paint)
    {
        litryn_gradient unused = {0};
        TRY(native_paint(b, o, path, false, &stroked, g->stroke_rgb, &g->stroke_ink, &unused));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke` as a record of the box's edges, each a line at `key.top`… (box_edges). *edged false:
 * no edge is written; edges mixed with a line's parts are refused. */
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    size_t below = 0, counted = 0;
    bool whole = false;
    TRY(native_below(b, o, key, &below, &whole));
    for (size_t k = 0; k < 4; ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, edges[k]);
        size_t inner = 0;
        bool edge_whole = false;
        TRY(native_below(b, o, path, &inner, &edge_whole));
        if (!inner && !edge_whole)
        {
            continue;
        }
        counted += inner + edge_whole;
        litryn_publishing_graphic one = {
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        TRY(native_line(b, o, path, &one));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = one.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    if (counted && (whole || counted != below))
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *edged = counted != 0 && !box_refused(b);
    return LITRYN_OK;
}

/* Named parts each a length, merging with zero, or one length for every part (box_parts). */
static litryn_result native_parts(builder *b, const native_option *o, const char *key,
                                  const char *const parts[4], litryn_quantity_length out[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_content_setting s;
    if (native_find(o, key, &s))
    {
        TRY(native_length(b, &s, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    out[0] = out[1] = out[2] = out[3] = zero;
    for (size_t k = 0; k < 4 && !box_refused(b); ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, parts[k]);
        if (native_find(o, path, &s))
        {
            TRY(native_length(b, &s, false, &out[k]));
        }
    }
    return LITRYN_OK;
}

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    return a.absolute.numerator == b.absolute.numerator &&
           a.absolute.denominator == b.absolute.denominator &&
           a.absolute.negative == b.absolute.negative && a.em.numerator == b.em.numerator &&
           a.em.denominator == b.em.denominator && a.em.negative == b.em.negative;
}

/* Two gradients that paint alike: kind, angle and every stop's place, colour and ink. */
/* Two lines that paint alike: paint, width, dash, cap, join and alignment. */
static bool same_line(const litryn_line_value *a, unsigned rgb_a, const litryn_line_value *b,
                      unsigned rgb_b, litryn_quantity_length width_a,
                      litryn_quantity_length width_b)
{
    if (rgb_a != rgb_b || !same_length(width_a, width_b) || a->cap != b->cap ||
        a->join != b->join || a->align != b->align || a->dash_count != b->dash_count)
    {
        return false;
    }
    for (size_t k = 0; k < a->dash_count; ++k)
    {
        if (!same_length(a->dash[k], b->dash[k]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_paragraph_box_equal(const litryn_paragraph_box *a, const litryn_paragraph_box *b)
{
    const litryn_publishing_graphic *p = &a->paint, *q = &b->paint;
    if (p->paints != q->paints || a->edged != b->edged || a->width_kind != b->width_kind ||
        (a->width_kind == 2 && !same_length(a->width, b->width)))
    {
        return false;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if (!same_length(a->inset[k], b->inset[k]) ||
            !same_length(p->corner.radius[k], q->corner.radius[k]))
        {
            return false;
        }
    }
    if (p->paints & LITRYN_PUBLISHING_FILLED)
    {
        if (memcmp(p->rgb, q->rgb, sizeof(p->rgb)) ||
            !litryn_gradient_equal(&p->gradient, &q->gradient))
        {
            return false;
        }
    }
    if (a->edged)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_line_value *l = &a->edges.edge[k].line, *m = &b->edges.edge[k].line;
            const bool on = (a->edges.written >> k & 1u) && l->painted;
            if (on != ((b->edges.written >> k & 1u) && m->painted) ||
                (on && !same_line(l, l->rgb, m, m->rgb, l->width, m->width)))
            {
                return false;
            }
        }
        return true;
    }
    if (!(p->paints & LITRYN_PUBLISHING_STROKED))
    {
        return true;
    }
    const unsigned rgb_p = p->stroke_rgb[0] << 16 | p->stroke_rgb[1] << 8 | p->stroke_rgb[2];
    const unsigned rgb_q = q->stroke_rgb[0] << 16 | q->stroke_rgb[1] << 8 | q->stroke_rgb[2];
    return litryn_gradient_equal(&p->stroke_gradient, &q->stroke_gradient) &&
           same_line(&p->line, rgb_p, &q->line, rgb_q, p->lengths[4], q->lengths[4]);
}

const litryn_gradient *litryn_typography_gradient_at(const litryn_typography_result *result,
                                                     litryn_u32 gradient)
{
    if (!result || !gradient || gradient > result->gradients.length)
    {
        return NULL;
    }
    return &((const litryn_gradient *)result->gradients.data)[gradient - 1];
}

size_t litryn_typography_gradient_count(const litryn_typography_result *result)
{
    return result ? result->gradients.length : 0;
}

const litryn_table *litryn_typography_table_at(const litryn_typography_result *result, size_t table)
{
    if (!result || table >= result->tables.length)
    {
        return NULL;
    }
    return &((const litryn_table *)result->tables.data)[table];
}

const litryn_table_part *litryn_typography_table_part_at(const litryn_typography_result *result,
                                                         size_t part)
{
    if (!result || !part || part > result->table_parts.length)
    {
        return NULL;
    }
    return &((const litryn_table_part *)result->table_parts.data)[part - 1];
}

litryn_typography_table_place
litryn_typography_context_table(const litryn_typography_result *result,
                                const litryn_typography_context *c)
{
    litryn_typography_table_place place = {0};
    const litryn_table_part *part =
        c && c->table_kind > 1 ? litryn_typography_table_part_at(result, c->table_at) : NULL;
    if (c && c->table_kind == 1)
    {
        place.table = c->table_at;
    }
    else if (part)
    {
        place.table = part->table + 1;
        place.row = c->table_kind == 2 ? c->table_at : part->row + 1;
        place.cell = c->table_kind == 3 ? c->table_at : 0;
        place.ordinal = c->table_ordinal;
    }
    return place;
}

const litryn_paragraph_box *litryn_typography_box_at(const litryn_typography_result *result,
                                                     size_t box)
{
    if (!result || !box || box > result->boxes.length)
    {
        return NULL;
    }
    return &((const litryn_paragraph_box *)result->boxes.data)[box - 1];
}

static litryn_result collect_named_id_as(builder *b, const char *id, litryn_authored_handle subject,
                                         litryn_publishing_paragraph *paragraph,
                                         litryn_typography_contribution contribution)
{
    b->chain_box_set = 0;
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    /* Lookup compares bounded copied IDs; charge its worst-case scan before
     * resolving. Property records and original source reads charge below. */
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           2 * view.style_count + LITRYN_PUBLISHING_STYLE_DEPTH));
    size_t declared = 0;
    while (declared < view.style_count && strcmp(view.styles[declared].id, id))
    {
        ++declared;
    }
    if (declared == view.style_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH];
    size_t count;
    if (litryn_publishing_named_style(b->request->publishing, b->request->source,
                                      b->request->source_id, b->request->authored, id, records,
                                      &count, paragraph) != LITRYN_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    size_t at = 0;
    while (strcmp(view.styles[at].id, id))
    {
        ++at; /* Declared: the lookup above found it. */
    }
    litryn_authored_node_info n;
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    for (size_t i = 0; i < count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_library_style *library = view.styles[at].library;
        at = view.styles[at].base;
        if (library)
        {
            /* Values read once from the library's bytes: no handle crosses the source. */
            for (size_t k = 0; k < library->typed_count; ++k)
            {
                const litryn_typography_property property =
                    typography_property(library->typed[k].kind);
                if (selected[property])
                {
                    continue;
                }
                selected[property] = true;
                TRY(append_candidate(b, property, contribution, litryn_authored_handle_null(),
                                     litryn_authored_handle_null()));
                candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
                c->native = true;
                c->typed = library->typed[k];
                c->library = library;
                c->property_index = k;
            }
            continue;
        }
        if (!litryn_authored_handle_is_valid(records[i]))
        {
            continue; /* This style sets no text properties; a base still may. */
        }
        /* The style's own flat options: only its text-class bindings are this owner's. */
        TRY(litryn_authored_result_node(b->request->authored, records[i], &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, records[i], j, &entry));
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(name(b, entry.target, key, sizeof(key), &fits));
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_BOX && paragraph)
            {
                /* The paragraph box, for a block scope: the nearest style in the chain sets each
                 * of its properties. */
                size_t k = 0;
                while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
                {
                    ++k;
                }
                if (!(b->chain_box_set & (1u << k)))
                {
                    litryn_authored_entry value;
                    TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0,
                                                     &value));
                    b->chain_box[k] = value.target;
                    b->chain_box_set |= 1u << k;
                }
                continue;
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT, contribution));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            else
            {
                selected[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result collect_named_id(builder *b, const char *id, litryn_authored_handle subject,
                                      litryn_publishing_paragraph *paragraph)
{
    return collect_named_id_as(b, id, subject, paragraph, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION);
}

/* One paragraph field from `from` into `into`. */
static void paragraph_field(litryn_publishing_paragraph *into,
                            const litryn_publishing_paragraph *from, unsigned field)
{
    if (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS)
    {
        into->lengths[field] = from->lengths[field];
    }
    switch (field)
    {
        case LITRYN_PUBLISHING_COMPOSER:
            into->line_oriented = from->line_oriented;
            break;
        case LITRYN_PUBLISHING_BREAK_BEFORE:
            into->break_before = from->break_before;
            break;
        case LITRYN_PUBLISHING_KEEP_WITH_NEXT:
            into->keep_with_next = from->keep_with_next;
            break;
        case LITRYN_PUBLISHING_ORPHANS:
            into->orphans = from->orphans;
            break;
        case LITRYN_PUBLISHING_WIDOWS:
            into->widows = from->widows;
            break;
        case LITRYN_PUBLISHING_START_INDENT:
            into->start_indent = from->start_indent;
            break;
        case LITRYN_PUBLISHING_FIRST_INDENT:
            into->first_indent = from->first_indent;
            break;
        case LITRYN_PUBLISHING_END_INDENT:
            into->end_indent = from->end_indent;
            break;
        case LITRYN_PUBLISHING_TAB_SIZE:
            into->tab_size = from->tab_size;
            break;
        case LITRYN_PUBLISHING_TAB_STOPS:
            memcpy(into->tab_stops, from->tab_stops, sizeof(into->tab_stops));
            memcpy(into->tab_align, from->tab_align, sizeof(into->tab_align));
            memcpy(into->tab_at_end, from->tab_at_end, sizeof(into->tab_at_end));
            memcpy(into->tab_leader, from->tab_leader, sizeof(into->tab_leader));
            into->tab_stop_count = from->tab_stop_count;
            break;
        case LITRYN_PUBLISHING_DROP_CAP:
            into->drop_cap = from->drop_cap;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_LETTERS:
            into->drop_cap_letters = from->drop_cap_letters;
            break;
        case LITRYN_PUBLISHING_DROP_CAP_STYLE:
            memcpy(into->drop_cap_style, from->drop_cap_style, sizeof(into->drop_cap_style));
            break;
        case LITRYN_PUBLISHING_SPLIT:
            into->split = from->split;
            break;
        case LITRYN_PUBLISHING_SPLIT_GUTTER:
            into->split_gutter = from->split_gutter;
            break;
        case LITRYN_PUBLISHING_SPAN:
            into->span = from->span;
            break;
        case LITRYN_PUBLISHING_FIRST_LINE_STYLE:
            memcpy(into->first_line_style, from->first_line_style, sizeof(into->first_line_style));
            break;
        case LITRYN_PUBLISHING_BASELINE_GRID_ALIGN:
            into->baseline_grid_align = from->baseline_grid_align;
            break;
        case LITRYN_PUBLISHING_MARKER:
            memcpy(into->marker, from->marker, sizeof(into->marker));
            break;
        case LITRYN_PUBLISHING_MARKER_GAP:
            into->marker_gap = from->marker_gap;
            break;
        default:
            break;
    }
    into->specified |= 1u << field;
}

/* The style a `style:` value names, `name` or `library.name`, into `id`. */
static litryn_result style_reference(builder *b, litryn_authored_handle value, char *id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || own_issue(n))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    bool fits = false;
    TRY(qualified_name(b, value, id, LITRYN_PUBLISHING_ID_BYTES, &fits));
    return fits ? LITRYN_OK : structure_error(b, value);
}

/* Where a style was declared: "" for the document, else its library's qualifier. */
static size_t style_origin(const litryn_publishing_style *style)
{
    if (!style->library)
    {
        return 0;
    }
    const char *dot = strchr(style->id, '.');
    return dot ? (size_t)(dot - style->id) : 0;
}

static bool same_origin(const litryn_publishing_style *a, const litryn_publishing_style *b)
{
    const size_t length = style_origin(a);
    return !a->library == !b->library && length == style_origin(b) && !memcmp(a->id, b->id, length);
}

/* Whether `style` is `ancestor` or builds on it through `base:`. */
static bool derives_from(const litryn_publishing_view *view, size_t style, size_t ancestor)
{
    for (size_t depth = 0; style != SIZE_MAX && depth <= LITRYN_PUBLISHING_STYLE_DEPTH; ++depth)
    {
        if (style == ancestor)
        {
            return true;
        }
        style = view->styles[style].base;
    }
    return false;
}

/* An element's styles (LANGUAGE_12 §6): its own `style:` (step 2, `own`, may be null) first, then
 * its `for:` styles (step 3), most specific first: a property a
 * more specific style sets hides a less specific one's. At equal specificity the document's
 * styles hide a library's and a later library's an earlier one's; within one origin, a style
 * built on another matching style refines it, and two otherwise unrelated styles setting one
 * property on this element refuse here. Text goes to the candidates, paragraph fields to
 * `paragraph` (may be NULL); `style_id` gets the most specific style, whose chain supplies the
 * paragraph's composition, and `text_set` the text properties the styles set. */
/* The registry classes a text element takes among its own options (LANGUAGE_12 §6 step 1). */
#define OWN_TEXT (1u << LITRYN_PROPERTY_TEXT)
#define OWN_ALL \
    (OWN_TEXT | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION) | \
     (1u << LITRYN_PROPERTY_BOX))

/* Whether `key` is a property `out` takes as its own option; the element's call is then the first
 * of its own option sets. */
static bool own_property(shape *out, litryn_authored_handle node, const char *key)
{
    const litryn_property_class kind =
        litryn_property_class_of((const unsigned char *)key, strlen(key));
    if (kind == LITRYN_PROPERTY_UNKNOWN || !(out->own_classes & (1u << kind)))
    {
        return false;
    }
    out->own_nodes[0] = node;
    out->own_count = out->own_count ? out->own_count : 1;
    return true;
}

/* Which owner set a text property, paragraph field or box property: an element's own options. */
#define OWN_OPTIONS (SIZE_MAX - 1)

/* The registry class of an option binding's name, LITRYN_PROPERTY_UNKNOWN for anything else. */
static litryn_result binding_class(builder *b, litryn_authored_entry entry,
                                   litryn_property_class *out, size_t *property)
{
    *out = LITRYN_PROPERTY_UNKNOWN;
    litryn_authored_node_info binding;
    TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
    if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
    {
        return LITRYN_OK;
    }
    char key[32] = {0};
    bool fits = false;
    TRY(name(b, entry.target, key, sizeof(key), &fits));
    *out = fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                : LITRYN_PROPERTY_UNKNOWN;
    *property = 0;
    if (*out == LITRYN_PROPERTY_BOX)
    {
        while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, *property), key))
        {
            ++*property;
        }
    }
    return LITRYN_OK;
}

/* The text properties written on the element, then on an item's list (LANGUAGE_12 §6 step 1):
 * each the first among the element's candidates, hiding every style's; one written twice on one
 * element is ambiguous there. */
static litryn_result own_text(builder *b, size_t *text_owner, size_t *text_candidate,
                              bool *text_set)
{
    const litryn_typography_shape *s = b->shape;
    unsigned from[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {0};
    for (unsigned k = 0; s && k < s->own_count; ++k)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            litryn_property_class kind;
            size_t unused;
            TRY(binding_class(b, entry, &kind, &unused));
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            const size_t before = b->candidates.length;
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                 LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            const size_t property =
                (size_t)((const candidate *)b->candidates.data)[before].property;
            if (from[property] == k + 1)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                              (litryn_typography_property)property);
            }
            if (from[property])
            {
                b->candidates.length = before; /* The item's own hides its list's. */
                continue;
            }
            from[property] = k + 1;
            text_owner[property] = OWN_OPTIONS;
            text_candidate[property] = before;
            if (text_set)
            {
                text_set[property] = true;
            }
        }
    }
    return LITRYN_OK;
}

/* Whether the style `id` or a style it builds on sets a composition property besides the
 * composer (a paragraph field): the element's composition is then resolved from that chain. A
 * library's style is read from its own bytes, which hold no handle here. */
static litryn_result chain_composition(builder *b, const char *id, bool *out)
{
    *out = false;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    size_t at = 0;
    while (at < view.style_count && strcmp(view.styles[at].id, id))
    {
        ++at;
    }
    for (unsigned steps = 0;
         !*out && steps < LITRYN_PUBLISHING_STYLE_DEPTH && at < view.style_count;
         ++steps, at = view.styles[at].base)
    {
        const litryn_authored_handle h = view.styles[at].composition;
        if (view.styles[at].library || !litryn_authored_handle_is_valid(h))
        {
            continue;
        }
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, h, &call));
        for (size_t i = 0; !*out && i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, h, i, &entry));
            litryn_property_class kind;
            size_t unused;
            TRY(binding_class(b, entry, &kind, &unused));
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                char key[32] = {0};
                bool fits = false;
                TRY(name(b, entry.target, key, sizeof(key), &fits));
                *out = fits && strcmp(key, "composer");
            }
        }
    }
    return LITRYN_OK;
}

/* The paragraph, box and composition properties written on the element, over everything its
 * styles set: an item's list's first, then the item's own (LANGUAGE_12 §6 step 1). The graph read
 * the paragraph properties (litryn_publishing_element_paragraph); an element with no paragraph of
 * its own admits text properties only. */
static litryn_result own_paragraph(builder *b, litryn_authored_handle node,
                                   litryn_publishing_paragraph *paragraph)
{
    litryn_typography_shape *s = b->shape;
    bool composition = false;
    for (unsigned k = s ? s->own_count : 0; k-- > 0;)
    {
        litryn_authored_node_info call;
        TRY(litryn_authored_result_node(b->request->authored, s->own_nodes[k], &call));
        unsigned boxes = 0;
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, s->own_nodes[k], i, &entry));
            litryn_property_class kind;
            size_t at = 0;
            TRY(binding_class(b, entry, &kind, &at));
            if (kind == LITRYN_PROPERTY_UNKNOWN || kind == LITRYN_PROPERTY_TEXT ||
                kind == LITRYN_PROPERTY_COUNTER)
            {
                continue;
            }
            if (!paragraph || !b->request->publishing)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                s->local_composition = s->own_nodes[k];
                composition = true;
            }
            else if (kind == LITRYN_PROPERTY_BOX)
            {
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || (boxes & (1u << at)))
                {
                    return structure_error(b, entry.target);
                }
                boxes |= 1u << at;
                s->box[at] = value.target;
                s->box_set |= 1u << at;
            }
        }
        litryn_publishing_paragraph written;
        if (paragraph &&
            litryn_publishing_element_paragraph(b->request->publishing, s->own_nodes[k], &written))
        {
            for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
            {
                if (written.specified & (1u << field))
                {
                    paragraph_field(paragraph, &written, field);
                }
            }
        }
    }
    if (!s || !paragraph || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    if (!composition && s->paragraph_style[0])
    {
        /* Its styles' composition (LANGUAGE_12 §6): a heading's, item's, caption's or quote's
         * from the most specific style's chain, as a \\block's from its subject's. */
        TRY(chain_composition(b, s->paragraph_style, &composition));
        if (composition)
        {
            s->local_composition = litryn_authored_handle_null();
        }
    }
    if (!composition)
    {
        return LITRYN_OK;
    }
    /* Its composition: its style's chain with its own composition options over it, as a
     * \\block's (the nearest element writing any supplies them all). */
    litryn_composition_resolution resolved;
    TRY(litryn_composition_resolve_scope(
        b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
        b->budget, b->request->publishing, b->request->story,
        s->paragraph_style[0] ? s->paragraph_style : NULL, s->local_composition, &resolved));
    if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    s->paragraph_composition = resolved.spec;
    s->paragraph_composition.present = s->paragraph_composition.optimized = true;
    bool present = false;
    bool line = false;
    litryn_authored_handle refused;
    if (litryn_authored_handle_is_valid(s->local_composition))
    {
        TRY(litryn_composition_composer(b->request->source, b->request->source_id,
                                        b->request->authored, b->budget, s->local_composition,
                                        &present, &line, &refused));
    }
    else
    {
        refused = litryn_authored_handle_null();
    }
    if (litryn_authored_handle_is_valid(refused))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, refused,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (present)
    {
        paragraph->specified |= 1u << LITRYN_PUBLISHING_COMPOSER;
        paragraph->line_oriented = line;
    }
    (void)node;
    return LITRYN_OK;
}

/* With `own_id` (a generated element's own `style`, NULL or empty for none) in place of `own`. */
static litryn_result collect_for_id(builder *b, const char *command, unsigned level,
                                    const char *kind, litryn_authored_handle node,
                                    litryn_authored_handle own, const char *own_id,
                                    litryn_publishing_paragraph *paragraph, char *style_id,
                                    bool *text_set)
{
    const bool list_named = b->shape && b->shape->list_style_set;
    const bool named = litryn_authored_handle_is_valid(own) || (own_id && own_id[0]);
    /* Which matched style took each text property and paragraph field; SIZE_MAX if none, and
     * OWN_OPTIONS for the element's own options. */
    size_t text_owner[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    size_t text_candidate[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    for (size_t i = 0; i < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++i)
    {
        text_owner[i] = SIZE_MAX;
    }
    if (b->shape && b->shape->own_count && litryn_authored_handle_is_valid(node))
    {
        TRY(own_text(b, text_owner, text_candidate, text_set));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        if (named || list_named)
        {
            return structure_error(b, own); /* A named style needs the declarations. */
        }
        return own_paragraph(b, node, paragraph);
    }
    /* matched[0] is the element's own `style:` when it has one (step 2), and an item's list's
     * follows it: each hides every `for:` style per property and never ties with one. */
    size_t matched[LITRYN_PUBLISHING_STYLE_DEPTH + 2];
    const size_t first = (size_t)named + (size_t)list_named;
    size_t count = 0;
    if (litryn_publishing_for_styles(b->request->publishing, command, level, kind, matched + first,
                                     LITRYN_PUBLISHING_STYLE_DEPTH, &count) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    if (count > LITRYN_PUBLISHING_STYLE_DEPTH)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    for (size_t n = 0; n < first; ++n)
    {
        /* The element's own `style:`, then an item's list's. */
        const bool list = n == 1 || !named;
        const litryn_authored_handle written = list ? b->shape->list_style : own;
        char id[LITRYN_PUBLISHING_ID_BYTES] = {0};
        if (litryn_authored_handle_is_valid(written))
        {
            TRY(style_reference(b, written, id));
        }
        else if (own_id && strlen(own_id) < sizeof(id))
        {
            memcpy(id, own_id, strlen(own_id) + 1);
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, id))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            /* Not a declared style: located at the name, as for \format(name). */
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, written,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        matched[n] = at;
        count += 1;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           count * (count + LITRYN_PUBLISHING_STYLE_DEPTH)));
    size_t field_owner[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    size_t box_owner[LITRYN_PUBLISHING_BOX_PROPERTIES];
    for (size_t i = 0; i < LITRYN_PUBLISHING_BOX_PROPERTIES; ++i)
    {
        box_owner[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        field_owner[i] = SIZE_MAX;
    }
    for (size_t m = 0; m < count; ++m)
    {
        const litryn_publishing_style *style = &view.styles[matched[m]];
        if (m == 0 && style_id)
        {
            memcpy(style_id, style->id, strlen(style->id) + 1);
        }
        const size_t before = b->candidates.length;
        litryn_publishing_paragraph declared = {0};
        TRY(collect_named_id(b, style->id, node, paragraph ? &declared : NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        candidate *items = b->candidates.data;
        size_t kept = before;
        for (size_t c = before; c < b->candidates.length; ++c)
        {
            const size_t property = items[c].property;
            const size_t owner = text_owner[property];
            if (owner == OWN_OPTIONS)
            {
                continue; /* Written on the element itself. */
            }
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue; /* Its own, a more specific, nearer or refining style set it. */
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  (litryn_typography_property)property);
                }
                /* This style refines the earlier one: its value replaces the earlier's. */
                items[text_candidate[property]] = items[c];
                text_owner[property] = m;
                continue;
            }
            text_owner[property] = m;
            text_candidate[property] = kept;
            if (text_set)
            {
                text_set[property] = true;
            }
            items[kept++] = items[c];
        }
        b->candidates.length = kept;
        const unsigned chain_box = paragraph && b->shape ? b->chain_box_set : 0;
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (!(chain_box & (1u << k)))
            {
                continue;
            }
            const size_t owner = box_owner[k];
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue;
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            box_owner[k] = m;
            b->shape->box[k] = b->chain_box[k];
            b->shape->box_set |= 1u << k;
        }
        for (unsigned field = 0; paragraph && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
        {
            if (!(declared.specified & (1u << field)))
            {
                continue;
            }
            const size_t owner = field_owner[field];
            if (owner != SIZE_MAX)
            {
                const litryn_publishing_style *earlier = &view.styles[matched[owner]];
                if (owner < first || earlier->specificity != style->specificity ||
                    !same_origin(earlier, style) || derives_from(&view, matched[owner], matched[m]))
                {
                    continue;
                }
                if (!derives_from(&view, matched[m], matched[owner]))
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
            }
            field_owner[field] = m;
            paragraph_field(paragraph, &declared, field);
        }
    }
    return own_paragraph(b, node, paragraph);
}

static litryn_result collect_for(builder *b, const char *command, unsigned level, const char *kind,
                                 litryn_authored_handle node, litryn_authored_handle own,
                                 litryn_publishing_paragraph *paragraph, char *style_id,
                                 bool *text_set)
{
    return collect_for_id(b, command, level, kind, node, own, NULL, paragraph, style_id, text_set);
}

/* A heading's styles (LANGUAGE_12 §6): its `for: \\heading` styles, most specific first; the
 * native heading look (bold, a size factor, keep-with-next) fills, per property, only what they
 * leave unset, as a built-in style below every declared one. */
static litryn_result heading_styles(builder *b, litryn_authored_handle node, shape *out)
{
    litryn_publishing_paragraph declared = {0};
    TRY(collect_for(b, "heading", out->heading_level, "", node, out->own_style, &declared,
                    out->paragraph_style, out->heading_set));
    const unsigned keep = 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
    if (!(declared.specified & keep))
    {
        declared.keep_with_next = true;
        declared.specified |= keep;
    }
    out->paragraph_defaults = declared;
    out->heading_default = true;
    return LITRYN_OK;
}

static litryn_result collect_named(builder *b, litryn_authored_handle binding,
                                   litryn_publishing_paragraph *paragraph,
                                   litryn_composition_spec *composition, char *style_id)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, binding, &n));
    /* The style is the scope's subject: a positional argument holding one value. */
    if ((n.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT && n.kind != LITRYN_AUTHORED_BINDING) ||
        own_issue(n) || n.entry_count != 1 || n.child_count || n.reference_count ||
        !b->request->publishing)
    {
        return structure_error(b, binding);
    }
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(b->request->authored, binding, 0, &value));
    TRY(litryn_authored_result_node(b->request->authored, value.target, &n));
    if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(n))
    {
        return structure_error(b, binding);
    }
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        /* The subject names a style. */
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    char id[LITRYN_PUBLISHING_ID_BYTES] = {0};
    bool fits = false;
    TRY(qualified_name(b, value.target, id, sizeof(id), &fits));
    if (!fits)
    {
        return structure_error(b, value.target);
    }
    if (style_id)
    {
        memcpy(style_id, id, strlen(id) + 1);
    }
    TRY(collect_named_id(b, id, value.target, paragraph));
    if (paragraph && b->shape && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* The scope's style sets its box where its own options do not. */
        for (size_t k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if (b->chain_box_set & (1u << k))
            {
                b->shape->box[k] = b->chain_box[k];
                b->shape->box_set |= 1u << k;
            }
        }
    }
    if (composition)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_composition_resolve_scope(b->result->allocator, b->request->source,
                                             b->request->source_id, b->request->authored, b->budget,
                                             b->request->publishing, b->request->story, id,
                                             litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *composition = resolved.spec;
        composition->present = composition->optimized = true;
    }
    return LITRYN_OK;
}

/* The document's style, the root of text inheritance (amendment 12): its chain's text
 * properties are the document defaults, a library's included. */
static bool root_style(builder *b, litryn_authored_handle child);

static litryn_result collect_defaults(builder *b)
{
    if (litryn_authored_handle_equal(b->style_value, litryn_authored_handle_null()))
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (b->request->publishing)
    {
        if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
            view.document_style == SIZE_MAX)
        {
            return structure_error(b, b->style_value);
        }
        return collect_named_id_as(b, view.styles[view.document_style].id, b->style_value, NULL,
                                   LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION);
    }
    /* Without a graph: this source's own chain, leaf first, its text-class options only. */
    const litryn_document_config config = {.style_value = b->style_value};
    litryn_authored_handle chain[LITRYN_PUBLISHING_STYLE_DEPTH];
    size_t count = 0;
    TRY(litryn_document_style_local_chain(b->request->source, b->request->source_id,
                                          b->request->authored, &config, b->budget, chain, &count));
    if (!count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, b->style_value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* A nearer style's property hides a base's; one style repeating a name stays ambiguous. */
    bool selected[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
    for (size_t k = 0; k < count; ++k)
    {
        bool own[LITRYN_TYPOGRAPHY_PROPERTY_COUNT] = {false};
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(b->request->authored, chain[k], &n));
        for (size_t j = 0; j < n.entry_count; ++j)
        {
            litryn_authored_entry entry;
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_entry(b->request->authored, chain[k], j, &entry));
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
            char key[24] = {0};
            bool fits = false;
            if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                binding.kind == LITRYN_AUTHORED_BINDING)
            {
                TRY(name(b, entry.target, key, sizeof(key), &fits));
            }
            if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                binding.kind != LITRYN_AUTHORED_BINDING)
            {
                continue; /* The style's subject. */
            }
            const litryn_property_class kind =
                fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                     : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_UNKNOWN &&
                (!fits || (strcmp(key, "base") && strcmp(key, "for"))))
            {
                /* No property at all: refused here as the graph refuses it. */
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind != LITRYN_PROPERTY_TEXT)
            {
                continue;
            }
            TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                 LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION));
            candidate *items = b->candidates.data;
            const size_t property = items[b->candidates.length - 1].property;
            if (selected[property])
            {
                --b->candidates.length;
            }
            own[property] = true;
        }
        for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
        {
            selected[p] = selected[p] || own[p];
        }
    }
    return LITRYN_OK;
}

/* The native heading look for levels 1-6, shared by authored \\heading and generated heading
 * Content: bold and an exact size factor of the inherited size, each where the heading's styles
 * leave it unset, and keep-with-next. */
static const litryn_u64 heading_numerators[] = {2, 3, 5, 9, 1, 1};
static const litryn_u64 heading_denominators[] = {1, 2, 4, 8, 1, 1};

static litryn_result heading_defaults(builder *b, unsigned level, size_t parent,
                                      litryn_authored_handle supplier, const bool *set)
{
    if (level < 1 || level > 6 || parent >= b->result->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typography_context *p = b->result->contexts.data;
    const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = p[parent].values.font_size};
    litryn_quantity factor;
    litryn_quantity scaled;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(heading_numerators[level - 1], heading_denominators[level - 1],
                               false, &outcome, &factor));
    TRY(litryn_quantity_binary(size, factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &scaled));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, supplier, LITRYN_TYPOGRAPHY_FONT_SIZE);
    }
    candidate *c;
    if (!set[LITRYN_TYPOGRAPHY_FONT_WEIGHT])
    {
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_FONT_WEIGHT, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
                             supplier, supplier));
        c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed =
            (litryn_content_property){.kind = LITRYN_PRESENTATION_STRONG, .as.boolean = true};
    }
    if (!set[LITRYN_TYPOGRAPHY_FONT_SIZE])
    {
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_FONT_SIZE, LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION,
                             supplier, supplier));
        c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = (litryn_content_property){.kind = LITRYN_PRESENTATION_SIZE, .as.size = scaled};
    }
    return LITRYN_OK;
}

static litryn_result generated_text(shape *out, const char *a, const char *b)
{
    const int n = snprintf(out->generated, sizeof(out->generated), "%s%s", a, b);
    if (n < 0 || (size_t)n >= sizeof(out->generated))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    out->generated_length = (size_t)n;
    return LITRYN_OK;
}

/* `numbering:` (LANGUAGE_12 §8): a style's name, `none`, or a format string; `start:` a whole
 * number from 1. Anything else is refused at the value. */
static litryn_result counter_value(builder *b, litryn_authored_handle value, bool start)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    bool valid = false;
    if (start && v.kind == LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, value, &q));
        valid = q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_SCALAR &&
                !q.value.as.scalar.negative && q.value.as.scalar.denominator == 1 &&
                q.value.as.scalar.numerator >= 1 && q.value.as.scalar.numerator <= 99999;
    }
    else if (!start && v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, value, &sentinel));
        valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    }
    else if (!start &&
             (v.kind == LITRYN_AUTHORED_SYMBOL || v.kind == LITRYN_AUTHORED_STRING_LITERAL))
    {
        litryn_semantic_numbering n;
        char text[LITRYN_SEMANTIC_FORMAT_BYTES + 1] = {0};
        bool fits = false;
        if (v.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(name(b, value, text, sizeof(text), &fits));
        }
        else
        {
            litryn_vector bytes = {0};
            TRY(litryn_vector_init(&bytes, b->result->allocator, 1, 1));
            size_t read = 0;
            litryn_result r = litryn_authored_decode_string(
                b->request->source, b->request->source_id, b->request->authored, value, b->budget,
                &bytes, &read, &fits);
            fits = fits && bytes.length < sizeof(text);
            if (r == LITRYN_OK && fits)
            {
                memcpy(text, bytes.data, bytes.length);
            }
            litryn_vector_destroy(&bytes);
            TRY(r);
        }
        valid = fits && litryn_semantic_numbering_read(
                            text, strlen(text), v.kind == LITRYN_AUTHORED_STRING_LITERAL, &n);
    }
    return valid ? LITRYN_OK
                 : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* \\heading(id, level: 1..6, numbering:, start:){inline}, the id its subject. Level, id and
 * numbering are semantics; appearance is the heading-N paragraph style or the
 * native role defaults, never a local property. */
static litryn_result collect_heading(builder *b, litryn_authored_handle node, shape *out)
{
    const litryn_authored_node_info info = out->info;
    char spelling[16] = {0};
    bool fits = false;
    TRY(name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, "heading") != 0)
    {
        return structure_error(b, node);
    }
    out->style = out->paragraph = true;
    out->own_classes = OWN_ALL;
    bool seen[6] = {false};
    size_t arguments = 0;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, node);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        /* The id is the subject: `\\heading(method, level: 2){…}`. */
        const bool positional = entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                                arguments == 0;
        ++arguments;
        if ((entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
             argument.kind != LITRYN_AUTHORED_BINDING) &&
            !positional)
        {
            return structure_error(b, entry.target);
        }
        if (own_issue(argument) || argument.entry_count != 1)
        {
            return structure_error(b, entry.target);
        }
        char key[32] = {0};
        bool key_fits = false;
        if (!positional)
        {
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
        }
        const size_t field = positional                  ? 1
                             : !key_fits                 ? 6
                             : !strcmp(key, "level")     ? 0
                             : !strcmp(key, "numbering") ? 2
                             : !strcmp(key, "style")     ? 3
                             : !strcmp(key, "contents")  ? 4
                             : !strcmp(key, "start")     ? 5
                                                         : 6;
        if (field == 6 && key_fits && own_property(out, node, key))
        {
            continue; /* A property written on the heading (collect_for_id reads it). */
        }
        if (field == 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (seen[field])
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        seen[field] = true;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, value.target, &v));
        if (field == 2 || field == 5)
        {
            if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || own_issue(v))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(counter_value(b, value.target, field == 5));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            continue;
        }
        const litryn_authored_kind expected = field == 0   ? LITRYN_AUTHORED_NUMBER_LITERAL
                                              : field == 4 ? LITRYN_AUTHORED_BOOLEAN_LITERAL
                                                           : LITRYN_AUTHORED_SYMBOL;
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || v.kind != expected || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (field == 0)
        {
            litryn_quantity_evaluation q;
            TRY(evaluate_named(b, value.target, &q));
            if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
                q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
                q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->heading_level = (unsigned)q.value.as.scalar.numerator;
        }
        if (field == 3)
        {
            out->own_style = value.target;
        }
    }
    if (!out->heading_level)
    {
        out->heading_level = 1; /* LANGUAGE_12 §3: the level defaults to 1. */
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body) || body.child_count == 0)
    {
        return structure_error(b, out->body);
    }
    /* One inline paragraph: a blank-line separator splits it and refuses. */
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
            (child_info.kind == LITRYN_AUTHORED_PARAGRAPH && body.child_count != 1))
        {
            return structure_error(b, child);
        }
    }
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        if (entry && entry->number[0])
        {
            TRY(generated_text(out, entry->number, " "));
        }
    }
    return heading_styles(b, node, out);
}

/* The single binding value of `key`, or null. Unknown keys refuse: the closed
 * option names are given by the caller as a NULL-terminated list. */
static litryn_result native_options(builder *b, litryn_authored_handle node, shape *out,
                                    const char *const *keys, litryn_authored_handle *values,
                                    bool body)
{
    const litryn_authored_node_info info = out->info;
    size_t count = 0;
    /* `id`, `to`, `of` and `file` are subjects (LANGUAGE_12 §2): the first argument gives one
     * without its name, as in `\\figure(wall, …)`, `\\link(method)`, `\\contents(\\heading)`
     * and `\\image("wall.png", …)`, and its name is no option. */
    size_t subject = SIZE_MAX;
    while (keys[count])
    {
        if (!strcmp(keys[count], "id") || !strcmp(keys[count], "to") ||
            !strcmp(keys[count], "of") || !strcmp(keys[count], "file"))
        {
            subject = count;
        }
        values[count++] = litryn_authored_handle_null();
    }
    size_t arguments = 0;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (!body || out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, entry.target);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        const bool positional = entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                                arguments == 0 && subject != SIZE_MAX;
        ++arguments;
        if ((entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
             argument.kind != LITRYN_AUTHORED_BINDING) &&
            !positional)
        {
            return structure_error(b, entry.target);
        }
        if (own_issue(argument) || argument.entry_count != 1)
        {
            return structure_error(b, entry.target);
        }
        char key[32] = {0};
        bool fits = false;
        size_t field = subject;
        if (!positional)
        {
            TRY(name(b, entry.target, key, sizeof(key), &fits));
            field = 0;
            while (field < count && (!fits || field == subject || strcmp(key, keys[field])))
            {
                ++field;
            }
        }
        if (field == count && fits && own_property(out, node, key))
        {
            continue; /* A property written on the element (collect_for_id reads it). */
        }
        if (field == count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (litryn_authored_handle_is_valid(values[field]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE)
        {
            return structure_error(b, entry.target);
        }
        values[field] = value.target;
    }
    if (body && out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    if (body)
    {
        litryn_authored_node_info content;
        TRY(litryn_authored_result_node(b->request->authored, out->body, &content));
        if (content.kind != LITRYN_AUTHORED_CONTENT || content.entry_count != 0 ||
            content.reference_count != 0 || own_issue(content))
        {
            return structure_error(b, out->body);
        }
    }
    return LITRYN_OK;
}

static litryn_result value_kind(builder *b, litryn_authored_handle value,
                                litryn_authored_kind expected)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    if (v.kind != expected || own_issue(v))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

static litryn_result value_symbol(builder *b, litryn_authored_handle value,
                                  char id[LITRYN_SEMANTIC_LABEL_BYTES])
{
    TRY(value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool fits = false;
    TRY(qualified_name(b, value, id, LITRYN_SEMANTIC_LABEL_BYTES, &fits));
    return fits ? LITRYN_OK
                : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                         LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* \\underline{…} and \\color(value){…}: short forms of \\format(underline: true) and
 * \\format(color: value) (LANGUAGE_12 §2), one property each and no options. */
static litryn_result collect_short_format(builder *b, litryn_authored_handle node, shape *out,
                                          bool color)
{
    const litryn_authored_node_info info = out->info;
    out->style = true;
    litryn_authored_handle subject = litryn_authored_handle_null();
    litryn_authored_handle argument = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
            {
                return structure_error(b, node);
            }
            out->body_entry = i;
            out->body = entry.target;
            continue;
        }
        litryn_authored_node_info a;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &a));
        if (!color || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            a.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
            litryn_authored_handle_is_valid(subject) || a.entry_count != 1 || own_issue(a))
        {
            /* A named option, or a second value: these take only their one property. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
        subject = value.target;
        argument = entry.target;
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE ||
        (color && !litryn_authored_handle_is_valid(subject)))
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    if (color)
    {
        /* Resolved as a written `color:` value is, with this call as its supplier. */
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_TEXT_COLOR, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION,
                             argument, subject));
    }
    else
    {
        TRY(append_candidate(b, LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
                             LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION, node, node));
        candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed =
            (litryn_content_property){.kind = LITRYN_PRESENTATION_UNDERLINE, .as.boolean = true};
    }
    return LITRYN_OK;
}

/* \\nobreak{…} (LANGUAGE_12 §11): its text stays on one line, and `\\nobreak{10 mm}` is how a
 * non-breaking space is written. It takes no options; its spaces still stretch. */
static litryn_result collect_nobreak(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    out->style = true;
    out->nobreak = true;
    return LITRYN_OK;
}

/* \\quote{…} (LANGUAGE_12 §4): a block quotation, a paragraph scope whose paragraphs take its
 * `for: \\quote` styles and own `style:`. Like a list item it nests block scopes and indents by
 * a step, 0.25in unless a style sets `start-indent`; in PDF it is a BlockQuote. */
static litryn_result collect_quote(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
    {
        return structure_error(b, node);
    }
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
        body.reference_count != 0 || own_issue(body))
    {
        return structure_error(b, out->body);
    }
    out->style = out->paragraph = out->list_item = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
    return collect_for(b, "quote", 0, "", node, out->own_style, &out->paragraph_defaults,
                       out->paragraph_style, NULL);
}

/* One of a closed set of words, `numbered` or `title`: never qualified by a library, since it
 * names no declaration. */
static litryn_result value_word(builder *b, litryn_authored_handle value,
                                char word[LITRYN_SEMANTIC_LABEL_BYTES])
{
    TRY(value_kind(b, value, LITRYN_AUTHORED_SYMBOL));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool fits = false;
    TRY(name(b, value, word, LITRYN_SEMANTIC_LABEL_BYTES, &fits));
    return fits ? LITRYN_OK
                : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                         LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* What `\\ref(show:)` asks of its target (LANGUAGE_12 §8). */
typedef enum reference_show
{
    SHOW_LABEL,  /* The formatted label, "Figure 2.1"; the default. */
    SHOW_NUMBER, /* Only its number, "2.1". */
    SHOW_TITLE,
    SHOW_PAGE /* The label of the page its target was set on (LANGUAGE_12 §12). */
} reference_show;

/* What a reference reads of its target: its label, its number or its title. A target with no
 * number shows its title. */
static litryn_result entry_text(const litryn_semantic_entry *target, reference_show show,
                                shape *out)
{
    if (show != SHOW_TITLE && target->number[0])
    {
        if (show == SHOW_LABEL)
        {
            return generated_text(out, "", target->number); /* "1.2", "Figure 3". */
        }
        const size_t start = target->number_start;
        const size_t end = target->number_end;
        if (start > end || end >= sizeof(target->number) || end - start >= sizeof(out->generated))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (end > start)
        {
            memcpy(out->generated, target->number + start, end - start);
        }
        out->generated_length = end - start;
        return LITRYN_OK;
    }
    out->generated_title = true;
    return generated_text(out, "", target->title);
}

/* What a reference to label reads. A missing target stays visible as generated text, reported by
 * preflight. */
static litryn_result reference_text(builder *b, const char *label, reference_show show, shape *out)
{
    const litryn_semantic_entry *target = litryn_semantic_find_label(index_of(b), label);
    if (!target)
    {
        const int n = snprintf(out->generated, sizeof(out->generated), "[missing: %s]", label);
        out->generated_length = n < 0 ? 0 : (size_t)n;
        return LITRYN_OK;
    }
    return entry_text(target, show, out);
}

/* The heading kind a running head reads: `\\heading`, any level, or `\\heading(level: k)`. Zero
 * in *level for any; a refusal at the value otherwise. */
static litryn_result heading_kind(builder *b, litryn_authored_handle value, unsigned *level)
{
    *level = 0;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, value, &info));
    char command[16] = {0};
    bool fits = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(info))
    {
        TRY(name(b, value, command, sizeof(command), &fits));
    }
    if (!fits || strcmp(command, "heading"))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, value, i, &entry));
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        char key[8] = {0};
        bool key_fits = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            argument.kind == LITRYN_AUTHORED_BINDING && argument.entry_count == 1 &&
            !own_issue(argument))
        {
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
        }
        if (!key_fits || strcmp(key, "level") || *level)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry level_value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &level_value));
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, level_value.target, &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, level_value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *level = (unsigned)q.value.as.scalar.numerator;
    }
    return LITRYN_OK;
}

/* \\ref(\\heading(level: k), show:, which:, from:) (LANGUAGE_12 §8): a running head, the heading
 * of that kind current on the page of the repeated text that holds it. `which: first | last` is
 * the first or last such heading on the page; without it, or with none on the page, the last one
 * on an earlier page. `from:` names the text owner whose headings are read (a paginate or story);
 * by default the paginate whose page it is (a page written in a paginate's text is that
 * paginate's), and on any other designed page every text owner, in reading order. No heading
 * qualifying shows nothing. Admitted in repeated text only, which is composed after the text
 * owners and cannot change their layout; in a text owner it would make pagination depend on its
 * own result, so it is refused there, at the heading kind, until page references settle. */
static litryn_result running_head(builder *b, const litryn_authored_handle *values,
                                  reference_show show, shape *out)
{
    unsigned level = 0;
    TRY(heading_kind(b, values[0], &level));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    unsigned which = 0; /* 1 first, 2 last. */
    if (litryn_authored_handle_is_valid(values[2]))
    {
        char word[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_word(b, values[2], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        which = !strcmp(word, "first") ? 1u : !strcmp(word, "last") ? 2u : 0u;
        if (!which)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[2],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    if (b->request->story >= view.story_count || !view.stories[b->request->story].instance ||
        !b->request->placements)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const size_t instance = view.stories[b->request->story].instance - 1;
    const size_t page = instance < view.instance_count ? view.instances[instance].page : SIZE_MAX;
    if (page >= view.page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t owner = SIZE_MAX; /* Every text owner. */
    if (litryn_authored_handle_is_valid(values[3]))
    {
        char id[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[3], id));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        for (size_t i = 0; i < view.source_story_count && owner == SIZE_MAX; ++i)
        {
            owner = !view.stories[i].own && !strcmp(view.stories[i].id, id) ? i : SIZE_MAX;
        }
        for (size_t i = 0; i < view.sequence_count && owner == SIZE_MAX; ++i)
        {
            owner = !strcmp(view.sequences[i].id, id) ? view.sequences[i].story : SIZE_MAX;
        }
        if (owner == SIZE_MAX)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        const litryn_publishing_page *p = &view.pages[page];
        const size_t sequence = p->sequence != SIZE_MAX ? p->sequence
                                : p->inserted           ? p->inserted - 1
                                                        : SIZE_MAX;
        owner = sequence < view.sequence_count ? view.sequences[sequence].story : SIZE_MAX;
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entries = index->entries.data;
    const litryn_semantic_placement *placed = b->request->placements->items;
    size_t first = SIZE_MAX, last = SIZE_MAX, before = SIZE_MAX;
    for (size_t k = 0; k < b->request->placements->count; ++k)
    {
        if (placed[k].entry >= index->entries.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_semantic_entry *e = &entries[placed[k].entry];
        if (e->kind != LITRYN_SEMANTIC_HEADING || (level && e->level != level) ||
            (owner != SIZE_MAX && e->story != owner))
        {
            continue;
        }
        if (placed[k].page == page)
        {
            first = first == SIZE_MAX ? k : first;
            last = k;
        }
        else if (placed[k].page < page)
        {
            before = k;
        }
    }
    size_t chosen = which == 1 ? first : which == 2 ? last : SIZE_MAX;
    chosen = chosen == SIZE_MAX ? before : chosen;
    out->leaf = true;
    out->generated_length = 0;
    return chosen == SIZE_MAX ? LITRYN_OK : entry_text(&entries[placed[chosen].entry], show, out);
}

static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out);

/* \\ref(id, show: page) (LANGUAGE_12 §12): the label of the page its target was set on, as the
 * last settle pass placed it (the fixed assumption on the first), recorded with the reference's
 * origin so composition can repeat until every value read is where its target was set. A target
 * set on no page (overset, or in no frame) shows `?`. */
static litryn_result page_reference(builder *b, litryn_authored_handle node, const char *label,
                                    shape *out)
{
    if (!litryn_semantic_find_label(index_of(b), label))
    {
        return reference_text(b, label, SHOW_PAGE, out); /* `[missing: id]`, reads no page. */
    }
    return page_read(b, node, label, out);
}

/* The page value under key, recorded with the reading node's origin (LANGUAGE_12 §12). A key
 * set on no page shows `?`. */
static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out)
{
    litryn_authored_origin origin;
    TRY(litryn_authored_result_origin(b->request->authored, node, 0, &origin));
    const char *page;
    TRY(litryn_semantic_page_read(b->request->pages, label, origin, &page));
    return generated_text(out, "", page[0] ? page : "?");
}

/* \\ref(id, show: label|number|title), the target its subject: resolved before layout from the
 * semantic index. A missing target stays visible as generated text, reported by preflight. With a
 * heading kind as its subject it is a running head (running_head). */
static litryn_result reference_shape(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"to", "show", "which", "from", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]) || !b->request->publishing)
    {
        return structure_error(b, node);
    }
    reference_show show = SHOW_LABEL;
    if (litryn_authored_handle_is_valid(values[1]))
    {
        char word[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_word(b, values[1], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        if (!strcmp(word, "title"))
        {
            show = SHOW_TITLE;
        }
        else if (!strcmp(word, "number"))
        {
            show = SHOW_NUMBER;
        }
        else if (!strcmp(word, "page"))
        {
            show = SHOW_PAGE;
        }
        else if (strcmp(word, "label"))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    if (target.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        if (show == SHOW_PAGE)
        {
            /* A heading kind is read on a page; it has no page of its own to show. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        return running_head(b, values, show, out);
    }
    for (size_t i = 2; i < 4; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            /* `which:` and `from:` choose among headings of a kind, never an id's one target. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[i],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
    TRY(value_symbol(b, values[0], label));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->leaf = true;
    if (show == SHOW_PAGE)
    {
        return page_reference(b, node, label, out);
    }
    return reference_text(b, label, show, out);
}

/* A title it reads carries its heading's maths, which a prose script does not hold yet: refused
 * at the reference there, as maths written in the script is. */
static litryn_result collect_ref(builder *b, litryn_authored_handle node, shape *out)
{
    TRY(reference_shape(b, node, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || !out->generated_title ||
        !memchr(out->generated, LITRYN_SEMANTIC_MATH_OPEN, out->generated_length))
    {
        return LITRYN_OK;
    }
    for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)b->result->contexts.data)[at];
        if (c->values.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = c->parent;
    }
    return LITRYN_OK;
}

/* \\contents(\\heading, depth: N): generated read-only paragraphs, one per reading-order heading
 * of level 1..N that is not `contents: false`, resolved before layout from the semantic index.
 * The subject says what is listed and defaults to headings; `\\table` lists the reading-order
 * tables instead (depth is a heading's), and figures are not listed yet. Page numbers settle as
 * page references do. */
static litryn_result collect_contents(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"of", "depth", "style", "page-numbers", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, false));
    out->own_style = values[2];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* A selector call with no options: `\\heading`. */
        litryn_authored_node_info of;
        TRY(litryn_authored_result_node(b->request->authored, values[0], &of));
        char command[16] = {0};
        bool fits = false;
        if (of.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(of))
        {
            TRY(name(b, values[0], command, sizeof(command), &fits));
        }
        if (of.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || own_issue(of))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const bool figures = fits && !strcmp(command, "figure");
        if (!fits || (strcmp(command, "heading") && strcmp(command, "table") && !figures) ||
            of.entry_count > (figures ? 1u : 0u))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!strcmp(command, "table"))
        {
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
        }
        if (figures)
        {
            /* `\\contents(\\figure(kind: plate))`: one kind's figures (LANGUAGE_12 §8). */
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
            static const char *const kind_key[] = {"kind", NULL};
            litryn_authored_handle kind[1];
            shape selector = {.info = of, .body_entry = LITRYN_TYPOGRAPHY_NONE};
            TRY(native_options(b, values[0], &selector, kind_key, kind, false));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (litryn_authored_handle_is_valid(kind[0]))
            {
                TRY(value_symbol(b, kind[0], out->contents_kind));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                if (!strcmp(out->contents_kind, "figure"))
                {
                    out->contents_kind[0] = 0;
                }
            }
        }
    }
    if (!out->contents_of)
    {
        out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    }
    out->contents_depth = 6;
    if (litryn_authored_handle_is_valid(values[1]) &&
        out->contents_of != LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS)
    {
        /* Tables and figures have no levels. */
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[1]))
    {
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, values[1], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->contents_depth = (unsigned)q.value.as.scalar.numerator;
    }
    if (litryn_authored_handle_is_valid(values[3]))
    {
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, values[3], &v));
        if (v.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_u32 truth = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, values[3], &truth));
        out->contents_page_numbers = truth != 0;
    }
    out->leaf = out->paragraph = true;
    TRY(collect_for(b, "contents", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    const unsigned stops = 1u << LITRYN_PUBLISHING_TAB_STOPS;
    if (out->contents_page_numbers && !(out->paragraph_defaults.specified & stops))
    {
        /* Each entry's page number ends at the line's end, unless a style places it. */
        out->paragraph_defaults.tab_stop_count = 1;
        out->paragraph_defaults.tab_at_end[0] = true;
        out->paragraph_defaults.tab_align[0] = LITRYN_TAB_ALIGN_END;
        memset(out->paragraph_defaults.tab_leader[0], 0, LITRYN_TAB_LEADER_BYTES);
        out->paragraph_defaults.tab_stops[0] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        out->paragraph_defaults.specified |= stops;
    }
    return LITRYN_OK;
}

/* A note's `mark-style:` (LANGUAGE_12 §8): its own, else the nearest in its `style:` chain, else
 * the most specific `for:` style of its kind setting one; "" when none does. */
static litryn_result mark_style(builder *b, litryn_authored_handle node, litryn_authored_handle own,
                                litryn_authored_handle written, bool footnote,
                                char id[LITRYN_PUBLISHING_ID_BYTES])
{
    id[0] = 0;
    if (litryn_authored_handle_is_valid(written))
    {
        return style_reference(b, written, id);
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    if (litryn_authored_handle_is_valid(own))
    {
        char named[LITRYN_PUBLISHING_ID_BYTES] = {0};
        TRY(style_reference(b, own, named));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.style_count + LITRYN_PUBLISHING_STYLE_DEPTH));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, named))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, own,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        for (size_t depth = 0; at != SIZE_MAX && depth <= LITRYN_PUBLISHING_STYLE_DEPTH; ++depth)
        {
            if (view.styles[at].mark_style[0])
            {
                memcpy(id, view.styles[at].mark_style, LITRYN_PUBLISHING_ID_BYTES);
                return LITRYN_OK;
            }
            at = view.styles[at].base;
        }
    }
    size_t matched[LITRYN_PUBLISHING_STYLE_DEPTH];
    size_t count = 0;
    if (litryn_publishing_for_styles(b->request->publishing, footnote ? "footnote" : "endnote", 0,
                                     "", matched, LITRYN_PUBLISHING_STYLE_DEPTH,
                                     &count) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    for (size_t m = 0; m < count && m < LITRYN_PUBLISHING_STYLE_DEPTH; ++m)
    {
        if (view.styles[matched[m]].mark_style[0])
        {
            memcpy(id, view.styles[matched[m]].mark_style, LITRYN_PUBLISHING_ID_BYTES);
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* \\footnote{…} and \\endnote{…} (LANGUAGE_12 §8). Where written: its mark, the note's label as
 * generated read-only text in the surrounding text's style with `mark-style:` over it; its body is
 * set elsewhere. Where \\endnotes collects an endnote (note_collected): an item, a paragraph scope
 * of `for: \\endnote` styles and its own `style:`, its label the hanging marker. */
static litryn_result collect_note(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "numbering", "start", "mark-style", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, true));
    for (size_t i = 1; i < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(counter_value(b, values[i], i == 2));
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    const litryn_semantic_index *index = b->request->publishing ? index_of(b) : NULL;
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (!entry || entry->kind != LITRYN_SEMANTIC_NOTE)
    {
        return structure_error(b, node);
    }
    const bool footnote = entry->level == 1;
    if (b->note_collected)
    {
        /* An endnote's body where \\endnotes stands, an item of its list; a footnote's at the
         * end of its text, which layout sets at the foot of its reference's column. */
        memcpy(out->marker, entry->number, sizeof(out->marker));
        out->style = out->paragraph = out->list_item = true;
        out->semantic =
            footnote ? LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE : LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        return collect_for(b, footnote ? "footnote" : "endnote", 0, "", node, out->own_style,
                           &out->paragraph_defaults, out->paragraph_style, NULL);
    }
    char mark[LITRYN_PUBLISHING_ID_BYTES];
    TRY(mark_style(b, node, values[0], values[3], footnote, mark));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (mark[0])
    {
        TRY(collect_named_id(b, mark, litryn_authored_handle_is_valid(values[3]) ? values[3] : node,
                             NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->leaf = true;
    if (!footnote)
    {
        return entry->number[0] ? generated_text(out, entry->number, "") : LITRYN_OK;
    }
    /* A footnote's reference has a place even with no label (`numbering: none`): a word joiner,
     * which shows nothing, stands there for layout to find. */
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    return generated_text(out, entry->number[0] ? entry->number : "\xe2\x81\xa0", "");
}

/* \\endnotes (LANGUAGE_12 §8): where the endnotes of its text written since the last one are set,
 * in order, each an item whose label hangs before its body; the assembly enters them under it. */
static litryn_result collect_endnotes(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    out->list = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
    return LITRYN_OK;
}

/* \\page-number and \\page-count: the label of the field's page, or of the last page. In repeated
 * text, the page it is painted on; in a text owner's own text, settled (page_read). */
/* A \\let string or number written as a command is shown as text (LANGUAGE_12 §12, "Names in
 * use"): `\\edition`, a generated read-only leaf with no options and no body but an empty {}. A
 * value of any other kind written so is refused where it stands. */
static litryn_result collect_shared_text(builder *b, litryn_authored_handle node,
                                         const litryn_authored_construct_info *construct,
                                         shape *out, bool *shown)
{
    *shown = false;
    size_t segments = 0;
    litryn_authored_origin spelled;
    char name[LITRYN_PUBLISHING_ID_BYTES] = {0};
    litryn_publishing_view view;
    if (!construct->has_name)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment_count(b->request->authored, construct->name,
                                                  &segments));
    /* `\\edition`, a library's `\\house.edition` and a record's field `\\card.title`. */
    size_t used = 0;
    for (size_t k = 0; k < segments; ++k)
    {
        TRY(litryn_authored_result_name_segment(b->request->authored, construct->name, k,
                                                &spelled));
        if (used + (k != 0) + spelled.length >= sizeof(name))
        {
            return LITRYN_OK;
        }
        if (k)
        {
            name[used++] = '.';
        }
        TRY(copy_origin(b, spelled, (unsigned char *)name + used));
        used += spelled.length;
    }
    name[used] = 0;
    if (!segments)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = NULL;
    for (size_t i = 0; !v && i < view.value_count + view.field_count; ++i)
    {
        const litryn_publishing_value *at =
            i < view.value_count ? &view.values[i] : &view.fields[i - view.value_count];
        v = strcmp(at->id, name) ? NULL : at;
    }
    if (!v)
    {
        return LITRYN_OK;
    }
    *shown = true;
    for (size_t i = 0; i < out->info.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info body = {0};
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(litryn_authored_result_node(b->request->authored, e.target, &body));
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT || body.child_count != 0)
        {
            return structure_error(b, node);
        }
    }
    char text[LITRYN_PUBLISHING_STRING_BYTES];
    int n = -1;
    if (v->kind == LITRYN_PUBLISHING_VALUE_STRING)
    {
        n = snprintf(text, sizeof(text), "%s", v->string);
    }
    else if (v->kind == LITRYN_PUBLISHING_VALUE_QUANTITY && v->value.kind == LITRYN_QUANTITY_SCALAR)
    {
        n = litryn_publishing_value_spell(&v->value, text, sizeof(text));
    }
    if (n < 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if ((size_t)n >= sizeof(out->generated))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    memcpy(out->generated, text, (size_t)n);
    out->generated_length = (size_t)n;
    return LITRYN_OK;
}

static litryn_result collect_page_number(builder *b, litryn_authored_handle node, bool count,
                                         shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_publishing_story *story = &view.stories[b->request->story];
    if (!story->instance)
    {
        /* In a text owner's own text the value can move the text it stands in, so it settles
         * like a page reference (LANGUAGE_12 §12): the last page's label, or the page of this
         * field's line, named by its place in its owner's declaration. Without a page table
         * (no publication composes it) there is nothing to settle against. */
        if (!b->request->pages)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->leaf = true;
        if (count)
        {
            return page_read(b, node, LITRYN_SEMANTIC_PAGE_COUNT, out);
        }
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(b->request->authored, node, 0, &at));
        char key[LITRYN_SEMANTIC_PAGE_KEY_BYTES];
        const int n =
            snprintf(key, sizeof(key), "@%zu:%s", at.start - story->declaration.start, story->id);
        if (n < 0 || (size_t)n >= sizeof(key) || at.start < story->declaration.start)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        return page_read(b, node, key, out);
    }
    out->leaf = true;
    /* The page's label (LANGUAGE_12 §7): its number in its numbering, prefix included; with
     * \\page-count, the last page's. */
    const size_t page = count ? view.page_count - 1
                              : view.instances[view.stories[b->request->story].instance - 1].page;
    const char *label = page < view.page_count ? view.pages[page].label : "";
    const size_t n = strlen(label);
    if (n >= sizeof(out->generated))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    memcpy(out->generated, label, n);
    out->generated_length = n;
    return LITRYN_OK;
}

/* \\link("scheme:...") or \\link(id), the target its subject, around inline prose; appearance is
 * the declared `link` text style. Targets stay semantic data, not presentation. */
static litryn_result collect_link(builder *b, litryn_authored_handle node, shape *out)
{
    /* The target is the subject: an id, \\link(intro), or an address, \\link("https://…"). */
    static const char *const keys[] = {"to", "style", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_TEXT;
    TRY(native_options(b, node, out, keys, values, true));
    out->own_style = values[1];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    if (target.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        /* An address names its scheme (`https:`, `mailto:`), so a string never reads as an id
         * and Lua's rule, a colon means an address, holds in source too (amendment 11). */
        bool valid = false;
        size_t read = 0;
        litryn_vector address = {0};
        TRY(litryn_vector_init(&address, b->result->allocator, 1, 1));
        litryn_result decoded = litryn_authored_decode_string(
            b->request->source, b->request->source_id, b->request->authored, values[0], b->budget,
            &address, &read, &valid);
        const char *bytes = address.data;
        size_t colon = 0;
        while (decoded == LITRYN_OK && valid && colon < address.length && bytes[colon] != ':')
        {
            ++colon;
        }
        const bool scheme = valid && colon != 0 && colon < address.length;
        litryn_vector_destroy(&address);
        TRY(decoded);
        if (!scheme)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        char label[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[0], label));
    }
    out->style = true;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(collect_for(b, "link", 0, "", node, out->own_style, NULL, NULL, NULL));
    }
    return LITRYN_OK;
}

/* Whether a Text node holds only layout whitespace. */
/* Whether a Text node is layout whitespace only (below). Between a list's items and a figure's
 * parts, as between a table's rows, a space and a line break are alike (LANGUAGE_12 §12,
 * "Paragraphs": where a source line breaks never matters). */
static litryn_result table_blank(builder *b, litryn_authored_handle node, bool *blank);

/* A list body holds only \\item children and layout whitespace. */
static litryn_result only_children(builder *b, litryn_authored_handle body,
                                   litryn_authored_core_form core)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(only_children(b, child, core));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            /* Only layout whitespace may separate the children. */
            bool blank;
            TRY(table_blank(b, child, &blank));
            if (!blank)
            {
                return structure_error(b, child);
            }
            continue;
        }
        litryn_authored_construct_info construct = {0};
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
        }
        if (child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || construct.core_form != core)
        {
            return structure_error(b, child);
        }
    }
    return LITRYN_OK;
}

/* \\list(kind:, start:, numbering:, style:){\\item{...} ...}. Numbering lives in the index; its
 * style and its own property options are its items' (collect_item). */
static litryn_result collect_list(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"kind", "start", "numbering", "style", NULL};
    litryn_authored_handle values[4];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    out->own_count = 0; /* Read by each item. */
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(counter_value(b, values[2], false)); /* Its items' labels (LANGUAGE_12 §8). */
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* `kind:` is `bulleted` (the default) or `numbered`. */
        char kind[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_word(b, values[0], kind));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && strcmp(kind, "bulleted") != 0 &&
            strcmp(kind, "numbered") != 0)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[1]))
    {
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, values[1], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator > 999999)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->list = true;
    return only_children(b, out->body, LITRYN_AUTHORED_CORE_ITEM);
}

/* The list an item stands in: the nearest enclosing context owned by a \\list, else null. */
static litryn_result enclosing_list(builder *b, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    const litryn_typography_context *contexts = b->result->contexts.data;
    size_t at = b->parent;
    for (unsigned steps = 0; steps < 8 && at < b->result->contexts.length; ++steps)
    {
        const litryn_authored_handle owner = contexts[at].owner;
        litryn_authored_node_info info;
        if (contexts[at].identity.domain == LITRYN_FLOW_AUTHORED &&
            litryn_authored_handle_is_valid(owner) &&
            litryn_authored_result_node(b->request->authored, owner, &info) == LITRYN_OK &&
            info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            TRY(litryn_authored_result_construct(b->request->authored, owner, &construct));
            if (construct.core_form == LITRYN_AUTHORED_CORE_LIST)
            {
                *out = owner;
                return LITRYN_OK;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_ITEM)
            {
                return LITRYN_OK;
            }
        }
        if (contexts[at].parent == at)
        {
            break;
        }
        at = contexts[at].parent;
    }
    return LITRYN_OK;
}

/* An item's list's `style:` and own property options, after the item's own (LANGUAGE_12 §6). */
static litryn_result list_options(builder *b, litryn_authored_handle list, shape *out)
{
    litryn_authored_node_info call;
    TRY(litryn_authored_result_node(b->request->authored, list, &call));
    bool properties = false;
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, list, i, &entry));
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &binding));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[32] = {0};
        bool fits = false;
        TRY(name(b, entry.target, key, sizeof(key), &fits));
        if (fits && !strcmp(key, "style") && binding.entry_count == 1)
        {
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
            out->list_style = value.target;
            out->list_style_set = true;
        }
        properties = properties ||
                     (fits && litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                                  LITRYN_PROPERTY_UNKNOWN);
    }
    if (properties)
    {
        out->own_nodes[out->own_count] = list;
        out->own_count += 1;
    }
    return LITRYN_OK;
}

/* \\item(style:){blocks}: one paragraph scope whose generated marker hangs in its indent. */
static litryn_result collect_item(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    litryn_authored_handle list;
    TRY(enclosing_list(b, &list));
    if (litryn_authored_handle_is_valid(list))
    {
        TRY(list_options(b, list, out));
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (!entry)
    {
        return structure_error(b, node);
    }
    memcpy(out->marker, entry->number, sizeof(out->marker));
    memcpy(out->label, entry->number, sizeof(out->label));
    out->labelled = true;
    out->style = out->paragraph = out->list_item = true;
    /* An item takes its list's styles: `for: \\list(kind:, level:)`, level its nesting depth. */
    TRY(collect_for(b, "list", entry->level, entry->numbered ? "numbered" : "bulleted", node,
                    out->own_style, &out->paragraph_defaults, out->paragraph_style, NULL));
    if (!entry->numbered && (out->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_MARKER)))
    {
        /* Its `marker:` (LANGUAGE_12 §6) replaces the bullet; a numbered item keeps its label. */
        memcpy(out->marker, out->paragraph_defaults.marker, sizeof(out->paragraph_defaults.marker));
    }
    return LITRYN_OK;
}

static litryn_result positive_length(builder *b, litryn_authored_handle value,
                                     litryn_quantity_length *out)
{
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.absolute.negative || !q.value.as.length.absolute.numerator ||
        q.value.as.length.em.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = q.value.as.length;
    return LITRYN_OK;
}

/* A figure's picture names a declared artwork, or a file one of the document's \\image
 * pictures names, which the graph has located. */
/* Whether a figure's picture names a known artwork or a located file; a file is then kept as
 * the SHA-256 of its path, in `picture`'s place in the shape. */
static litryn_result figure_target_known(builder *b, const char *id, bool artwork, bool *known,
                                         char out[LITRYN_PUBLISHING_ID_BYTES])
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *known = false;
    for (size_t i = 0; i < view.resource_count && !*known && !artwork; ++i)
    {
        *known = !strcmp(view.resources[i].path, id);
    }
    for (size_t i = 0; i < view.owner_count && !*known && artwork; ++i)
    {
        *known = view.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                 !strcmp(view.owners[i].id, id);
    }
    memset(out, 0, LITRYN_PUBLISHING_ID_BYTES);
    if (!*known)
    {
        return LITRYN_OK;
    }
    if (artwork)
    {
        memcpy(out, id, strlen(id) + 1);
        return LITRYN_OK;
    }
    return litryn_resource_digest((const unsigned char *)id, strlen(id), (unsigned char *)out);
}

/* Whether a construct with no core form is a use of an \\artwork the graph declares,
 * `\\name` or a library's `\\house.name`. */
static litryn_result artwork_use(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    if (construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.has_name ||
        !b->request->publishing)
    {
        return LITRYN_OK;
    }
    char named[LITRYN_PUBLISHING_ID_BYTES];
    bool fits = false;
    TRY(qualified_name(b, node, named, sizeof(named), &fits));
    char kept[LITRYN_PUBLISHING_ID_BYTES];
    if (fits)
    {
        TRY(figure_target_known(b, named, true, out, kept));
    }
    return LITRYN_OK;
}

typedef struct figure_parts
{
    litryn_authored_handle visual, caption;
    bool caption_first;
} figure_parts;

/* A figure's body: one picture and at most one \\caption, in either order, between layout
 * whitespace. Anything else is refused where it stands. */
static litryn_result figure_body(builder *b, litryn_authored_handle body, figure_parts *parts)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(figure_body(b, child, parts));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            bool blank;
            TRY(table_blank(b, child, &blank));
            if (!blank)
            {
                return structure_error(b, child);
            }
            continue;
        }
        litryn_authored_construct_info construct = {0};
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
        }
        /* The picture: a \\group or an \\image, or a use of an artwork written directly. */
        bool use = false;
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(artwork_use(b, child, &use));
        }
        litryn_authored_handle *slot =
            child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION            ? NULL
            : construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL || use ? &parts->visual
            : construct.core_form == LITRYN_AUTHORED_CORE_CAPTION              ? &parts->caption
                                                                               : NULL;
        if (!slot || litryn_authored_handle_is_valid(*slot))
        {
            return structure_error(b, child);
        }
        *slot = child;
        parts->caption_first =
            parts->caption_first || !litryn_authored_handle_is_valid(parts->visual);
    }
    return LITRYN_OK;
}

/* An image's file, its subject String, decoded into `out`; false when it cannot be a path. */
static litryn_result figure_file(builder *b, litryn_authored_handle file, char *out,
                                 size_t capacity, bool *fits)
{
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, b->result->allocator, 1, 1));
    bool valid = false;
    size_t read = 0;
    const litryn_result r = litryn_authored_decode_string(b->request->source, b->request->source_id,
                                                          b->request->authored, file, b->budget,
                                                          &decoded, &read, &valid);
    *fits = r == LITRYN_OK && valid && decoded.length < capacity &&
            (!decoded.length || !memchr(decoded.data, 0, decoded.length));
    if (*fits)
    {
        memcpy(out, decoded.data, decoded.length);
        out[decoded.length] = 0;
    }
    litryn_vector_destroy(&decoded);
    return r;
}

/* The one picture a figure's \\group holds: a declared artwork's name, `\\name`, with no options
 * and no body, or `\\image("file", sha256: "...")`, an image at its natural size that the group
 * fits. */
static litryn_result figure_group_picture(builder *b, litryn_authored_handle body,
                                          litryn_authored_handle *use,
                                          litryn_authored_handle *image)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(figure_group_picture(b, child, use, image));
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_TEXT)
        {
            bool blank;
            TRY(table_blank(b, child, &blank));
            if (!blank)
            {
                return structure_error(b, child);
            }
            continue;
        }
        litryn_authored_construct_info construct = {0};
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
        }
        char spelling[8] = {0};
        bool fits = false;
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(name(b, child, spelling, sizeof(spelling), &fits));
        }
        const bool picture = fits && !strcmp(spelling, "image");
        if (child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
            construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.complete ||
            (!picture && child_info.entry_count) || child_info.child_count ||
            child_info.reference_count || own_issue(child_info) ||
            litryn_authored_handle_is_valid(*use) || litryn_authored_handle_is_valid(*image))
        {
            return structure_error(b, child);
        }
        *(picture ? image : use) = child;
    }
    return LITRYN_OK;
}

static litryn_result table_word(builder *b, litryn_authored_handle value, const char *const *words,
                                unsigned char *out);

enum
{
    ANCHOR_ABOVE = 0,
    ANCHOR_INLINE,
    ANCHOR_TOP,
    ANCHOR_BOTTOM,
    ANCHOR_OUTSIDE,
    ANCHOR_INSIDE
};

static litryn_result anchor_word(builder *b, litryn_authored_handle value, unsigned admits,
                                 unsigned char *anchor);
static litryn_result edge_site(builder *b, litryn_authored_handle node, unsigned char anchor,
                               shape *out);
static litryn_result object_span(builder *b, litryn_authored_handle value, shape *out);

/* A wrap on an object written in text (LANGUAGE_12 §5: "wrap options apply as usual"), at its
 * first wrap option's value: an anchored object's place follows layout, and a wrap around it is
 * not set yet (STATUS "Text wrap"). */
static litryn_result anchored_wrap(builder *b, const litryn_authored_handle values[3])
{
    for (size_t k = 0; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_WRAP, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* A picture's natural size (LANGUAGE_12 §5): an image's from its file, the row the graph located
 * for its path (a PDF's first page and crop box, as a figure paints it); an artwork's from its
 * bounds (litryn_publishing_owner.natural). `*sized` is false when it has none. */
static litryn_result picture_natural(builder *b, const char *picture, bool artwork,
                                     litryn_quantity_length out[2], bool *sized)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *sized = false;
    for (size_t i = 0; i < view.resource_count && !*sized && !artwork; ++i)
    {
        const litryn_publishing_resource *row = &view.resources[i];
        if (row->pdf_page <= 1 && !row->pdf_box && !strcmp(row->path, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = true;
        }
    }
    for (size_t i = 0; i < view.owner_count && !*sized && artwork; ++i)
    {
        const litryn_publishing_owner *row = &view.owners[i];
        if (row->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !strcmp(row->id, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = row->sized;
            if (!row->sized)
            {
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* A figure's picture is a group, whose box is the figure's (LANGUAGE_12 §5):
 * `\\group(width: len, height: len, alt: "...", fit:, content-align:, clip:
 * bounds){\\image("file")}` or `\\group(width: len, height: len, alt: "..."){\\artwork-name}`. The
 * image takes its file and `sha256:` only, and the group fits it as a group fits its children; an
 * artwork is drawn from the box's top left. A group written with neither `width` nor `height`
 * takes its picture's natural size: the image's from its file, the artwork's from its bounds
 * (picture_natural), and then neither fits nor clips. A figure's picture or an anchored visual
 * may also be a bare `\\image("file", width: or height:)`, at its natural size or scaled in
 * proportion, and a figure's a use of an artwork written directly, `\\name(alt:)`, at its
 * natural size. */
static litryn_result collect_figure_visual(builder *b, litryn_authored_handle visual, shape *out,
                                           bool anchored)
{
    char picture[LITRYN_PUBLISHING_PATH_BYTES] = {0};
    shape own = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                 .body = litryn_authored_handle_null(),
                 .local_composition = litryn_authored_handle_null(),
                 .own_style = litryn_authored_handle_null()};
    TRY(litryn_authored_result_node(b->request->authored, visual, &own.info));
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, visual, &construct));
    char spelling[8] = {0};
    bool fits = false;
    /* A figure's picture may be a use of an artwork written directly, `\\name(alt:)`, at its
     * natural size (its figure found it declared). */
    const bool direct = construct.core_form == LITRYN_AUTHORED_CORE_NONE;
    if (!direct)
    {
        TRY(name(b, visual, spelling, sizeof(spelling), &fits));
    }
    /* A bare image (LANGUAGE_12 §5), in text or a figure: its file is its subject, and no body. */
    const bool bare = fits && !strcmp(spelling, "image");
    if (!construct.complete || own.info.child_count || own.info.reference_count ||
        own_issue(own.info) || (!direct && (!fits || (strcmp(spelling, "group") && !bare))))
    {
        return structure_error(b, visual);
    }
    /* An anchored group takes its own `anchor` and `align` too (LANGUAGE_12 §5). A bare image's
     * file and pin stand where a group's fit, content-align and clip do; it has none of those
     * (the empty key matches no option). */
    static const char *const group_keys[] = {"width", "height", "alt",    "fit",   "content-align",
                                             "clip",  NULL,     "anchor", "align", NULL};
    static const char *const anchored_keys[] = {
        "width", "height", "alt",  "fit",      "content-align", "clip", "anchor",
        "align", "span",   "wrap", "wrap-gap", "wrap-side",     NULL};
    static const char *const image_keys[] = {"width",    "height",    "alt",   "file", "sha256",
                                             "",         "anchor",    "align", "span", "wrap",
                                             "wrap-gap", "wrap-side", NULL};
    /* In a figure, which owns its anchor, align, span and wrap: a bare image's file, pin and
     * one length, and a use's alternative text (an instance has no size of its own to set). */
    static const char *const figure_image_keys[] = {"width", "height", "alt",
                                                    "file",  "sha256", NULL};
    static const char *const use_keys[] = {"", "", "alt", NULL};
    /* In text: its alternative text and where it stands (an instance has no box of its own). */
    static const char *const anchored_use_keys[] = {
        "",      "",     "alt",  "",         "",          "",  "anchor",
        "align", "span", "wrap", "wrap-gap", "wrap-side", NULL};
    litryn_authored_handle values[12];
    for (size_t k = 0; k < 12; ++k)
    {
        values[k] = litryn_authored_handle_null();
    }
    /* A use may end in an empty body, `\\name{}`, as the editor ends one that text follows; text
     * for its `\\body` is not shown yet. */
    bool ended = false;
    for (size_t i = 0; direct && i < own.info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, visual, i, &entry));
        ended |= entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
    }
    TRY(native_options(b, visual, &own,
                       direct     ? anchored ? anchored_use_keys : use_keys
                       : bare     ? anchored ? image_keys : figure_image_keys
                       : anchored ? anchored_keys
                                  : group_keys,
                       values, (!bare && !direct) || ended));
    if (ended && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        litryn_authored_node_info content;
        TRY(litryn_authored_result_node(b->request->authored, own.body, &content));
        if (content.child_count)
        {
            return structure_error(b, own.body);
        }
    }
    TRY(anchored_wrap(b, values + 9));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (anchored)
    {
        /* Unwritten, a visual is `inline` (LANGUAGE_12 §5): set in its line. */
        unsigned char anchor = ANCHOR_INLINE;
        if (litryn_authored_handle_is_valid(values[6]))
        {
            TRY(anchor_word(b, values[6],
                            1u << ANCHOR_ABOVE | 1u << ANCHOR_INLINE | 1u << ANCHOR_TOP |
                                1u << ANCHOR_BOTTOM | 1u << ANCHOR_OUTSIDE | 1u << ANCHOR_INSIDE,
                            &anchor));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(edge_site(b, values[6], anchor, out));
        }
        out->inline_object =
            b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && anchor == ANCHOR_INLINE;
        if ((out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)) &&
            litryn_authored_handle_is_valid(values[7]))
        {
            /* `align` places an object on its own lines within its column; one in a line stands
             * where its text puts it, a margin note one gutter from the text. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(values[7]))
        {
            static const char *const aligns[] = {"start", "center", "end", NULL};
            unsigned char align = 0;
            TRY(table_word(b, values[7], aligns, &align));
            out->object_place |= align; /* Beside its edge, if any. */
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(values[8]))
        {
            /* Across columns (LANGUAGE_12 §5): an object on its own lines, not one in its line or a
             * margin note. */
            if (out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[8],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(object_span(b, values[8], out));
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    litryn_authored_handle use = direct ? visual : litryn_authored_handle_null();
    litryn_authored_handle image = bare ? visual : litryn_authored_handle_null();
    if (!bare && !direct)
    {
        TRY(figure_group_picture(b, own.body, &use, &image));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool artwork = litryn_authored_handle_is_valid(use);
    const bool boxed = litryn_authored_handle_is_valid(values[0]);
    if (!artwork && !litryn_authored_handle_is_valid(image))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, visual,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (!bare && boxed != litryn_authored_handle_is_valid(values[1]))
    {
        /* A group's box is both lengths or neither (its picture's natural size). */
        return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_HALF_BOX, values[boxed ? 0 : 1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (bare && boxed && litryn_authored_handle_is_valid(values[1]))
    {
        /* One length scales it; the other follows its proportions. */
        return refuse(b, LITRYN_TYPOGRAPHY_IMAGE_SCALE, values[1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* An artwork is drawn as it is: fitting and clipping are an image's here, and they fit it
     * to the group's box, so they need one. */
    for (size_t k = 3; !bare && k < 6; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]) && (artwork || !boxed))
        {
            return refuse(b,
                          artwork ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_OBJECT_BOX,
                          values[k], LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_handle named = use;
    if (!artwork)
    {
        litryn_authored_handle file[2] = {values[3], values[4]};
        if (!bare)
        {
            static const char *const file_keys[] = {"file", "sha256", NULL};
            shape inner = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                           .body = litryn_authored_handle_null(),
                           .local_composition = litryn_authored_handle_null(),
                           .own_style = litryn_authored_handle_null()};
            TRY(litryn_authored_result_node(b->request->authored, image, &inner.info));
            TRY(native_options(b, image, &inner, file_keys, file, false));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        if (!litryn_authored_handle_is_valid(file[0]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, image,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        named = file[0];
        TRY(value_kind(b, named, LITRYN_AUTHORED_STRING_LITERAL));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(file[1]))
        {
            TRY(value_kind(b, file[1], LITRYN_AUTHORED_STRING_LITERAL));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        fits = false;
        if (artwork)
        {
            TRY(qualified_name(b, named, picture, LITRYN_SEMANTIC_LABEL_BYTES, &fits));
        }
        else
        {
            TRY(figure_file(b, named, picture, sizeof(picture), &fits));
        }
        if (!fits)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, named,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_artwork = artwork;
    }
    for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(positive_length(b, values[k], k ? &out->object_height : &out->object_width));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(value_kind(b, values[2], LITRYN_AUTHORED_STRING_LITERAL));
    }
    /* Fit, content-align (which needs it) and clip: bounds, as a group's. */
    static const char *const fits_named[] = {"contain", "cover", "stretch"};
    static const char *const positions[9] = {"top-left",    "top",    "top-right",
                                             "left",        "center", "right",
                                             "bottom-left", "bottom", "bottom-right"};
    out->object_fit = LITRYN_PUBLISHING_FIT_NONE;
    out->object_align = 4;
    out->object_clip = false;
    const char *const *choices[3] = {fits_named, positions, NULL};
    const size_t choice_count[3] = {3, 9, 0};
    for (size_t k = 3; !bare && k < 6 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (!litryn_authored_handle_is_valid(values[k]))
        {
            continue;
        }
        char chosen[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[k], chosen));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            break;
        }
        size_t at = SIZE_MAX;
        for (size_t c = 0; k < 5 && c < choice_count[k - 3]; ++c)
        {
            at = !strcmp(chosen, choices[k - 3][c]) ? c : at;
        }
        const bool known =
            k == 5 ? !strcmp(chosen, "bounds")
                   : at != SIZE_MAX && (k == 3 || litryn_authored_handle_is_valid(values[3]));
        if (!known)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (k == 3)
        {
            out->object_fit = (unsigned char)(at + 1);
        }
        else if (k == 4)
        {
            out->object_align = (unsigned char)at;
        }
        else
        {
            out->object_clip = true;
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool known = false;
    TRY(figure_target_known(b, picture, artwork, &known, out->object_resource));
    if (!known)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, named,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (boxed && !bare)
    {
        return LITRYN_OK;
    }
    /* Its picture's natural size, or a bare image's scaled by the one length it writes. */
    litryn_quantity_length natural[2];
    bool sized = false;
    TRY(picture_natural(b, picture, artwork, natural, &sized));
    if (!sized)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_EXTENT, visual, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_quantity_length written[2] = {out->object_width, out->object_height};
    out->object_width = natural[0];
    out->object_height = natural[1];
    if (bare)
    {
        const bool high = litryn_authored_handle_is_valid(values[1]);
        if (boxed || high)
        {
            litryn_publishing_image scaled = {.specified =
                                                  boxed ? LITRYN_PUBLISHING_IMAGE_WIDTH_SET
                                                        : LITRYN_PUBLISHING_IMAGE_HEIGHT_SET};
            scaled.lengths[2] = written[0];
            scaled.lengths[3] = written[1];
            litryn_publishing_resource file = {0};
            file.natural[0] = natural[0];
            file.natural[1] = natural[1];
            litryn_quantity_length size[2];
            const litryn_result r = litryn_publishing_image_size(&scaled, &file, size);
            if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_OVERFLOW)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, values[boxed ? 0 : 1],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(r);
            out->object_width = size[0];
            out->object_height = size[1];
        }
        /* Its box has its file's proportions exactly: the picture fills it. */
        out->object_fit = LITRYN_PUBLISHING_FIT_STRETCH;
    }
    return LITRYN_OK;
}

/* \\figure(id, numbering:, start:, anchor:, align:){picture and \\caption}: a story-owned object
 * anchored where it is written (`above`, LANGUAGE_12 §5), with its caption above or below as
 * written. */
static litryn_result collect_figure(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"id",   "numbering", "start",     "anchor", "align", "span",
                                       "wrap", "wrap-gap",  "wrap-side", "kind",   NULL};
    litryn_authored_handle values[10];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[9]))
    {
        /* Its kind (LANGUAGE_12 §8), a name: each counts apart, and `for:` selects by it. */
        char kind[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[9], kind));
    }
    TRY(anchored_wrap(b, values + 6));
    for (size_t k = 1; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(counter_value(b, values[k], k == 2));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[3]))
    {
        unsigned char anchor;
        TRY(anchor_word(b, values[3],
                        1u << ANCHOR_ABOVE | 1u << ANCHOR_TOP | 1u << ANCHOR_BOTTOM |
                            1u << ANCHOR_OUTSIDE | 1u << ANCHOR_INSIDE,
                        &anchor));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(edge_site(b, values[3], anchor, out));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[4]))
    {
        /* Within its column (LANGUAGE_12 §5): start, the default, center or end. */
        static const char *const aligns[] = {"start", "center", "end", NULL};
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            /* A margin note stands one gutter from the text, not within a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[4],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        unsigned char align = 0;
        TRY(table_word(b, values[4], aligns, &align));
        out->object_place |= align; /* Beside its edge, if any. */
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[5]))
    {
        /* Across columns (LANGUAGE_12 §5), with its caption; a margin note spans nothing. */
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[5],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(object_span(b, values[5], out));
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[0]))
    {
        char label[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[0], label));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    figure_parts parts = {.visual = litryn_authored_handle_null(),
                          .caption = litryn_authored_handle_null()};
    TRY(figure_body(b, out->body, &parts));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(parts.visual))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(collect_figure_visual(b, parts.visual, out, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool caption = litryn_authored_handle_is_valid(parts.caption);
    if (caption && (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        /* A caption is text set in a column: one beside a margin note is not set yet. */
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION, parts.caption,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->style = out->figure = true;
    out->figure_late = caption && parts.caption_first;
    out->figure_keep = caption && !parts.caption_first;
    return LITRYN_OK;
}

/* \\caption{inline}: the figure's paragraph, styled by the declared `caption` style. */
static litryn_result collect_caption(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_ALL;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    out->style = out->paragraph = true;
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (entry)
    {
        TRY(generated_text(out, entry->number, " "));
    }
    TRY(collect_for(b, "caption", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    return LITRYN_OK;
}

/* Tables (LANGUAGE_12 §8). A table's body holds its rows and at most one \\caption before or
 * after them; a row's body its cells, separated by `|`, each its text or exactly one \\cell. The
 * table reads every row's cells first, so that every row has its spans and the column count is
 * known before any of them is built. */

static litryn_result table_integer(builder *b, litryn_authored_handle value, unsigned limit,
                                   unsigned *out)
{
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
        q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
        q.value.as.scalar.numerator > limit)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = (unsigned)q.value.as.scalar.numerator;
    return LITRYN_OK;
}

/* A word among `words` (NULL-terminated): its index. */
static litryn_result table_word(builder *b, litryn_authored_handle value, const char *const *words,
                                unsigned char *out)
{
    char word[LITRYN_SEMANTIC_LABEL_BYTES];
    TRY(value_word(b, value, word));
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (!strcmp(word, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

/* An anchored object's `anchor:` (LANGUAGE_12 §5), one of the words below in that order: those
 * `admits` holds (bit k for word k) are set; the others, among them `outside` and `inside`
 * everywhere, `inline` on a figure or table and `top` and `bottom` on a table, are refused where
 * written until their placement exists (STATUS "Anchored objects"); any other word is no anchor. */
static litryn_result anchor_word(builder *b, litryn_authored_handle value, unsigned admits,
                                 unsigned char *anchor)
{
    static const char *const anchors[] = {"above",   "inline", "top", "bottom",
                                          "outside", "inside", NULL};
    *anchor = 0;
    TRY(table_word(b, value, anchors, anchor));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !(admits & (1u << *anchor)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* An object at the top or bottom of its column, or in a page margin beside its anchor line
 * (LANGUAGE_12 §5), is set from the story's own text: one written in a list item, a note, a table,
 * a heading, a caption or a block scope with a paragraph box is refused at its `anchor`.
 * Its paragraph records its edge or margin (shape.object_place). */
static litryn_result edge_site(builder *b, litryn_authored_handle value, unsigned char anchor,
                               shape *out)
{
    if (anchor < ANCHOR_TOP)
    {
        return LITRYN_OK;
    }
    for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)b->result->contexts.data)[at];
        litryn_authored_construct_info scope = {0};
        litryn_authored_node_info scope_node = {0};
        if (litryn_authored_handle_is_valid(c->owner))
        {
            TRY(litryn_authored_result_node(b->request->authored, c->owner, &scope_node));
        }
        if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, c->owner, &scope));
        }
        /* A paragraph box would paint around the column's top or foot too. */
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE || c->paragraph_defaults.box ||
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM ||
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST || c->table_kind ||
            scope.core_form == LITRYN_AUTHORED_CORE_HEADING ||
            scope.core_form == LITRYN_AUTHORED_CORE_CAPTION ||
            scope.core_form == LITRYN_AUTHORED_CORE_NOTE ||
            scope.core_form == LITRYN_AUTHORED_CORE_LIST ||
            scope.core_form == LITRYN_AUTHORED_CORE_ITEM)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_EDGE_SITE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = c->parent;
    }
    static const unsigned char places[] = {[ANCHOR_TOP] = LITRYN_TYPOGRAPHY_OBJECT_TOP,
                                           [ANCHOR_BOTTOM] = LITRYN_TYPOGRAPHY_OBJECT_BOTTOM,
                                           [ANCHOR_OUTSIDE] = LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE,
                                           [ANCHOR_INSIDE] = LITRYN_TYPOGRAPHY_OBJECT_INSIDE};
    out->object_place |= places[anchor];
    return LITRYN_OK;
}

/* An anchored object's `span` (LANGUAGE_12 §5): `all` of its frame's columns or 2 to 16 of them,
 * as a table's (collect_table); its paragraphs, a figure's caption with them, span as the
 * paragraph `span` does. */
static litryn_result object_span(builder *b, litryn_authored_handle value, shape *out)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    char word[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
    bool fits = false;
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(name(b, value, word, sizeof(word), &fits));
    }
    if (fits && !strcmp(word, "all"))
    {
        out->object_span = LITRYN_PUBLISHING_SPAN_ALL;
        return LITRYN_OK;
    }
    unsigned n = 0;
    TRY(table_integer(b, value, 16, &n));
    if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->object_span = (unsigned char)n;
    return LITRYN_OK;
}

/* `2fr`: parts of what the other columns leave. Read from its own spelling, so `fr` is a unit
 * nowhere else (LANGUAGE_12 §1). *fr false: not an `fr` literal. */
static litryn_result table_fr(builder *b, litryn_authored_handle value, bool *fr,
                              litryn_quantity_rational *out)
{
    *fr = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_NUMBER_LITERAL || own_issue(n))
    {
        return LITRYN_OK;
    }
    litryn_authored_number_info number;
    TRY(litryn_authored_result_number(b->request->authored, value, &number));
    litryn_authored_origin whole = {0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(b->request->authored, value, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            whole = o;
        }
    }
    unsigned char spelled[40];
    if (!number.has_unit || whole.length < 3 || whole.length > sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(copy_origin(b, whole, spelled));
    if (memcmp(spelled + whole.length - 2, "fr", 2) != 0)
    {
        return LITRYN_OK;
    }
    litryn_quantity_outcome outcome;
    litryn_quantity q;
    TRY(litryn_quantity_decimal(spelled, whole.length - 2, NULL, 0, &outcome, &q));
    if (outcome != LITRYN_QUANTITY_EVALUATED || q.kind != LITRYN_QUANTITY_SCALAR ||
        q.as.scalar.negative || !q.as.scalar.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *fr = true;
    *out = q.as.scalar;
    return LITRYN_OK;
}

/* One width: a nonnegative length, a percentage (of the table's width for a column, of the
 * column's measure for the table), or for a column `fr` parts. */
static litryn_result table_width(builder *b, litryn_authored_handle value, bool column,
                                 litryn_table_width *out)
{
    bool fr = false;
    TRY(table_fr(b, value, &fr, &out->share));
    if (fr)
    {
        if (!column)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->kind = 2;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, value, &q));
    if (q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO &&
        !q.value.as.ratio.negative && q.value.as.ratio.numerator &&
        q.value.as.ratio.numerator <= q.value.as.ratio.denominator)
    {
        out->kind = 1;
        out->share = q.value.as.ratio;
        return LITRYN_OK;
    }
    out->kind = 0;
    return box_length(b, value, true, &out->length);
}

/* A rule: one line of a box's parts, merging with the default line, as an edge of a box. */
static litryn_result table_rule(builder *b, litryn_authored_handle value,
                                litryn_publishing_stroke_edge *edge, bool *painted)
{
    litryn_publishing_graphic one = {
        .shape = SIZE_MAX,
        .kind = LITRYN_PUBLISHING_RECTANGLE,
        .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
    TRY(box_line(b, value, &one));
    *edge = (litryn_publishing_stroke_edge){.line = one.line};
    edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
    edge->line.rgb =
        (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
    edge->line.ink = one.stroke_ink;
    edge->line.width = one.lengths[4];
    *painted = edge->line.painted;
    return LITRYN_OK;
}

/* Whether a Text node is layout whitespace only: whitespace fragments, or literal spaces and tabs
 * (text beside a written \\cell in its row's paragraph). */
static litryn_result table_blank(builder *b, litryn_authored_handle node, bool *blank)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *blank = n.kind == LITRYN_AUTHORED_TEXT;
    size_t count = 0;
    if (*blank)
    {
        TRY(litryn_authored_result_text_fragment_count(b->request->authored, node, &count));
    }
    for (size_t f = 0; f < count && *blank; ++f)
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, node, f, &fragment));
        if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
            fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
        {
            continue;
        }
        *blank = fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
        for (size_t at = 0; *blank && at < fragment.origin.length; at += 32)
        {
            unsigned char bytes[32];
            litryn_authored_origin piece = fragment.origin;
            piece.start += at;
            piece.length = fragment.origin.length - at < 32 ? fragment.origin.length - at : 32;
            TRY(copy_origin(b, piece, bytes));
            for (size_t k = 0; k < piece.length && *blank; ++k)
            {
                *blank = bytes[k] == ' ' || bytes[k] == '\t';
            }
        }
    }
    return LITRYN_OK;
}

/* The body of `node` (a construct with one Content body), or null. */
static litryn_result table_body(builder *b, litryn_authored_handle node,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, node, &n));
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = e.target;
        }
    }
    return LITRYN_OK;
}

/* A written cell's `span:` (1 to the column limit), read where its row is counted. */
static litryn_result table_cell_span(builder *b, litryn_authored_handle cell, unsigned *span,
                                     unsigned *row_span)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, cell, &n));
    *span = *row_span = 1;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, cell, i, &e));
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &argument));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || argument.kind != LITRYN_AUTHORED_BINDING ||
            argument.entry_count != 1)
        {
            continue; /* The cell's own reading locates it. */
        }
        char key[16] = {0};
        bool fits = false;
        TRY(name(b, e.target, key, sizeof(key), &fits));
        if (fits && (!strcmp(key, "span") || !strcmp(key, "row-span")))
        {
            /* Its columns, at most every column; its rows, at most 255 (the table's rows are
             * counted when they are all read). */
            const bool rows = key[0] == 'r';
            unsigned *into = rows ? row_span : span;
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
            TRY(table_integer(b, value.target, rows ? UINT8_MAX : LITRYN_TABLE_COLUMNS, into));
            if (!*into)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    return LITRYN_OK;
}

/* A row's cells in order: one per `|`-separated part, a written \\cell alone in its part with
 * only layout whitespace around it, its span; any other part is a cell of span 1. */
/* The ordinal a context holds: past UINT8_MAX it is past every row's cells all the same. */
static unsigned char cell_ordinal(const builder *b)
{
    return b->cell_ordinal < UINT8_MAX ? (unsigned char)b->cell_ordinal : UINT8_MAX;
}

static litryn_result table_row_cells(builder *b, litryn_authored_handle row, litryn_table_part *out)
{
    litryn_authored_handle body;
    TRY(table_body(b, row, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return structure_error(b, row);
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, body, &n));
    unsigned span = 1, row_span = 1;
    bool written = false, text = false;
    out->cells = 0;
    for (size_t i = 0; i <= n.child_count; ++i)
    {
        litryn_authored_handle child = litryn_authored_handle_null();
        litryn_authored_node_info c = {.kind = LITRYN_AUTHORED_PARAGRAPH_SEPARATOR};
        if (i < n.child_count)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
        }
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            if (out->cells == LITRYN_TABLE_COLUMNS)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, row,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->empty |= !written && !text ? (litryn_u64)1 << out->cells : 0;
            out->row_spans[out->cells] = (unsigned char)row_span;
            out->spans[out->cells++] = (unsigned char)span;
            span = row_span = 1;
            written = text = false;
            continue;
        }
        /* A written cell alone on its lines stands directly in the body. */
        const bool direct = c.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : c.child_count); ++k)
        {
            litryn_authored_handle part = child;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, child, k, &part));
            }
            litryn_authored_node_info p;
            TRY(litryn_authored_result_node(b->request->authored, part, &p));
            litryn_authored_construct_info construct = {0};
            if (p.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, part, &construct));
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CELL)
            {
                /* A written cell is its part's whole content. */
                if (written || text)
                {
                    return structure_error(b, part);
                }
                written = true;
                TRY(table_cell_span(b, part, &span, &row_span));
                continue;
            }
            bool blank = false;
            TRY(table_blank(b, part, &blank));
            if (!blank && written)
            {
                return structure_error(b, part);
            }
            text |= !blank;
        }
    }
    return LITRYN_OK;
}

/* A row whose cells are read (spans, row spans, which bare cells are empty) takes its columns:
 * its cells stand in those no cell of an earlier row spans into, in order, and every row has the
 * same count, spans counted, or the row is refused at `subject` (LANGUAGE_12 §8). */
static litryn_result table_place_row(builder *b, litryn_table *table,
                                     unsigned remaining[LITRYN_TABLE_COLUMNS],
                                     litryn_table_part *row, litryn_authored_handle subject)
{
    for (unsigned col = 0; col < LITRYN_TABLE_COLUMNS; ++col)
    {
        row->covered |= remaining[col] ? (litryn_u64)1 << col : 0;
    }
    unsigned columns = 0;
    bool fits = true;
    for (unsigned k = 0; k < row->cells && fits; ++k)
    {
        while (columns < LITRYN_TABLE_COLUMNS && (row->covered >> columns & 1u))
        {
            ++columns;
        }
        for (unsigned j = 0; j < row->spans[k] && fits; ++j)
        {
            fits = columns + j < LITRYN_TABLE_COLUMNS && !(row->covered >> (columns + j) & 1u);
            if (fits)
            {
                remaining[columns + j] = row->row_spans[k];
            }
        }
        columns += row->spans[k];
    }
    while (fits && columns < LITRYN_TABLE_COLUMNS && (row->covered >> columns & 1u))
    {
        ++columns;
    }
    if (!fits || columns > LITRYN_TABLE_COLUMNS || (table->rows && columns != table->columns))
    {
        /* Rows with different column counts, spans counted, a row's cells beside the cells
         * spanning into it (LANGUAGE_12 §8). */
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    for (unsigned col = 0; col < LITRYN_TABLE_COLUMNS; ++col)
    {
        remaining[col] -= remaining[col] != 0; /* This row taken. */
    }
    table->columns = columns;
    ++table->rows;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a part's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&b->result->table_parts, row, 1);
}

/* A table whose rows are read is recorded, its header and footer rows marked, and becomes the
 * table its rows and cells are built in. */
static litryn_result table_finish(builder *b, litryn_table *table, size_t first_row, shape *out)
{
    table->first_row = first_row;
    litryn_table_part *rows = (litryn_table_part *)b->result->table_parts.data + first_row;
    for (unsigned k = 0; k < table->rows; ++k)
    {
        rows[k].header = k < table->header_rows;
        rows[k].footer = k >= table->rows - table->footer_rows;
    }
    b->table = b->result->tables.length;
    b->rows_seen = 0;
    b->row = 0;
    if (b->result->tables.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a table's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->tables, table, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 1;
    return LITRYN_OK;
}

/* \\table(id, column-widths, width, header-rows, footer-rows, cell-inset, fill, stroke, corner,
 * row-rule, column-rule, header-style, align, style, numbering, start){rows and a caption}. */
static litryn_result collect_table(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {
        "id",          "column-widths",  "width",  "header-rows", "footer-rows",
        "cell-inset",  "fill",           "stroke", "corner",      "row-rule",
        "column-rule", "header-style",   "align",  "style",       "numbering",
        "start",       "alternate-fill", "span",   "anchor",      "wrap",
        "wrap-gap",    "wrap-side",      NULL};

    enum
    {
        ID,
        COLUMN_WIDTHS,
        WIDTH,
        HEADER_ROWS,
        FOOTER_ROWS,
        CELL_INSET,
        FILL,
        STROKE,
        CORNER,
        ROW_RULE,
        COLUMN_RULE,
        HEADER_STYLE,
        ALIGN,
        STYLE,
        NUMBERING,
        START,
        ALTERNATE_FILL,
        SPAN,
        ANCHOR,
        WRAP,
        WRAP_GAP,
        WRAP_SIDE,
        KEYS
    };

    litryn_authored_handle values[KEYS];
    TRY(native_options(b, node, out, keys, values, true));
    TRY(anchored_wrap(b, values + WRAP));
    if (litryn_authored_handle_is_valid(values[ANCHOR]))
    {
        /* `above`, a table's own place (LANGUAGE_12 §5); the others are refused where written. */
        unsigned char anchor;
        TRY(anchor_word(b, values[ANCHOR], 1u << ANCHOR_ABOVE, &anchor));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[ID]))
    {
        char label[LITRYN_SEMANTIC_LABEL_BYTES];
        TRY(value_symbol(b, values[ID], label));
    }
    for (size_t k = NUMBERING; k <= START; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(counter_value(b, values[k], k == START));
        }
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {
        .width_share = {1, 1, false}, .width = zero, .cell_inset = {zero, zero, zero, zero}};
    /* The default cell inset: 2pt above and below, 4pt at the sides. */
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    if (litryn_authored_handle_is_valid(values[WIDTH]))
    {
        litryn_table_width w = {0};
        TRY(table_width(b, values[WIDTH], false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    if (litryn_authored_handle_is_valid(values[CELL_INSET]))
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(box_parts(b, values[CELL_INSET], sides, table.cell_inset));
    }
    if (litryn_authored_handle_is_valid(values[ALIGN]))
    {
        static const char *const aligns[] = {"start", "center", "end", NULL};
        TRY(table_word(b, values[ALIGN], aligns, &table.align));
    }
    if (litryn_authored_handle_is_valid(values[SPAN]))
    {
        /* Its frame's columns it spans, as a paragraph's `span` (LANGUAGE_12 §4): all, or 2 to
         * 16 of them. */
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, values[SPAN], &v));
        char word[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
        bool fits = false;
        if (v.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(name(b, values[SPAN], word, sizeof(word), &fits));
        }
        if (fits && !strcmp(word, "all"))
        {
            table.span = LITRYN_PUBLISHING_SPAN_ALL;
        }
        else
        {
            unsigned n = 0;
            TRY(table_integer(b, values[SPAN], 16, &n));
            if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[SPAN],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            table.span = (unsigned char)n;
        }
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_authored_handle rule = values[k ? COLUMN_RULE : ROW_RULE];
        if (litryn_authored_handle_is_valid(rule))
        {
            bool painted = false;
            TRY(table_rule(b, rule, &table.rules[k], &painted));
            *(k ? &table.column_rule : &table.row_rule) = painted;
        }
    }
    if (litryn_authored_handle_is_valid(values[HEADER_STYLE]))
    {
        char id[LITRYN_PUBLISHING_ID_BYTES] = {0};
        TRY(style_reference(b, values[HEADER_STYLE], id));
    }
    /* Its rows, each one's cells, and the caption only before or after them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    const size_t first_row = b->result->table_parts.length;
    bool caption = false, caption_closed = false;
    unsigned remaining[LITRYN_TABLE_COLUMNS] = {0}; /* Rows each column is still spanned into. */
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle paragraph;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &paragraph));
        litryn_authored_node_info p;
        TRY(litryn_authored_result_node(b->request->authored, paragraph, &p));
        if (p.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        /* A row alone on its lines stands directly in the body; others in a paragraph. */
        const bool direct = p.kind != LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; k < (direct ? 1 : p.child_count); ++k)
        {
            litryn_authored_handle child = paragraph;
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            if (!direct)
            {
                TRY(litryn_authored_result_child(b->request->authored, paragraph, k, &child));
            }
            bool blank = false;
            TRY(table_blank(b, child, &blank));
            if (blank)
            {
                continue;
            }
            litryn_authored_node_info c;
            TRY(litryn_authored_result_node(b->request->authored, child, &c));
            litryn_authored_construct_info construct = {0};
            if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_CAPTION)
            {
                if (caption)
                {
                    return structure_error(b, child);
                }
                caption = true;
                caption_closed = table.rows != 0;
                continue;
            }
            if (construct.core_form != LITRYN_AUTHORED_CORE_ROW || caption_closed)
            {
                return structure_error(b, child);
            }
            litryn_table_part row = {.table = b->result->tables.length,
                                     .row = SIZE_MAX,
                                     .ordinal = table.rows,
                                     .min_height = zero};
            TRY(table_row_cells(b, child, &row));
            TRY(table_place_row(b, &table, remaining, &row, child));
        }
    }
    if (!table.rows)
    {
        return structure_error(b, node);
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_authored_handle h = values[k ? FOOTER_ROWS : HEADER_ROWS];
        if (litryn_authored_handle_is_valid(h))
        {
            TRY(table_integer(b, h, table.rows, k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    for (unsigned k = 0; k < table.columns; ++k)
    {
        table.column_widths[k] = (litryn_table_width){.kind = 2, .share = {1, 1, false}};
    }
    if (litryn_authored_handle_is_valid(values[COLUMN_WIDTHS]))
    {
        const litryn_authored_handle list = values[COLUMN_WIDTHS];
        litryn_authored_node_info l;
        TRY(litryn_authored_result_node(b->request->authored, list, &l));
        if (l.kind != LITRYN_AUTHORED_SEQUENCE || own_issue(l))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (l.entry_count != table.columns)
        {
            /* One width a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, list,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        for (size_t k = 0; k < l.entry_count; ++k)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(b->request->authored, list, k, &e));
            TRY(table_width(b, e.target, true, &table.column_widths[k]));
        }
    }
    /* Its own box: fill, the outer stroke and corner, its options over its style's. */
    if (litryn_authored_handle_is_valid(values[STYLE]))
    {
        out->own_style = values[STYLE];
    }
    TRY(collect_for(b, "table", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    const litryn_authored_handle own[3] = {values[FILL], values[STROKE], values[CORNER]};
    for (size_t k = 0; k < 3; ++k)
    {
        if (litryn_authored_handle_is_valid(own[k]))
        {
            out->box[k] = own[k];
            out->box_set |= 1u << k;
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    TRY(box_read(b, out, &table.box));
    out->box_set = 0;
    if (litryn_authored_handle_is_valid(values[ALTERNATE_FILL]))
    {
        /* Every other body row's fill: a fill as `fill` is read. */
        const litryn_authored_handle kept = out->box[LITRYN_PUBLISHING_BOX_FILL];
        out->box[LITRYN_PUBLISHING_BOX_FILL] = values[ALTERNATE_FILL];
        out->box_set = 1u << LITRYN_PUBLISHING_BOX_FILL;
        const litryn_result read = box_read(b, out, &table.alternate);
        out->box[LITRYN_PUBLISHING_BOX_FILL] = kept;
        out->box_set = 0;
        TRY(read);
        table.alternating = true;
    }
    b->header_style = values[HEADER_STYLE];
    b->header_style_id[0] = 0;
    return table_finish(b, &table, first_row, out);
}

/* \\row(fill, stroke, min-height, style){cells}: its style, else for a header row the table's
 * `header-style`, gives its cells text and paragraph properties and the row its box. */
static litryn_result collect_row(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"fill", "stroke", "min-height", "style", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->table >= b->result->tables.length)
    {
        return structure_error(b, node);
    }
    const litryn_table *table = (const litryn_table *)b->result->tables.data + b->table;
    if (b->rows_seen >= table->rows)
    {
        return structure_error(b, node);
    }
    const size_t at = table->first_row + b->rows_seen++;
    litryn_table_part *row = (litryn_table_part *)b->result->table_parts.data + at;
    if (litryn_authored_handle_is_valid(values[2]))
    {
        TRY(box_length(b, values[2], false, &row->min_height));
    }
    out->own_style = litryn_authored_handle_is_valid(values[3]) ? values[3]
                     : row->header                              ? b->header_style
                                                                : litryn_authored_handle_null();
    TRY(collect_for(b, "row", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    for (size_t k = 0; k < 2; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            out->box[k] = values[k];
            out->box_set |= 1u << k;
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    litryn_paragraph_box box;
    TRY(box_read(b, out, &box));
    out->box_set = 0;
    row = (litryn_table_part *)b->result->table_parts.data + at;
    row->box = box;
    /* Its `|` separators, which count its cells as typography reaches them. */
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
    b->separator_count = 0;
    for (size_t i = 0; i < body.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(b->request->authored, out->body, i, &child));
        litryn_authored_node_info c;
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR &&
            b->separator_count < LITRYN_TABLE_COLUMNS)
        {
            b->separators[b->separator_count++] = child;
        }
    }
    b->row = at + 1;
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1); /* Below UINT32_MAX: collect_table. */
    return LITRYN_OK;
}

/* \\cell(span, fill, stroke, corner, inset, vertical-align, style, row-span, rotation){blocks}. */
static litryn_result collect_cell(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"span",           "fill",  "stroke",   "corner",   "inset",
                                       "vertical-align", "style", "row-span", "rotation", NULL};
    litryn_authored_handle values[9];
    TRY(native_options(b, node, out, keys, values, true));
    unsigned char turn = 0;
    if (litryn_authored_handle_is_valid(values[8]))
    {
        /* `rotation: 0deg | 90deg | 180deg | 270deg` (LANGUAGE_12 §8), counter-clockwise; any
         * other angle is refused where written. */
        litryn_quantity_evaluation q;
        TRY(evaluate_named(b, values[8], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_ANGLE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const litryn_quantity_rational angle = q.value.as.angle;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[8],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row || b->row > b->result->table_parts.length)
    {
        return structure_error(b, node);
    }
    const litryn_table_part *row =
        (const litryn_table_part *)b->result->table_parts.data + b->row - 1;
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (litryn_authored_handle_is_valid(values[7]))
    {
        /* Its rows from its own: within the table, and within its header, body or footer rows
         * (LANGUAGE_12 §8: rows never split, so a group of rows spanned moves as one). */
        const litryn_table *table = (const litryn_table *)b->result->tables.data + row->table;
        unsigned rows = 1;
        TRY(table_integer(b, values[7], UINT8_MAX, &rows));
        const unsigned at = row->ordinal, end = at + rows;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || end > table->rows || (at < body && end > body) || (at < foot && end > foot))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        cell.row_span = (unsigned char)rows;
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(table_word(b, values[5], aligns, &cell.vertical_align));
    }
    out->own_style = values[6];
    TRY(collect_for(b, "cell", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    for (size_t k = 0; k < 4; ++k)
    {
        if (litryn_authored_handle_is_valid(values[1 + k]))
        {
            out->box[k] = values[1 + k];
            out->box_set |= 1u << k;
        }
    }
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    cell.inset = (out->box_set & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(box_read(b, out, &cell.box));
    out->box_set = 0;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT; /* A context holds 1 + a part's index in 32 bits. */
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->table_parts, &cell, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part = (uint32_t)b->result->table_parts.length;
    return LITRYN_OK;
}

/* Generated tables (LANGUAGE_12 §8, §9a): doc.table, doc.row and doc.cell, read from their
 * Content's settings into the records an authored table's readers make, with the same defaults
 * and admission, so that both lay out, paint and tag alike. */

/* Whether generated Content holds no text: only spaces, tabs and line breaks, through sequences,
 * presentation and links, or an empty forwarded input. */
static litryn_result native_blank(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, bool *blank)
{
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, b->result->allocator, sizeof(node),
                           _Alignof(litryn_content_handle)));
    litryn_result status = litryn_vector_append(&stack, &node, 1);
    *blank = true;
    while (status == LITRYN_OK && *blank && stack.length)
    {
        const litryn_content_handle at =
            ((const litryn_content_handle *)stack.data)[--stack.length];
        litryn_content_node info;
        status = litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1);
        if (status == LITRYN_OK)
        {
            status = litryn_content_inspect(value, at, &info);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        if (info.kind == LITRYN_CONTENT_TEXT)
        {
            const unsigned char *bytes;
            size_t length;
            status = litryn_content_bytes(value, at, &bytes, &length);
            for (size_t i = 0; status == LITRYN_OK && i < length && *blank; ++i)
            {
                *blank =
                    bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\n' || bytes[i] == '\r';
            }
        }
        else if (info.kind == LITRYN_CONTENT_AUTHORED)
        {
            litryn_authored_node_info content;
            status = b->request->authored
                         ? litryn_authored_result_node(b->request->authored, info.reference.content,
                                                       &content)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
            *blank = status == LITRYN_OK && content.child_count == 0;
        }
        else if (info.kind == LITRYN_CONTENT_SEQUENCE || info.kind == LITRYN_CONTENT_STRONG ||
                 info.kind == LITRYN_CONTENT_EMPHASIS || info.kind == LITRYN_CONTENT_STRIKE ||
                 info.kind == LITRYN_CONTENT_STYLE || info.kind == LITRYN_CONTENT_LINK ||
                 info.kind == LITRYN_CONTENT_FORWARD || info.kind == LITRYN_CONTENT_CELL ||
                 info.kind == LITRYN_CONTENT_NOBREAK)
        {
            for (size_t i = 0; status == LITRYN_OK && i < info.child_count; ++i)
            {
                litryn_content_handle child;
                status = litryn_content_child(value, at, i, &child);
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_append(&stack, &child, 1);
                }
            }
        }
        else
        {
            *blank = false;
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}

litryn_result litryn_typography_build_cell(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, size_t edge, bool *blank)
{
    b->cell_ordinal = edge < UINT8_MAX ? (unsigned)edge : UINT8_MAX;
    b->separator_count = 0;
    return native_blank(b, value, node, blank);
}

/* A table's `width` or a column's: a positive length, a percentage, or a column's `fr` share. */
static litryn_result native_width(builder *b, const litryn_content_setting *s, bool column,
                                  litryn_table_width *out)
{
    if (s->kind == LITRYN_CONTENT_SETTING_FR)
    {
        if (!column)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        out->kind = 2;
        out->share = s->quantity.as.scalar;
        return LITRYN_OK;
    }
    if (s->kind == LITRYN_CONTENT_SETTING_QUANTITY && s->quantity.kind == LITRYN_QUANTITY_RATIO)
    {
        const litryn_quantity_rational r = s->quantity.as.ratio;
        if (r.negative || !r.numerator || r.numerator > r.denominator)
        {
            /* Past 100% or not above zero: a length's reading refuses it, as in source. */
            return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        out->kind = 1;
        out->share = r;
        return LITRYN_OK;
    }
    out->kind = 0;
    return native_length(b, s, true, &out->length);
}

/* A row's cells: each value of its body one cell, a doc.cell with its spans, any other a bare cell
 * of span 1, empty when it holds no text. */
static litryn_result native_row_cells(builder *b, const litryn_content_value *value,
                                      litryn_content_handle row, litryn_table_part *out)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(value, row, &info));
    out->cells = 0;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (out->cells == LITRYN_TABLE_COLUMNS)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE);
        }
        litryn_content_handle cell;
        litryn_content_node c;
        TRY(litryn_content_child(value, row, i, &cell));
        TRY(litryn_content_inspect(value, cell, &c));
        unsigned span = 1, row_span = 1;
        if (c.kind == LITRYN_CONTENT_CELL)
        {
            const native_option o = {value, cell};
            litryn_content_setting s;
            if (native_find(&o, "span", &s))
            {
                TRY(native_integer(b, &s, LITRYN_TABLE_COLUMNS, &span));
            }
            if (native_find(&o, "row-span", &s))
            {
                TRY(native_integer(b, &s, UINT8_MAX, &row_span));
            }
            if (!span || !row_span)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
        else
        {
            bool blank = false;
            TRY(native_blank(b, value, cell, &blank));
            out->empty |= blank ? (litryn_u64)1 << out->cells : 0;
        }
        out->row_spans[out->cells] = (unsigned char)row_span;
        out->spans[out->cells++] = (unsigned char)span;
    }
    return LITRYN_OK;
}

/* A setting's name into `out` (LITRYN_PUBLISHING_ID_BYTES), or a refusal when it does not fit. */
static litryn_result native_name(builder *b, const litryn_content_setting *s, char *out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_SYMBOL || s->text_length >= LITRYN_PUBLISHING_ID_BYTES)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    memcpy(out, s->text, s->text_length);
    out[s->text_length] = 0;
    return LITRYN_OK;
}

/* Which of a box's own options (by `keys`) a generated element writes. */
static litryn_result native_box_set(builder *b, const native_option *o, native_box *box)
{
    box->option = o;
    box->set = 0;
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        size_t below = 0;
        bool whole = false;
        if (box->keys[k])
        {
            TRY(native_below(b, o, box->keys[k], &below, &whole));
        }
        box->set |= below || whole ? 1u << k : 0u;
    }
    return LITRYN_OK;
}

/* doc.table (collect_table). */
static litryn_result native_table(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, litryn_content_node info, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (native_find(&o, "anchor", &s))
    {
        /* `above`, a table's own place (LANGUAGE_12 §5); the others are refused, unplaced. */
        static const char *const anchors[] = {"above",   "inline", "top", "bottom",
                                              "outside", "inside", NULL};
        unsigned char anchor = 0;
        TRY(native_choice(b, &s, anchors, &anchor));
        if (anchor)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED);
        }
    }
    if (!b->request->publishing)
    {
        return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_table table = {
        .width_share = {1, 1, false}, .width = zero, .cell_inset = {zero, zero, zero, zero}};
    table.cell_inset[0] = table.cell_inset[2] =
        (litryn_quantity_length){.absolute = {1, 36, false}, .em = {0, 1, false}};
    table.cell_inset[1] = table.cell_inset[3] =
        (litryn_quantity_length){.absolute = {1, 18, false}, .em = {0, 1, false}};
    if (native_find(&o, "width", &s))
    {
        litryn_table_width w = {0};
        TRY(native_width(b, &s, false, &w));
        table.width_kind = w.kind == 1 ? 2 : 1;
        table.width = w.length;
        table.width_share = w.share;
    }
    size_t below = 0;
    bool whole = false;
    TRY(native_below(b, &o, "cell-inset", &below, &whole));
    if (below || whole)
    {
        static const char *const sides[4] = {"top", "right", "bottom", "left"};
        TRY(native_parts(b, &o, "cell-inset", sides, table.cell_inset));
    }
    if (native_find(&o, "align", &s))
    {
        static const char *const aligns[] = {"start", "center", "end", NULL};
        TRY(native_choice(b, &s, aligns, &table.align));
    }
    if (native_find(&o, "span", &s))
    {
        if (native_word(&s, "all"))
        {
            table.span = LITRYN_PUBLISHING_SPAN_ALL;
        }
        else
        {
            unsigned n = 0;
            TRY(native_integer(b, &s, 16, &n));
            if (n < 2)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            table.span = (unsigned char)n;
        }
    }
    static const char *const rules[2] = {"row-rule", "column-rule"};
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(native_below(b, &o, rules[k], &below, &whole));
        if (below || whole)
        {
            litryn_publishing_graphic one = {
                .shape = SIZE_MAX,
                .kind = LITRYN_PUBLISHING_RECTANGLE,
                .lengths = {
                    [4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                           .em = {0, 1, false}}}};
            TRY(native_line(b, &o, rules[k], &one));
            litryn_publishing_stroke_edge *edge = &table.rules[k];
            *edge = (litryn_publishing_stroke_edge){.line = one.line};
            edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
            edge->line.rgb =
                (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
            edge->line.ink = one.stroke_ink;
            edge->line.width = one.lengths[4];
            *(k ? &table.column_rule : &table.row_rule) = edge->line.painted;
        }
    }
    char header_style[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (native_find(&o, "header-style", &s))
    {
        TRY(native_name(b, &s, header_style));
    }
    /* Its rows, each one's cells; admission put a caption only first or last. */
    const size_t first_row = b->result->table_parts.length;
    unsigned remaining[LITRYN_TABLE_COLUMNS] = {0};
    for (size_t i = 0; i < info.child_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_handle child;
        litryn_content_node c;
        TRY(litryn_content_child(value, node, i, &child));
        TRY(litryn_content_inspect(value, child, &c));
        if (c.kind != LITRYN_CONTENT_ROW)
        {
            continue;
        }
        litryn_table_part row = {.table = b->result->tables.length,
                                 .row = SIZE_MAX,
                                 .ordinal = table.rows,
                                 .min_height = zero};
        TRY(native_row_cells(b, value, child, &row));
        TRY(table_place_row(b, &table, remaining, &row, litryn_authored_handle_null()));
    }
    if (!table.rows)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    static const char *const counts[2] = {"header-rows", "footer-rows"};
    for (unsigned k = 0; k < 2; ++k)
    {
        if (native_find(&o, counts[k], &s))
        {
            TRY(native_integer(b, &s, table.rows, k ? &table.footer_rows : &table.header_rows));
            if (table.header_rows + table.footer_rows > table.rows)
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
    }
    for (unsigned k = 0; k < table.columns; ++k)
    {
        table.column_widths[k] = (litryn_table_width){.kind = 2, .share = {1, 1, false}};
    }
    TRY(native_below(b, &o, "column-widths", &below, &whole));
    if (below)
    {
        if (below != table.columns)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE); /* One a column. */
        }
        for (unsigned k = 0; k < table.columns; ++k)
        {
            char key[LITRYN_CONTENT_SETTING_KEY_BYTES];
            (void)snprintf(key, sizeof(key), "column-widths.%u", k + 1);
            if (!native_find(&o, key, &s))
            {
                return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            TRY(native_width(b, &s, true, &table.column_widths[k]));
        }
    }
    char style[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, style));
    }
    TRY(collect_for_id(b, "table", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner"}};
    TRY(native_box_set(b, &o, &own));
    TRY(box_read_with(b, out, &own, &table.box));
    out->box_set = 0;
    if (native_find(&o, "alternate-fill", &s))
    {
        /* Every other body row's fill, read as `fill` is. */
        native_box alternate = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "alternate-fill"}};
        TRY(native_box_set(b, &o, &alternate));
        TRY(box_read_with(b, out, &alternate, &table.alternate));
        table.alternating = true;
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_TABLE;
    if (native_find(&o, "id", &s) && s.text_length < sizeof(out->semantic_label))
    {
        memcpy(out->semantic_label, s.text, s.text_length);
        out->semantic_label[s.text_length] = 0;
    }
    b->header_style = litryn_authored_handle_null();
    memcpy(b->header_style_id, header_style, sizeof(header_style));
    return table_finish(b, &table, first_row, out);
}

/* doc.row (collect_row): its style, else for a header row the table's `header-style`. */
static litryn_result native_row(builder *b, const litryn_content_value *value,
                                litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    if (b->table >= b->result->tables.length)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table *table = (const litryn_table *)b->result->tables.data + b->table;
    if (b->rows_seen >= table->rows)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const size_t at = table->first_row + b->rows_seen++;
    litryn_table_part *row = (litryn_table_part *)b->result->table_parts.data + at;
    if (native_find(&o, "min-height", &s))
    {
        TRY(native_length(b, &s, false, &row->min_height));
    }
    char style[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, style));
    }
    else if (row->header)
    {
        memcpy(style, b->header_style_id, sizeof(style));
    }
    TRY(collect_for_id(b, "row", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE);
    native_box own = {
        .keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill", [LITRYN_PUBLISHING_BOX_STROKE] = "stroke"}};
    TRY(native_box_set(b, &o, &own));
    litryn_paragraph_box box;
    TRY(box_read_with(b, out, &own, &box));
    out->box_set = 0;
    row = (litryn_table_part *)b->result->table_parts.data + at;
    row->box = box;
    b->separator_count = 0;
    b->row = at + 1;
    b->cell_ordinal = 0;
    out->style = out->paragraph = out->container = true;
    out->table_kind = 2;
    out->table_part = (uint32_t)(at + 1);
    return LITRYN_OK;
}

/* doc.cell (collect_cell): `rotation` is a Lua number of degrees, as Lua has no angle unit. */
static litryn_result native_cell(builder *b, const litryn_content_value *value,
                                 litryn_content_handle node, shape *out)
{
    const native_option o = {value, node};
    litryn_content_setting s;
    unsigned char turn = 0;
    if (native_find(&o, "rotation", &s))
    {
        /* Lua has no angle unit: a generated cell's plain number is its turn in degrees. */
        if (s.quantity.kind != LITRYN_QUANTITY_ANGLE && s.quantity.kind != LITRYN_QUANTITY_SCALAR)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
        const litryn_quantity_rational angle =
            s.quantity.kind == LITRYN_QUANTITY_ANGLE ? s.quantity.as.angle : s.quantity.as.scalar;
        if (angle.denominator != 1 || (angle.negative && angle.numerator) || angle.numerator % 90 ||
            angle.numerator > 270)
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        turn = (unsigned char)(angle.numerator / 90);
    }
    if (!b->row || b->row > b->result->table_parts.length)
    {
        return structure_error(b, litryn_authored_handle_null());
    }
    const litryn_table_part *row =
        (const litryn_table_part *)b->result->table_parts.data + b->row - 1;
    litryn_table_part cell = {.table = row->table,
                              .row = b->row - 1,
                              .ordinal = b->cell_ordinal,
                              .cell = true,
                              .row_span = 1,
                              .turn = turn};
    if (native_find(&o, "row-span", &s))
    {
        const litryn_table *table = (const litryn_table *)b->result->tables.data + row->table;
        unsigned rows = 1;
        TRY(native_integer(b, &s, UINT8_MAX, &rows));
        const unsigned at = row->ordinal, end = at + rows;
        const unsigned body = table->header_rows, foot = table->rows - table->footer_rows;
        if (!rows || end > table->rows || (at < body && end > body) || (at < foot && end > foot))
        {
            return native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        cell.row_span = (unsigned char)rows;
    }
    if (native_find(&o, "vertical-align", &s))
    {
        static const char *const aligns[] = {"top", "center", "bottom", NULL};
        TRY(native_choice(b, &s, aligns, &cell.vertical_align));
    }
    char style[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (native_find(&o, "style", &s))
    {
        TRY(native_name(b, &s, style));
    }
    TRY(collect_for_id(b, "cell", 0, "", litryn_authored_handle_null(),
                       litryn_authored_handle_null(), style, &out->paragraph_defaults,
                       out->paragraph_style, NULL));
    out->box_set &= (1u << LITRYN_PUBLISHING_BOX_FILL) | (1u << LITRYN_PUBLISHING_BOX_STROKE) |
                    (1u << LITRYN_PUBLISHING_BOX_CORNER) | (1u << LITRYN_PUBLISHING_BOX_INSET);
    native_box own = {.keys = {[LITRYN_PUBLISHING_BOX_FILL] = "fill",
                               [LITRYN_PUBLISHING_BOX_STROKE] = "stroke",
                               [LITRYN_PUBLISHING_BOX_CORNER] = "corner",
                               [LITRYN_PUBLISHING_BOX_INSET] = "inset"}};
    TRY(native_box_set(b, &o, &own));
    cell.inset = ((out->box_set | own.set) & (1u << LITRYN_PUBLISHING_BOX_INSET)) != 0;
    TRY(box_read_with(b, out, &own, &cell.box));
    out->box_set = 0;
    if (b->result->table_parts.length >= UINT32_MAX - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->table_parts, &cell, 1));
    out->style = out->paragraph = out->container = true;
    out->table_kind = 3;
    out->table_part = (uint32_t)b->result->table_parts.length;
    return LITRYN_OK;
}

/* Whether body is the Content of one literal group: no child (empty group) or
 * one Text whose fragments are all verbatim payload. */
static litryn_result literal_body(builder *b, litryn_authored_handle body, bool *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    *out = false;
    if (info.kind != LITRYN_AUTHORED_CONTENT || info.entry_count != 0 ||
        info.reference_count != 0 || own_issue(info) || info.child_count > 1)
    {
        return LITRYN_OK;
    }
    if (info.child_count == 0)
    {
        *out = true;
        return LITRYN_OK;
    }
    litryn_authored_handle text;
    litryn_authored_node_info text_info;
    TRY(litryn_authored_result_child(b->request->authored, body, 0, &text));
    TRY(litryn_authored_result_node(b->request->authored, text, &text_info));
    if (text_info.kind != LITRYN_AUTHORED_TEXT || own_issue(text_info))
    {
        return LITRYN_OK;
    }
    size_t count;
    TRY(litryn_authored_result_text_fragment_count(b->request->authored, text, &count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        TRY(litryn_authored_result_text_fragment(b->request->authored, text, i, &fragment));
        if (fragment.kind != LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            return LITRYN_OK;
        }
    }
    *out = true;
    return LITRYN_OK;
}

/* \verb[[...]] and \verbatim[[...]]: no options and exactly one literal-group
 * input. Verb takes the declared `verb` text style; verbatim is a paragraph
 * scope taking the declared `verbatim` paragraph style, and is never justified,
 * hyphenated, expanded, tracked or protruded. */
static litryn_result literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                   shape *out);

static litryn_result collect_literal_command(builder *b, litryn_authored_handle node, shape *out,
                                             bool listing)
{
    char spelling[16] = {0};
    bool fits = false;
    TRY(name(b, node, spelling, sizeof(spelling), &fits));
    if (!fits || strcmp(spelling, listing ? "verbatim" : "verb") != 0)
    {
        return structure_error(b, node);
    }
    /* Its options are its own style and text properties; the body is one literal group. */
    static const char *const keys[] = {"style", NULL};
    litryn_authored_handle values[1];
    out->own_classes = OWN_TEXT;
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    return literal_scope(b, node, listing, out);
}

/* Verb's or verbatim's shape, for its source form (`node`) or doc.verb and doc.verbatim (a null
 * `node`, no own style): the `verb` text style, or the `verbatim` paragraph scope. */
static litryn_result literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                   shape *out)
{
    out->style = true;
    out->literal = listing ? LITRYN_TYPOGRAPHY_LITERAL_LISTING : LITRYN_TYPOGRAPHY_LITERAL_CODE;
    if (!listing)
    {
        return collect_for(b, "verb", 0, "", node, out->own_style, NULL, NULL, NULL);
    }
    out->paragraph = true;
    TRY(collect_for(b, "verbatim", 0, "", node, out->own_style, &out->paragraph_defaults,
                    out->paragraph_style, NULL));
    const bool declared = out->paragraph_style[0] != 0;
    const char *id = out->paragraph_style;
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_composition_resolve_scope(
            b->result->allocator, b->request->source, b->request->source_id, b->request->authored,
            b->budget, b->request->publishing, b->request->story, declared ? id : NULL,
            litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
    }
    return LITRYN_OK;
}

static litryn_result equation_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out);

/* An \\equation (LANGUAGE_12 §3, §12): its id, style, numbering and start (the semantic index's),
 * and one literal body, its notation. A paragraph scope of its own, set as TeX displays: its maths
 * centred on a stop at half the measure, its number, if numbered, ending at the measure, neither
 * justified nor hyphenated, with no first-line indent. */
static litryn_result collect_equation(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"id", "style", "numbering", "start", NULL};
    litryn_authored_handle values[4];
    TRY(native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[1];
    bool literal = false;
    if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
    {
        TRY(literal_body(b, out->body, &literal));
    }
    if (!literal)
    {
        return structure_error(b, out->body_entry == LITRYN_TYPOGRAPHY_NONE ? node : out->body);
    }
    /* A heading's, a caption's or a prose script's text does not hold an equation yet (its title
     * or script is inline text): refused where it is written. A note's, a list item's and a
     * quote's take it as a block of their own. */
    for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c =
            &((const litryn_typography_context *)b->result->contexts.data)[at];
        litryn_authored_construct_info scope = {0};
        litryn_authored_node_info scope_node = {0};
        if (litryn_authored_handle_is_valid(c->owner))
        {
            TRY(litryn_authored_result_node(b->request->authored, c->owner, &scope_node));
        }
        if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, c->owner, &scope));
        }
        if (c->values.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL ||
            scope.core_form == LITRYN_AUTHORED_CORE_HEADING ||
            scope.core_form == LITRYN_AUTHORED_CORE_CAPTION)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        at = c->parent;
    }
    TRY(equation_paragraph(b, node, NULL, out));
    if (b->request->publishing)
    {
        const litryn_semantic_entry *entry = litryn_semantic_find_node(index_of(b), node);
        if (entry && entry->number[0])
        {
            TRY(generated_text(out, entry->number, ""));
        }
    }
    return LITRYN_OK;
}

/* An equation's paragraph scope, authored (`node`, its own `style:` in out->own_style) or
 * generated (`own_id`, its `style` setting's name): its `for: \\equation` styles, and the TeX
 * display's centred stop, end stop, no indent, justification or hyphenation. */
static litryn_result equation_paragraph(builder *b, litryn_authored_handle node, const char *own_id,
                                        shape *out)
{
    out->style = out->paragraph = out->equation = out->leaf = true;
    TRY(collect_for_id(b, "equation", 0, "", node, out->own_style, own_id, &out->paragraph_defaults,
                       out->paragraph_style, NULL));
    litryn_publishing_paragraph *p = &out->paragraph_defaults;
    p->specified |= 1u << LITRYN_PUBLISHING_TAB_STOPS | 1u << LITRYN_PUBLISHING_FIRST_INDENT;
    p->first_indent = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    p->tab_stop_count = 2;
    p->tab_align[0] = LITRYN_TAB_ALIGN_CENTER;
    p->tab_align[1] = LITRYN_TAB_ALIGN_END;
    p->tab_at_end[0] = p->tab_at_end[1] = true;
    /* An end stop's length is a share of the measure: half of it for the maths (tab_stop.h). */
    p->tab_stops[0] = (litryn_quantity_length){.absolute = {1, 2, false}, .em = {0, 1, false}};
    p->tab_stops[1] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    memset(p->tab_leader, 0, sizeof(p->tab_leader));
    if (b->request->publishing)
    {
        litryn_composition_resolution resolved;
        TRY(litryn_composition_resolve_scope(b->result->allocator, b->request->source,
                                             b->request->source_id, b->request->authored, b->budget,
                                             b->request->publishing, b->request->story,
                                             out->paragraph_style[0] ? out->paragraph_style : NULL,
                                             litryn_authored_handle_null(), &resolved));
        if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->paragraph_composition = resolved.spec;
        out->paragraph_composition.present = out->paragraph_composition.optimized = true;
        out->paragraph_composition.justify = out->paragraph_composition.hyphenation = false;
        out->paragraph_composition.placement = LITRYN_COMPOSITION_PLACE_START;
        out->paragraph_composition.protrusion = false;
    }
    return LITRYN_OK;
}

/* Collection reads structure/names only: no property decoding, winner selection,
 * inherited-size evaluation, editing profile, or font resources. */
static litryn_result collect(builder *b, litryn_authored_handle node, shape *out)
{
    *out = (shape){.body_entry = LITRYN_TYPOGRAPHY_NONE,
                   .body = litryn_authored_handle_null(),
                   .local_composition = litryn_authored_handle_null(),
                   .own_style = litryn_authored_handle_null()};
    litryn_vector_clear(&b->candidates);
    TRY(litryn_authored_result_node(b->request->authored, node, &out->info));
    ++b->resolution.work.nodes;
    const litryn_authored_node_info info = out->info;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
        bool placed_use = false; /* A use of an artwork written in text, not in a figure. */
        if (construct.core_form == LITRYN_AUTHORED_CORE_HEADING && construct.complete &&
            info.child_count == 0 && info.reference_count == 0)
        {
            return collect_heading(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_NONE && b->request->publishing)
        {
            bool shown = false;
            TRY(collect_shared_text(b, node, &construct, out, &shown));
            if (shown)
            {
                return LITRYN_OK;
            }
            /* A use of an artwork written directly in a figure's body is its picture, which the
             * figure reads; anywhere else in text it is an object in its line (below). */
            TRY(artwork_use(b, node, &placed_use));
            if (placed_use)
            {
                bool figured = false;
                for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE && !figured;)
                {
                    const litryn_typography_context *c =
                        &((const litryn_typography_context *)b->result->contexts.data)[at];
                    litryn_authored_node_info scope_node = {0};
                    if (litryn_authored_handle_is_valid(c->owner))
                    {
                        TRY(litryn_authored_result_node(b->request->authored, c->owner,
                                                        &scope_node));
                    }
                    if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                    {
                        litryn_authored_construct_info scope;
                        TRY(litryn_authored_result_construct(b->request->authored, c->owner,
                                                             &scope));
                        figured = scope.core_form == LITRYN_AUTHORED_CORE_FIGURE;
                        break;
                    }
                    at = c->parent;
                }
                if (figured)
                {
                    out->figure_visual = true;
                    return LITRYN_OK;
                }
            }
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL)
        {
            /* Read by its figure, which places the object; nothing of its own to lay out. */
            out->figure_visual = true;
            return LITRYN_OK;
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED || placed_use)
        {
            /* An anchored object (LANGUAGE_12 §5): a \\group placed as a figure's picture is, or
             * a bare \\image, on its own lines (`above`), or in its line (no anchor, or
             * `inline`), at its written or natural size; an artwork's use written directly, in
             * its line at its natural size. A shape is not placed in text yet: refused where
             * written. */
            char spelling[8] = {0};
            bool fits = placed_use;
            if (!placed_use)
            {
                TRY(name(b, node, spelling, sizeof(spelling), &fits));
            }
            if (!fits || (!placed_use && strcmp(spelling, "group") && strcmp(spelling, "image")))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(collect_figure_visual(b, node, out, true));
            if (placed_use && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
                !out->inline_object)
            {
                /* Lowering sets an object on its own lines before any declaration is known: a
                 * use's other anchors need its \\group. */
                out->object_place = 0;
                return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_USE, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || !out->inline_object)
            {
                out->figure = b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
                out->object_place |= LITRYN_TYPOGRAPHY_OBJECT_ANCHORED;
                return LITRYN_OK;
            }
            /* In its line (`inline`): text that is read elsewhere too (a heading's in contents
             * and running heads, a caption's, a note's) does not hold one yet, nor a table's
             * caption or a header or footer row, which repeat as text alone. A body row's cell
             * holds one, upright or turned with its text. */
            bool tabled = false;
            for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
            {
                const litryn_typography_context *c =
                    &((const litryn_typography_context *)b->result->contexts.data)[at];
                litryn_authored_construct_info scope = {0};
                litryn_authored_node_info scope_node = {0};
                if (litryn_authored_handle_is_valid(c->owner))
                {
                    TRY(litryn_authored_result_node(b->request->authored, c->owner, &scope_node));
                }
                if (scope_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                {
                    TRY(litryn_authored_result_construct(b->request->authored, c->owner, &scope));
                }
                /* The innermost table context (inherited outward): a caption's, or a row's. */
                bool repeated = !tabled && c->table_kind == 1;
                if (!tabled && c->table_kind > 1)
                {
                    const litryn_table_part *part =
                        litryn_typography_table_part_at(b->result, c->table_at);
                    const litryn_table_part *row =
                        part && c->table_kind == 3
                            ? litryn_typography_table_part_at(b->result, part->row + 1)
                            : part;
                    if (!row)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    repeated = row->header || row->footer;
                }
                tabled |= c->table_kind != 0;
                if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE || repeated ||
                    scope.core_form == LITRYN_AUTHORED_CORE_HEADING ||
                    scope.core_form == LITRYN_AUTHORED_CORE_CAPTION ||
                    scope.core_form == LITRYN_AUTHORED_CORE_NOTE)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SITE, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
                at = c->parent;
            }
            return LITRYN_OK;
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
            construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return construct.core_form == LITRYN_AUTHORED_CORE_NOTE
                       ? collect_note(b, node, out)
                       : collect_endnotes(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_CONTENTS)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return collect_contents(b, node, out);
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_TABLE ||
            construct.core_form == LITRYN_AUTHORED_CORE_ROW ||
            construct.core_form == LITRYN_AUTHORED_CORE_CELL)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            return construct.core_form == LITRYN_AUTHORED_CORE_TABLE ? collect_table(b, node, out)
                   : construct.core_form == LITRYN_AUTHORED_CORE_ROW ? collect_row(b, node, out)
                                                                     : collect_cell(b, node, out);
        }
        if ((construct.core_form >= LITRYN_AUTHORED_CORE_LINK &&
             construct.core_form <= LITRYN_AUTHORED_CORE_CAPTION) ||
            construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT)
        {
            if (!construct.complete || info.child_count != 0 || info.reference_count != 0 ||
                own_issue(info))
            {
                return structure_error(b, node);
            }
            switch (construct.core_form)
            {
                case LITRYN_AUTHORED_CORE_LINK:
                    return collect_link(b, node, out);
                case LITRYN_AUTHORED_CORE_REF:
                    return collect_ref(b, node, out);
                case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
                    return collect_page_number(b, node, false, out);
                case LITRYN_AUTHORED_CORE_PAGE_COUNT:
                    return collect_page_number(b, node, true, out);
                case LITRYN_AUTHORED_CORE_LIST:
                    return collect_list(b, node, out);
                case LITRYN_AUTHORED_CORE_ITEM:
                    return collect_item(b, node, out);
                case LITRYN_AUTHORED_CORE_FIGURE:
                    return collect_figure(b, node, out);
                default:
                    return collect_caption(b, node, out);
            }
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_EQUATION && construct.complete &&
            info.child_count == 0 && info.reference_count == 0 && !own_issue(info))
        {
            return collect_equation(b, node, out);
        }
        if ((construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
             construct.core_form == LITRYN_AUTHORED_CORE_LISTING) &&
            construct.complete && info.child_count == 0 && info.reference_count == 0 &&
            !own_issue(info))
        {
            return collect_literal_command(b, node, out,
                                           construct.core_form == LITRYN_AUTHORED_CORE_LISTING);
        }
        const bool block = construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
        if ((construct.core_form != LITRYN_AUTHORED_CORE_STYLE && !block) || !construct.complete ||
            info.child_count != 0 || info.reference_count != 0)
        {
            return structure_error(b, node);
        }
        char spelling[16] = {0};
        bool fits = false;
        TRY(name(b, node, spelling, sizeof(spelling), &fits));
        if (fits && !block && (!strcmp(spelling, "underline") || !strcmp(spelling, "color")))
        {
            return collect_short_format(b, node, out, !strcmp(spelling, "color"));
        }
        if (fits && !block && !strcmp(spelling, "nobreak"))
        {
            return collect_nobreak(b, node, out);
        }
        if (fits && block && !strcmp(spelling, "quote"))
        {
            return collect_quote(b, node, out);
        }
        if (!fits || strcmp(spelling, block ? "block" : "format") != 0)
        {
            return structure_error(b, node);
        }
        out->style = true;
        out->paragraph = out->container = block;
        bool named = false;
        bool own_paragraph_written = false;
        unsigned own_box = 0;
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                if (out->body_entry != LITRYN_TYPOGRAPHY_NONE)
                {
                    return structure_error(b, node);
                }
                out->body_entry = i;
                out->body = entry.target;
                continue;
            }
            litryn_authored_node_info argument;
            TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
                argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
            {
                /* The subject: the named style this scope applies, written first. */
                if (named || i != 0)
                {
                    return structure_error(b, entry.target);
                }
                named = true;
                TRY(collect_named(b, entry.target, out->paragraph ? &out->paragraph_defaults : NULL,
                                  out->paragraph ? &out->paragraph_composition : NULL,
                                  out->paragraph ? out->paragraph_style : NULL));
                continue;
            }
            if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                argument.kind != LITRYN_AUTHORED_BINDING)
            {
                return structure_error(b, entry.target);
            }
            char key[24] = {0};
            bool key_fits = false;
            TRY(name(b, entry.target, key, sizeof(key), &key_fits));
            const litryn_property_class kind =
                key_fits ? litryn_property_class_of((const unsigned char *)key, strlen(key))
                         : LITRYN_PROPERTY_UNKNOWN;
            if (kind == LITRYN_PROPERTY_BOX && block)
            {
                /* The paragraph box is a \\block's own option (LANGUAGE_12 §3, §6). */
                size_t k = 0;
                while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
                {
                    ++k;
                }
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &value));
                if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || (own_box & (1u << k)))
                {
                    return structure_error(b, entry.target);
                }
                own_box |= 1u << k;
                out->box[k] = value.target;
                out->box_set |= 1u << k;
                continue;
            }
            if (kind == LITRYN_PROPERTY_COUNTER || kind == LITRYN_PROPERTY_BOX ||
                ((kind == LITRYN_PROPERTY_PARAGRAPH || kind == LITRYN_PROPERTY_COMPOSITION) &&
                 !block))
            {
                /* Paragraph and composition properties belong to the structural \\block. */
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (kind == LITRYN_PROPERTY_PARAGRAPH)
            {
                /* Read by the graph as a style's are, applied over the block's style below. */
                own_paragraph_written = true;
                continue;
            }
            if (kind == LITRYN_PROPERTY_COMPOSITION)
            {
                /* A block's composition is its own flat options (amendment 12): the scope's call,
                 * read for its composition-class bindings. */
                out->local_composition = node;
            }
            else
            {
                TRY(collect_property(b, entry, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                                     LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION));
            }
        }
        litryn_publishing_paragraph written;
        if (own_paragraph_written &&
            !litryn_publishing_element_paragraph(b->request->publishing, node, &written))
        {
            return structure_error(b, node);
        }
        for (unsigned field = 0;
             own_paragraph_written && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
        {
            /* The block's own paragraph properties over its style's (LANGUAGE_12 §6 step 1). */
            if (written.specified & (1u << field))
            {
                paragraph_field(&out->paragraph_defaults, &written, field);
            }
        }
        if (litryn_authored_handle_is_valid(out->local_composition))
        {
            if (!b->request->publishing)
            {
                return structure_error(b, node);
            }
            litryn_composition_resolution resolved;
            TRY(litryn_composition_resolve_scope(
                b->result->allocator, b->request->source, b->request->source_id,
                b->request->authored, b->budget, b->request->publishing, b->request->story,
                out->paragraph_style[0] ? out->paragraph_style : NULL, out->local_composition,
                &resolved));
            if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, resolved.subject,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            out->paragraph_composition = resolved.spec;
            bool present = false;
            bool line = false;
            litryn_authored_handle refused;
            TRY(litryn_composition_composer(b->request->source, b->request->source_id,
                                            b->request->authored, b->budget, out->local_composition,
                                            &present, &line, &refused));
            if (litryn_authored_handle_is_valid(refused))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, refused,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (present)
            {
                out->paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_COMPOSER;
                out->paragraph_defaults.line_oriented = line;
            }
        }
        if (out->body_entry == LITRYN_TYPOGRAPHY_NONE)
        {
            return structure_error(b, node);
        }
        litryn_authored_node_info body;
        TRY(litryn_authored_result_node(b->request->authored, out->body, &body));
        if (body.kind != LITRYN_AUTHORED_CONTENT || body.entry_count != 0 ||
            body.reference_count != 0 || own_issue(body))
        {
            return structure_error(b, out->body);
        }
        /* Duplicate contributions are diagnosed by selection before own issues. */
        return LITRYN_OK;
    }
    if (own_issue(info) || info.entry_count != 0 || info.reference_count != 0)
    {
        return structure_error(b, node);
    }
    switch (info.kind)
    {
        case LITRYN_AUTHORED_PARAGRAPH_SEPARATOR:
            /* A row's `|`: what follows is its next cell (LANGUAGE_12 §8). */
            for (unsigned k = 0; b->row && k < b->separator_count; ++k)
            {
                if (litryn_authored_handle_equal(b->separators[k], node))
                {
                    b->cell_ordinal = k + 1;
                }
            }
            return LITRYN_OK;
        case LITRYN_AUTHORED_CONTENT:
        case LITRYN_AUTHORED_PARAGRAPH:
        case LITRYN_AUTHORED_TEXT:
            return LITRYN_OK;
        case LITRYN_AUTHORED_STRONG:
            return append_candidate(b, LITRYN_TYPOGRAPHY_FONT_WEIGHT,
                                    LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION, node, node);
        case LITRYN_AUTHORED_EMPHASIS:
            return append_candidate(b, LITRYN_TYPOGRAPHY_FONT_STYLE,
                                    LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION, node, node);
        case LITRYN_AUTHORED_STRIKE:
            return append_candidate(b, LITRYN_TYPOGRAPHY_TEXT_DECORATION,
                                    LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION, node, node);
        case LITRYN_AUTHORED_MATH:
            /* Inline maths (LANGUAGE_12 §12): an object of its line, in a note's, a table cell's,
             * a heading's or a caption's text as in any paragraph's (a heading's or caption's
             * title carries its notation, which contents entries, running heads and title
             * references set again). A prose script does not hold it yet. */
            for (size_t at = b->parent; at != LITRYN_TYPOGRAPHY_NONE;)
            {
                const litryn_typography_context *c =
                    &((const litryn_typography_context *)b->result->contexts.data)[at];
                if (c->values.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, node,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
                at = c->parent;
            }
            out->math = true;
            return LITRYN_OK;
        case LITRYN_AUTHORED_SUPERSCRIPT:
        case LITRYN_AUTHORED_SUBSCRIPT:
            /* A prose script (LANGUAGE_12 §12): a position its text takes, no property. */
            out->position = info.kind == LITRYN_AUTHORED_SUPERSCRIPT
                                ? LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT
                                : LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT;
            return LITRYN_OK;
        default:
            return structure_error(b, node);
    }
}

/* Precedence is per property on the current extent. Parent inheritance is a
 * fallback, not a second local rank-8 candidate. This gives the documented inner
 * explicit scope relation without source-order tie breaking. */
static litryn_result select_winners(builder *b, size_t winners[LITRYN_TYPOGRAPHY_PROPERTY_COUNT])
{
    const candidate *items = b->candidates.data;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        winners[p] = LITRYN_TYPOGRAPHY_NONE;
        bool conflict = false;
        for (size_t i = 0; i < b->candidates.length; ++i)
        {
            if ((size_t)items[i].property != p)
            {
                continue;
            }
            if (winners[p] == LITRYN_TYPOGRAPHY_NONE || items[i].rank > items[winners[p]].rank)
            {
                winners[p] = i;
                conflict = false;
            }
            else if (items[i].rank == items[winners[p]].rank)
            {
                conflict = true;
            }
        }
        if (conflict)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION, items[winners[p]].supplier,
                          (litryn_typography_property)p);
        }
    }
    return LITRYN_OK;
}

#define FEATURE(name) (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_##name)

/* The shaping features each OpenType property owns, in presentation order from `caps`. */
static const litryn_u64 opentype_owned[] = {FEATURE(SMCP) | FEATURE(C2SC),
                                            FEATURE(LNUM) | FEATURE(ONUM),
                                            FEATURE(PNUM) | FEATURE(TNUM),
                                            FEATURE(LIGA) | FEATURE(CLIG),
                                            FEATURE(DLIG),
                                            FEATURE(KERN),
                                            FEATURE(FRAC),
                                            FEATURE(ORDN),
                                            FEATURE(SWSH),
                                            ((UINT64_C(1) << 20) - 1)
                                                << LITRYN_TYPOGRAPHY_FEATURE_SS01};

/* The features an OpenType property's word (litryn_presentation_choice) turns on and off. */
static void opentype_choice(litryn_typography_property property, unsigned index, litryn_u64 *on,
                            litryn_u64 *off)
{
    static const litryn_u64 words[][3] = {
        {0, FEATURE(SMCP), FEATURE(SMCP) | FEATURE(C2SC)}, /* caps */
        {0, FEATURE(LNUM), FEATURE(ONUM)},                 /* figures */
        {0, FEATURE(PNUM), FEATURE(TNUM)},                 /* figure-spacing */
    };
    *on = *off = 0;
    if (property == LITRYN_TYPOGRAPHY_KERNING)
    {
        *off = index ? FEATURE(KERN) : 0; /* `none` */
    }
    else if (property <= LITRYN_TYPOGRAPHY_FIGURE_SPACING && index < 3)
    {
        *on = words[property - LITRYN_TYPOGRAPHY_CAPS][index];
    }
}

/* A Boolean OpenType property (ligatures, discretionary-ligatures, fractions, ordinals, swash):
 * the features it turns on and off; ligatures are on by the face's default. */
static void opentype_switch(litryn_typography_property property, bool truth, litryn_u64 *on,
                            litryn_u64 *off)
{
    const litryn_u64 owned = opentype_owned[property - LITRYN_TYPOGRAPHY_CAPS];
    *on = property == LITRYN_TYPOGRAPHY_LIGATURES || !truth ? 0 : owned;
    *off = property == LITRYN_TYPOGRAPHY_LIGATURES && !truth ? owned : 0;
}

static void set_features(litryn_typography_values *values, litryn_typography_property property,
                         litryn_u64 on, litryn_u64 off)
{
    const litryn_u64 owned = opentype_owned[property - LITRYN_TYPOGRAPHY_CAPS];
    values->features_on = (values->features_on & ~owned) | on;
    values->features_off = (values->features_off & ~owned) | off;
}

/* One OpenType property (LANGUAGE_12 §6) over the inherited features: the bits it owns are
 * replaced by what its value asks. A value it does not take is refused at the value; `caps: all`
 * (a change of letters, not of glyphs) and `kerning: optical` are not yet available. */
static litryn_result resolve_opentype(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_u64 on = 0, off = 0;
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &v));
    bool valid = false;
    if (item.property == LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
    {
        /* A list of set numbers, 1 to 20: [1, 3]; [] asks for none. */
        valid = v.kind == LITRYN_AUTHORED_SEQUENCE;
        for (size_t i = 0; valid && i < v.entry_count; ++i)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(b->request->authored, item.value, i, &e));
            litryn_quantity_evaluation q;
            TRY(evaluate_named(b, e.target, &q));
            const litryn_quantity_rational *r = &q.value.as.scalar;
            valid = q.outcome == LITRYN_QUANTITY_EVALUATED &&
                    q.value.kind == LITRYN_QUANTITY_SCALAR && !r->negative && r->denominator == 1 &&
                    r->numerator >= 1 && r->numerator <= 20;
            on |= valid ? UINT64_C(1) << (LITRYN_TYPOGRAPHY_FEATURE_SS01 + r->numerator - 1) : 0;
        }
    }
    else if (v.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        /* ligatures, discretionary-ligatures, fractions, ordinals, swash. */
        litryn_u32 truth = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, item.value, &truth));
        valid = item.property >= LITRYN_TYPOGRAPHY_LIGATURES &&
                item.property != LITRYN_TYPOGRAPHY_KERNING;
        opentype_switch(item.property, truth != 0, &on, &off);
    }
    else if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        char word[24] = {0};
        bool fits = false;
        TRY(name(b, item.value, word, sizeof(word), &fits));
        unsigned index = 0;
        valid =
            fits && litryn_presentation_choice(
                        (litryn_presentation_property)(LITRYN_PRESENTATION_CAPS +
                                                       (item.property - LITRYN_TYPOGRAPHY_CAPS)),
                        (const unsigned char *)word, strlen(word), &index);
        if (valid)
        {
            opentype_choice(item.property, index, &on, &off);
        }
    }
    else if (v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL &&
             item.property == LITRYN_TYPOGRAPHY_KERNING)
    {
        litryn_u32 sentinel = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, item.value, &sentinel));
        valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
        opentype_choice(item.property, 1, &on, &off); /* `none` */
    }
    if (!valid)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    set_features(values, item.property, on, off);
    return LITRYN_OK;
}

static litryn_result finish_text(builder *b, size_t start, litryn_authored_handle supplier,
                                 litryn_typography_property property, litryn_typography_text *out)
{
    const size_t length = b->result->text.length - start;
    if (length == 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, supplier, property);
    }
    unsigned char *bytes = (unsigned char *)b->result->text.data + start;
    if (!litryn_presentation_valid_text(bytes, length, true, NULL) ||
        (property == LITRYN_TYPOGRAPHY_LANGUAGE && !litryn_presentation_language(bytes, length)))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, supplier, property);
    }
    b->resolution.work.decoded_bytes += length;
    *out = (litryn_typography_text){.offset = start, .length = length};
    return LITRYN_OK;
}

static litryn_result append_origin(builder *b, litryn_authored_origin origin)
{
    if (origin.length == 0)
    {
        return LITRYN_OK;
    }
    if (origin.length > SIZE_MAX - b->result->text.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t start = b->result->text.length;
    TRY(litryn_vector_reserve(&b->result->text, start + origin.length));
    TRY(copy_origin(b, origin, (unsigned char *)b->result->text.data + start));
    b->result->text.length += origin.length;
    return LITRYN_OK;
}

static litryn_result decode_text(builder *b, candidate item, litryn_typography_text *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    const size_t start = b->result->text.length;
    if (info.kind == LITRYN_AUTHORED_SYMBOL && item.property == LITRYN_TYPOGRAPHY_LANGUAGE)
    {
        litryn_authored_name symbol;
        size_t count;
        TRY(litryn_authored_result_name(b->request->authored, item.value, &symbol));
        TRY(litryn_authored_result_name_segment_count(b->request->authored, symbol, &count));
        if (count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
        litryn_authored_origin origin;
        TRY(litryn_authored_result_name_segment(b->request->authored, symbol, 0, &origin));
        TRY(append_origin(b, origin));
    }
    else if (info.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        bool valid = false;
        size_t source_bytes = 0;
        TRY(litryn_authored_decode_string(b->request->source, b->request->source_id,
                                          b->request->authored, item.value, b->budget,
                                          &b->result->text, &source_bytes, &valid));
        b->resolution.work.source_bytes += source_bytes;
        if (!valid)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
    }
    else
    {
        return refuse(b,
                      info.kind == LITRYN_AUTHORED_LUA
                          ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                          : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    if (info.flags != 0 || info.child_count != 0 || info.entry_count != 0 ||
        info.reference_count != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    return finish_text(b, start, item.value, item.property, out);
}

static litryn_result resolve_length(builder *b, candidate item, litryn_quantity_length value,
                                    litryn_quantity_length basis, litryn_quantity_length *out)
{
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_resolve_em(value, basis, &outcome, out));
    b->resolution.quantity_outcome = outcome;
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b,
                      outcome == LITRYN_QUANTITY_OVERFLOW
                          ? LITRYN_TYPOGRAPHY_OVERFLOW
                          : LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR,
                      item.value, item.property);
    }
    if (out->absolute.numerator == 0 || out->absolute.negative)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    return LITRYN_OK;
}

static litryn_result resolve_size(builder *b, candidate item, litryn_quantity_length basis,
                                  litryn_quantity_length *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    if (info.kind != LITRYN_AUTHORED_NUMBER_LITERAL && info.kind != LITRYN_AUTHORED_UNARY &&
        info.kind != LITRYN_AUTHORED_BINARY &&
        !((info.kind == LITRYN_AUTHORED_SYMBOL ||
           info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION) &&
          b->request->publishing))
    {
        const bool unsupported = info.kind == LITRYN_AUTHORED_LUA ||
                                 (info.kind == LITRYN_AUTHORED_SYMBOL && !b->request->publishing);
        return refuse(b,
                      unsupported ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    litryn_quantity_evaluation evaluated;
    TRY(evaluate_named(b, item.value, &evaluated));
    b->resolution.work.quantity_nodes += evaluated.nodes_visited;
    b->resolution.work.quantity_spelling_bytes += evaluated.spelling_bytes;
    b->resolution.quantity_outcome = evaluated.outcome;
    if (evaluated.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        litryn_typography_outcome outcome = LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE;
        switch (evaluated.outcome)
        {
            case LITRYN_QUANTITY_OVERFLOW:
                outcome = LITRYN_TYPOGRAPHY_OVERFLOW;
                break;
            case LITRYN_QUANTITY_CONTEXT_REQUIRED:
            case LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED:
                outcome = LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR;
                break;
            case LITRYN_QUANTITY_TYPE_ERROR:
                outcome = LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR;
                break;
            case LITRYN_QUANTITY_UNKNOWN_NAME:
            case LITRYN_QUANTITY_INVALID_VALUE:
            case LITRYN_QUANTITY_DIVIDE_BY_ZERO:
                outcome = LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE;
                break;
            default:
                break;
        }
        return refuse(b, outcome, item.value, item.property);
    }
    if (evaluated.value.kind != LITRYN_QUANTITY_LENGTH)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
    }
    return resolve_length(b, item, evaluated.value.as.length, basis, out);
}

/* `tracking` (LANGUAGE_12 §6): fixed letter spacing, an em length of the text's own size, from
 * -0.1em to 1em, kept exact; layout resolves it against each run's size. An absolute length is the
 * wrong kind; zero is none. */
static litryn_result resolve_tracking(builder *b, candidate item, litryn_typography_values *values)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
    if (info.kind != LITRYN_AUTHORED_NUMBER_LITERAL && info.kind != LITRYN_AUTHORED_UNARY &&
        info.kind != LITRYN_AUTHORED_BINARY &&
        !((info.kind == LITRYN_AUTHORED_SYMBOL ||
           info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION) &&
          b->request->publishing))
    {
        return refuse(b,
                      info.kind == LITRYN_AUTHORED_LUA
                          ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                          : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                      item.value, item.property);
    }
    litryn_quantity_evaluation q;
    TRY(evaluate_named(b, item.value, &q));
    b->resolution.work.quantity_nodes += q.nodes_visited;
    b->resolution.work.quantity_spelling_bytes += q.spelling_bytes;
    b->resolution.quantity_outcome = q.outcome;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b,
                      q.outcome == LITRYN_QUANTITY_OVERFLOW
                          ? LITRYN_TYPOGRAPHY_OVERFLOW
                          : (q.outcome == LITRYN_QUANTITY_TYPE_ERROR
                                 ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                                 : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE),
                      item.value, item.property);
    }
    const litryn_quantity_rational em = q.value.as.length.em;
    if (q.value.kind != LITRYN_QUANTITY_LENGTH || q.value.as.length.absolute.numerator != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
    }
    /* -1/10 <= em <= 1. */
    const bool in_range =
        em.numerator == 0 ||
        (em.negative ? em.numerator <= UINT64_MAX / 10 && em.numerator * 10 <= em.denominator
                     : em.numerator <= em.denominator);
    if (!in_range)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    values->tracking = em.numerator ? em : (litryn_quantity_rational){0};
    return LITRYN_OK;
}

/* A typed OpenType property (a library's style, Lua): its word, Boolean or sets, as source's. */
static litryn_result apply_typed_opentype(candidate item, litryn_typography_values *values)
{
    litryn_u64 on = 0, off = 0;
    if (item.property == LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
    {
        on = (litryn_u64)(item.typed.as.choice & ((1u << 20) - 1u))
             << LITRYN_TYPOGRAPHY_FEATURE_SS01;
    }
    else if (item.property <= LITRYN_TYPOGRAPHY_FIGURE_SPACING ||
             item.property == LITRYN_TYPOGRAPHY_KERNING)
    {
        opentype_choice(item.property, item.typed.as.choice, &on, &off);
    }
    else
    {
        opentype_switch(item.property, item.typed.as.boolean, &on, &off);
    }
    set_features(values, item.property, on, off);
    return LITRYN_OK;
}

/* A library's ink as the document's: its spot ink is the document's ink of its name, which the
 * graph added from the library (merge_library). */
static litryn_result keep_gradient(builder *b, const litryn_gradient *read,
                                   litryn_typography_context *context);

/* Text's colour as a gradient (LANGUAGE_12 §5), in place or by a `\\let` gradient's name: kept
 * once in the result (values.gradient), its first stop previewing it and printing as its ink,
 * without the built-in black's overprint (a gradient is never that black). *gradient false, and
 * nothing set, when the value is no gradient; a gradient written wrongly is refused. */
static litryn_result text_gradient(builder *b, const candidate *item,
                                   litryn_typography_context *context, bool *gradient)
{
    *gradient = false;
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_gradient read = {0};
    litryn_color_evaluation col = {0};
    TRY(litryn_gradient_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                                 b->request->authored, item->value, names ? &scope.gradients : NULL,
                                 names ? &scope.colors : NULL, names, b->budget, &read, &col));
    if (col.outcome == LITRYN_COLOR_INVALID)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, col.at, item->property);
    }
    if (col.outcome != LITRYN_COLOR_EVALUATED || !read.count)
    {
        return LITRYN_OK;
    }
    *gradient = true;
    return keep_gradient(b, &read, context);
}

/* The text's colour is `read`, kept once in the result (values.gradient), its first stop
 * previewing it and printing as its ink, never the built-in black's overprint. */
static litryn_result keep_gradient(builder *b, const litryn_gradient *read,
                                   litryn_typography_context *context)
{
    size_t at = 0;
    const litryn_gradient *kept = b->result->gradients.data;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, b->result->gradients.length + 1));
    while (at < b->result->gradients.length && !litryn_gradient_equal(&kept[at], read))
    {
        ++at;
    }
    if (at == b->result->gradients.length)
    {
        if (at >= UINT32_MAX - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&b->result->gradients, read, 1));
    }
    context->values.gradient = (litryn_u32)at + 1;
    context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | (read->rgb[0] & 0xffffffu);
    context->values.ink = read->ink[0];
    context->values.ink.flags = (unsigned char)(context->values.ink.flags & ~LITRYN_INK_BLACK);
    return LITRYN_OK;
}

static litryn_result library_ink(builder *b, litryn_authored_handle subject,
                                 const litryn_library_paint *paint, litryn_ink *out)
{
    *out = paint->ink;
    if (paint->ink.space != LITRYN_INK_SPOT)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, subject);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.spot_count));
    for (size_t i = 0; i < view.spot_count; ++i)
    {
        if (!strcmp(view.spots[i].name, paint->spot))
        {
            out->spot = (litryn_u32)i;
            return LITRYN_OK;
        }
    }
    return structure_error(b, subject);
}

/* A generated colour given by name (`doc.color{color = 'rust'}`): a built-in, or the document's
 * `\\let` colour of that name, of any space, printing as its ink, or gradient, painting the text as
 * source's `color:` does; any other name is refused. */
static litryn_result named_text_color(builder *b, candidate item,
                                      litryn_typography_context *context)
{
    char name[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (item.typed.as.text.length >= sizeof(name))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
    }
    memcpy(name, item.typed.as.text.data, item.typed.as.text.length);
    litryn_u32 rgb = 0;
    litryn_ink ink = {0};
    if (!litryn_color_builtin(name, &rgb, &ink))
    {
        litryn_publishing_view view;
        if (!b->request->publishing ||
            litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value, item.property);
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.value_count + view.field_count));
        const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
        if (v && v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
        {
            return keep_gradient(b, &v->gradient, context); /* `color = 'tide'`, a gradient. */
        }
        if (!v || v->kind != LITRYN_PUBLISHING_VALUE_COLOR)
        {
            return refuse(b,
                          v ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR
                            : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                          item.value, item.property);
        }
        rgb = v->rgb;
        ink = v->ink;
    }
    context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | rgb;
    context->values.gradient = 0;
    context->values.ink = ink;
    return LITRYN_OK;
}

/* A name Lua's text stroke gives (litryn_content_property.stroke): a built-in colour or the
 * document's `\\let` colour, as a paint's name reads, or, where `line` (the whole stroke), a
 * `\\let` line whose parts are a text stroke's (resolve_text_stroke); `out` its paint resolved. */
static litryn_result stroke_named(builder *b, const candidate *item, bool line,
                                  litryn_line_value *out)
{
    enum
    {
        TEXT_STROKE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN
    };

    char name[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (item->typed.as.text.length >= sizeof(name))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    memcpy(name, item->typed.as.text.data, item->typed.as.text.length);
    *out = (litryn_line_value){.written = LITRYN_LINE_PAINT, .painted = true};
    if (litryn_color_builtin(name, &out->rgb, &out->ink))
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item->value, item->property);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = graph_value(&view, name, strlen(name));
    if (v && v->kind == LITRYN_PUBLISHING_VALUE_COLOR)
    {
        out->rgb = v->rgb;
        out->ink = v->ink;
        return LITRYN_OK;
    }
    if (v && line && v->kind == LITRYN_PUBLISHING_VALUE_LINE &&
        !(v->line.written & ~(unsigned)TEXT_STROKE) &&
        (!(v->line.written & LITRYN_LINE_PAINT) || v->line.painted))
    {
        *out = v->line;
        return LITRYN_OK;
    }
    return refuse(
        b, v ? LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
        item->value, item->property);
}

/* Lua's text stroke (litryn_content_property.stroke): `none`, a name, or a line record merging by
 * part with the stroke it overrides, as source's `text-stroke:` (resolve_text_stroke). */
static litryn_result lua_text_stroke(builder *b, const candidate *item,
                                     litryn_typography_context *context)
{
    const litryn_content_property *p = &item->typed;
    if (!p->named && !p->stroke.written)
    {
        context->values.stroked = false;
        context->values.text_stroke = (litryn_typography_line){0};
        return LITRYN_OK;
    }
    litryn_line_value line = {0};
    if (!p->stroke.written)
    {
        TRY(stroke_named(b, item, true, &line));
    }
    else if (p->stroke.written & LITRYN_CONTENT_STROKE_PAINT)
    {
        if (p->named)
        {
            TRY(stroke_named(b, item, false, &line));
        }
        else
        {
            line = (litryn_line_value){.written = LITRYN_LINE_PAINT,
                                       .painted = true,
                                       .rgb = p->stroke.color & UINT32_C(0xffffff)};
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (p->stroke.written & LITRYN_CONTENT_STROKE_WIDTH)
    {
        line.written |= LITRYN_LINE_WIDTH;
        line.width = p->stroke.width;
    }
    if (p->stroke.written & LITRYN_CONTENT_STROKE_JOIN)
    {
        line.written |= LITRYN_LINE_JOIN;
        line.join = p->stroke.join;
    }
    merge_text_stroke(context, &line);
    return LITRYN_OK;
}

static litryn_result apply_winner(builder *b, candidate item, size_t parent,
                                  litryn_typography_context *context)
{
    litryn_typography_provenance *provenance = &context->properties[item.property];
    *provenance = (litryn_typography_provenance){.owner = b->owner,
                                                 .property_index = item.property_index,
                                                 .route = LITRYN_TYPOGRAPHY_LOCAL,
                                                 .rank = item.rank,
                                                 .contribution = item.kind,
                                                 .inherited_context = LITRYN_TYPOGRAPHY_NONE,
                                                 .basis_context = LITRYN_TYPOGRAPHY_NONE,
                                                 .supplier = item.supplier,
                                                 .value = item.value,
                                                 .has_origin = true};
    provenance->configuration = litryn_authored_handle_null();
    provenance->style_binding = litryn_authored_handle_null();
    provenance->style_value = litryn_authored_handle_null();
    if (item.kind == LITRYN_TYPOGRAPHY_DOCUMENT_CONTRIBUTION)
    {
        provenance->configuration = b->configuration;
        provenance->style_binding = b->style_binding;
        provenance->style_value = b->style_value;
    }
    provenance->has_origin = !item.native;
    if (!item.native)
    {
        TRY(whole(b, item.value, &provenance->origin));
    }
    if (item.kind == LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION)
    {
        context->values.weight = LITRYN_TYPOGRAPHY_BOLD;
    }
    else if (item.kind == LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION)
    {
        context->values.style = LITRYN_TYPOGRAPHY_ITALIC;
    }
    else if (item.kind == LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION)
    {
        set_line(context, LITRYN_TYPOGRAPHY_STRIKE_LINE, true); /* \\strike is `strike: true`. */
    }
    else
    {
        if (item.native && item.property >= LITRYN_TYPOGRAPHY_CAPS &&
            item.property <= LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
        {
            return apply_typed_opentype(item, &context->values);
        }
        if (item.native)
        {
            if (item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY ||
                item.property == LITRYN_TYPOGRAPHY_LANGUAGE ||
                item.property == LITRYN_TYPOGRAPHY_MATH_FONT)
            {
                const size_t start = b->result->text.length;
                TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES,
                                       item.typed.as.text.length));
                TRY(litryn_vector_append(&b->result->text, item.typed.as.text.data,
                                         item.typed.as.text.length));
                litryn_typography_text *destination =
                    item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY ? &context->values.font_family
                    : item.property == LITRYN_TYPOGRAPHY_LANGUAGE  ? &context->values.language
                                                                   : &context->values.math_font;
                TRY(finish_text(b, start, item.value, item.property, destination));
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TRACKING)
            {
                const litryn_quantity_rational em = item.typed.as.size.as.length.em;
                context->values.tracking = em.numerator ? em : (litryn_quantity_rational){0};
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_SIZE)
            {
                const litryn_quantity_length basis =
                    ((const litryn_typography_context *)b->result->contexts.data)[parent]
                        .values.font_size;
                TRY(resolve_length(b, item, item.typed.as.size.as.length, basis,
                                   &context->values.font_size));
                provenance->basis_context = parent;
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR && item.typed.named)
            {
                /* Lua's colour by name, as a paint's name reads: its preview and its ink. */
                TRY(named_text_color(b, item, context));
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR)
            {
                /* A typed colour: Lua's is an sRGB record; a library's style's prints as it says.
                 */
                context->values.color = item.typed.as.color;
                context->values.ink = (litryn_ink){0};
                context->values.gradient = 0;
                if (item.library && item.library->gradient.count)
                {
                    /* A library's gradient, each spot stop's ink found by its name. */
                    litryn_gradient read = item.library->gradient;
                    for (size_t k = 0; k < read.count; ++k)
                    {
                        litryn_library_paint stop = {.ink = read.ink[k]};
                        memcpy(stop.spot, item.library->gradient_spot[k], sizeof(stop.spot));
                        TRY(library_ink(b, item.supplier, &stop, &read.ink[k]));
                    }
                    TRY(keep_gradient(b, &read, context));
                }
                else if (item.library)
                {
                    TRY(library_ink(b, item.supplier, &item.library->color, &context->values.ink));
                }
            }
            else if (item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                     item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                     item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE)
            {
                const size_t at = item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE  ? 0
                                  : item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ? 1
                                                                                     : 2;
                if (item.library && item.library->lined[at])
                {
                    /* A library's style's line, its paint's ink as the document's. */
                    litryn_line_value line = item.library->lines[at];
                    TRY(library_ink(b, item.supplier, &item.library->line_paint[at], &line.ink));
                    return merge_text_line(b, &item, context, &line);
                }
                set_line(context, item.property, item.typed.as.boolean);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_TEXT_STROKE)
            {
                /* A library's style's stroke, its paint's ink as the document's, or its `none`;
                 * Lua's as source's. */
                if (item.library && item.library->lined[3])
                {
                    litryn_line_value line = item.library->lines[3];
                    TRY(library_ink(b, item.supplier, &item.library->line_paint[3], &line.ink));
                    merge_text_stroke(context, &line);
                }
                else if (!item.library)
                {
                    TRY(lua_text_stroke(b, &item, context));
                }
                else
                {
                    context->values.stroked = false;
                    context->values.text_stroke = (litryn_typography_line){0};
                }
            }
            else if (item.property == LITRYN_TYPOGRAPHY_OVERPRINT)
            {
                /* A library's style's word, 0 to 3 for `none`, `fill`, `stroke` and `both`. */
                context->values.overprint =
                    (unsigned char)(LITRYN_TYPOGRAPHY_OVERPRINT_NONE + item.typed.as.choice);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
            {
                context->values.weight = item.typed.as.boolean ? LITRYN_TYPOGRAPHY_BOLD
                                                               : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
            }
            else
            {
                context->values.style = item.typed.as.boolean ? LITRYN_TYPOGRAPHY_ITALIC
                                                              : LITRYN_TYPOGRAPHY_NORMAL_STYLE;
            }
            return LITRYN_OK;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(b->request->authored, item.supplier, &info));
        if (own_issue(info))
        {
            return structure_error(b, item.supplier);
        }
        if (item.property == LITRYN_TYPOGRAPHY_TRACKING)
        {
            TRY(resolve_tracking(b, item, &context->values));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_MATH_FONT)
        {
            /* A family name, as `font-family`; shaping finds its face (LANGUAGE_12 §12). */
            TRY(decode_text(b, item, &context->values.math_font));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_TEXT_STROKE)
        {
            TRY(resolve_text_stroke(b, &item, context));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else if (item.property == LITRYN_TYPOGRAPHY_OVERPRINT)
        {
            /* `none`, `fill`, `stroke` or `both`, as a drawn shape's (LANGUAGE_12 §5). */
            bool none = false;
            TRY(box_none(b, item.value, &none));
            char word[8] = {0};
            bool fits = false;
            TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
            if (!none && info.kind == LITRYN_AUTHORED_SYMBOL)
            {
                TRY(name(b, item.value, word, sizeof(word), &fits));
            }
            const unsigned char read = none                    ? LITRYN_TYPOGRAPHY_OVERPRINT_NONE
                                       : !fits                 ? LITRYN_TYPOGRAPHY_OVERPRINT_UNSET
                                       : !strcmp(word, "fill") ? LITRYN_TYPOGRAPHY_OVERPRINT_FILL
                                       : !strcmp(word, "stroke")
                                           ? LITRYN_TYPOGRAPHY_OVERPRINT_STROKE
                                       : !strcmp(word, "both") ? LITRYN_TYPOGRAPHY_OVERPRINT_BOTH
                                                               : LITRYN_TYPOGRAPHY_OVERPRINT_UNSET;
            if (read == LITRYN_TYPOGRAPHY_OVERPRINT_UNSET)
            {
                return refuse(b,
                              none || info.kind == LITRYN_AUTHORED_SYMBOL
                                  ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              item.value, item.property);
            }
            context->values.overprint = read;
        }
        else if (item.property >= LITRYN_TYPOGRAPHY_CAPS &&
                 item.property <= LITRYN_TYPOGRAPHY_STYLISTIC_SETS)
        {
            TRY(resolve_opentype(b, item, &context->values));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_FAMILY)
        {
            TRY(decode_text(b, item, &context->values.font_family));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_LANGUAGE)
        {
            TRY(decode_text(b, item, &context->values.language));
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_SIZE)
        {
            const litryn_typography_context *ancestor =
                &((const litryn_typography_context *)b->result->contexts.data)[parent];
            TRY(resolve_size(b, item, ancestor->values.font_size, &context->values.font_size));
            provenance->basis_context = parent;
        }
        else if (item.property == LITRYN_TYPOGRAPHY_TEXT_COLOR)
        {
            /* Any colour value (LANGUAGE_12 §5): a record, a built-in, a `\\let` colour, a tint,
             * or a gradient (text_gradient). */
            bool gradient = false;
            TRY(text_gradient(b, &item, context, &gradient));
            if (gradient || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            litryn_publishing_names scope;
            const litryn_quantity_names *names =
                litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                             b->request->source_id, b->request->authored);
            litryn_color_evaluation col;
            TRY(litryn_color_evaluate(b->result->allocator, b->request->source,
                                      b->request->source_id, b->request->authored, item.value,
                                      names ? &scope.colors : NULL, names, b->budget, &col));
            if (col.outcome != LITRYN_COLOR_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              col.outcome == LITRYN_COLOR_INVALID ? col.at : item.value,
                              item.property);
            }
            context->values.color = LITRYN_TYPOGRAPHY_COLOR_SET | col.rgb;
            context->values.ink = col.ink;
            context->values.gradient = 0;
        }
        else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
        {
            /* 400 or 700 until variable fonts (amendment 12). */
            litryn_quantity_evaluation q;
            TRY(evaluate_named(b, item.value, &q));
            const litryn_quantity_rational *r = &q.value.as.scalar;
            if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, item.value, item.property);
            }
            if (r->negative || r->denominator != 1 || (r->numerator != 400 && r->numerator != 700))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, item.value,
                              item.property);
            }
            context->values.weight =
                r->numerator == 700 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
        }
        else if ((item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                  item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                  item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE) &&
                 litryn_authored_result_node(b->request->authored, item.value, &info) ==
                     LITRYN_OK &&
                 info.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL && info.kind != LITRYN_AUTHORED_LUA)
        {
            TRY(resolve_text_line(b, &item, context));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        else
        {
            TRY(litryn_authored_result_node(b->request->authored, item.value, &info));
            if (info.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
            {
                return refuse(b,
                              info.kind == LITRYN_AUTHORED_LUA
                                  ? LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE
                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR,
                              item.value, item.property);
            }
            if (info.flags != 0)
            {
                return structure_error(b, item.value);
            }
            litryn_u32 value;
            TRY(litryn_authored_result_scalar(b->request->authored, item.value, &value));
            if (value > 1)
            {
                return structure_error(b, item.value);
            }
            if (item.property == LITRYN_TYPOGRAPHY_UNDERLINE_LINE ||
                item.property == LITRYN_TYPOGRAPHY_OVERLINE_LINE ||
                item.property == LITRYN_TYPOGRAPHY_STRIKE_LINE)
            {
                set_line(context, item.property, value != 0);
            }
            else if (item.property == LITRYN_TYPOGRAPHY_FONT_WEIGHT)
            {
                context->values.weight =
                    value ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
            }
            else
            {
                context->values.style =
                    value ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE;
            }
        }
    }
    return LITRYN_OK;
}

/* Text in a gradient (LANGUAGE_12 §5) draws no line in its own colour: an underline, overline or
 * strike drawn as the face's in the text's colour, or a text-stroke without its own paint, is
 * refused (LITRYN_TYPOGRAPHY_GRADIENT_LINE) where this context writes the colour or that line;
 * a conflict both inherit was refused where it arose. */
static litryn_result gradient_lines(builder *b, const size_t *winners,
                                    const litryn_typography_context *context)
{
    const litryn_typography_values *v = &context->values;
    if (!v->gradient)
    {
        return LITRYN_OK;
    }
    static const litryn_typography_property lines[] = {
        LITRYN_TYPOGRAPHY_UNDERLINE_LINE, LITRYN_TYPOGRAPHY_OVERLINE_LINE,
        LITRYN_TYPOGRAPHY_STRIKE_LINE, LITRYN_TYPOGRAPHY_TEXT_STROKE};
    const litryn_typography_line *drawn[] = {&v->underline, &v->overline, &v->strike,
                                             &v->text_stroke};
    const bool on[] = {(v->decoration & line_bit(LITRYN_TYPOGRAPHY_UNDERLINE_LINE)) != 0,
                       (v->decoration & line_bit(LITRYN_TYPOGRAPHY_OVERLINE_LINE)) != 0,
                       (v->decoration & line_bit(LITRYN_TYPOGRAPHY_STRIKE_LINE)) != 0, v->stroked};
    const candidate *items = b->candidates.data;
    for (size_t k = 0; k < sizeof(lines) / sizeof(*lines); ++k)
    {
        if (!on[k] || drawn[k]->color)
        {
            continue;
        }
        const size_t at = winners[lines[k]] != LITRYN_TYPOGRAPHY_NONE
                              ? winners[lines[k]]
                              : winners[LITRYN_TYPOGRAPHY_TEXT_COLOR];
        if (at == LITRYN_TYPOGRAPHY_NONE)
        {
            continue;
        }
        const candidate *item = &items[at];
        return refuse(b, LITRYN_TYPOGRAPHY_GRADIENT_LINE,
                      litryn_authored_handle_is_valid(item->value) ? item->value : item->supplier,
                      item->property);
    }
    return LITRYN_OK;
}

static litryn_result append_context(builder *b, litryn_authored_handle node, size_t parent,
                                    bool invalid_owner, size_t *out_context)
{
    size_t winners[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    TRY(select_winners(b, winners));
    if (invalid_owner)
    {
        return structure_error(b, node);
    }
    litryn_typography_context context =
        ((const litryn_typography_context *)b->result->contexts.data)[parent];
    context.owner = node;
    context.identity = b->owner;
    context.parent = parent;
    context.table_ordinal = context.table_kind > 1 ? cell_ordinal(b) : 0;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        context.properties[p].route = LITRYN_TYPOGRAPHY_INHERITED;
        context.properties[p].inherited_context = parent;
        if (winners[p] != LITRYN_TYPOGRAPHY_NONE)
        {
            const candidate item = ((const candidate *)b->candidates.data)[winners[p]];
            TRY(apply_winner(b, item, parent, &context));
        }
    }
    TRY(gradient_lines(b, winners, &context));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    *out_context = b->result->contexts.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->contexts, &context, 1));
    ++b->resolution.work.contexts;
    return LITRYN_OK;
}

/* What authored and generated constructs share once their shape is known: nesting, the exact
 * indent step, heading role defaults, and the context with its paragraph scope. */
/* A paragraph property its own styles leave unset is the enclosing text element's, and at the
 * root the document style's (LANGUAGE_12 §6, resolution step 4): every paragraph field but the
 * first-line style, which never inherits (the paragraph box is no field and never inherits). */
static void inherit_paragraph(litryn_publishing_paragraph *into,
                              const litryn_publishing_paragraph *from, bool start_indent)
{
    for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
    {
        const unsigned bit = 1u << field;
        if (field == LITRYN_PUBLISHING_FIRST_LINE_STYLE || field == LITRYN_PUBLISHING_MARKER ||
            (field == LITRYN_PUBLISHING_START_INDENT && !start_indent) ||
            !(from->specified & bit) || (into->specified & bit))
        {
            continue;
        }
        paragraph_field(into, from, field);
        into->specified |= bit;
    }
}

static litryn_result finish_context(builder *b, litryn_authored_handle node, size_t parent,
                                    shape *out_shape, size_t *out_context)
{
    const litryn_typography_context parent_context =
        ((const litryn_typography_context *)b->result->contexts.data)[parent];
    if (out_shape->paragraph && parent_context.paragraph_scope && !parent_context.list_item &&
        !parent_context.container)
    {
        return structure_error(b, node);
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* Exact indent: the enclosing item's plus a declared or native default step. */
        const unsigned bit = 1u << LITRYN_PUBLISHING_START_INDENT;
        litryn_quantity_length own = out_shape->paragraph_defaults.start_indent;
        if (out_shape->list_item && !(out_shape->paragraph_defaults.specified & bit))
        {
            own = (litryn_quantity_length){.absolute = {1, 4, false}, .em = {0, 1, false}};
        }
        else if (parent_context.list_item && !(out_shape->paragraph_defaults.specified & bit))
        {
            /* Unset is no quantity: a scope of its own in an item (an equation, a verbatim
             * listing, a \block) adds nothing to the item's indent. */
            own = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        }
        if (parent_context.list_item)
        {
            const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = own};
            const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length = parent_context.paragraph_defaults.start_indent};
            litryn_quantity sum;
            litryn_quantity_outcome outcome;
            TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
            if (outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            own = sum.as.length;
        }
        out_shape->paragraph_defaults.start_indent = own;
        if (own.absolute.numerator)
        {
            out_shape->paragraph_defaults.specified |= bit;
        }
        /* What its own styles leave unset it takes from the enclosing scope; a list item's start
         * indent is the sum above. A table's rows and cells take theirs below. */
        if (!out_shape->table_kind)
        {
            inherit_paragraph(&out_shape->paragraph_defaults, &parent_context.paragraph_defaults,
                              !out_shape->list_item && !parent_context.list_item);
            own = out_shape->paragraph_defaults.start_indent;
        }
        /* A hanging first line stops at the start edge (LANGUAGE_12 §4): its first indent is
         * never more negative than the start indent it hangs into. A drop cap's paragraph takes
         * no first indent. */
        const litryn_publishing_paragraph *d = &out_shape->paragraph_defaults;
        const litryn_quantity_length first = d->first_indent;
        if ((d->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) && first.absolute.negative &&
            first.absolute.numerator &&
            !((d->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && d->drop_cap))
        {
            /* No start indent (an unset one is no valid quantity) leaves nothing to hang into. */
            bool past = !own.absolute.numerator;
            if (!past)
            {
                const litryn_quantity x = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = own};
                const litryn_quantity y = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = first};
                litryn_quantity sum;
                litryn_quantity_outcome outcome;
                TRY(litryn_quantity_binary(x, y, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum));
                past = outcome != LITRYN_QUANTITY_EVALUATED || sum.as.length.absolute.negative;
            }
            if (past)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INDENT_PAST_EDGE, node,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
    }
    if (out_shape->table_kind && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* A table holds no table (not yet set), and its rows and cells take the paragraph
         * properties of what encloses them where their own styles set none. */
        if (out_shape->table_kind == 1 && parent_context.table_kind > 1)
        {
            return structure_error(b, node);
        }
        if (out_shape->table_kind > 1)
        {
            for (unsigned field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++field)
            {
                const unsigned bit = 1u << field;
                if ((parent_context.paragraph_defaults.specified & bit) &&
                    !(out_shape->paragraph_defaults.specified & bit))
                {
                    paragraph_field(&out_shape->paragraph_defaults,
                                    &parent_context.paragraph_defaults, field);
                    out_shape->paragraph_defaults.specified |= bit;
                }
            }
        }
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* Its paragraph box (LANGUAGE_12 §6): its own, or the enclosing scope's, which a block
         * with a box draws around all of it. A box inside another box is not yet drawn, nor one
         * in a table, whose own boxes are its table's, rows' and cells'. */
        out_shape->paragraph_defaults.box =
            out_shape->table_kind ? 0 : parent_context.paragraph_defaults.box;
        if (out_shape->box_set)
        {
            if (parent_context.paragraph_defaults.box || parent_context.table_kind > 1)
            {
                return structure_error(b, node);
            }
            litryn_paragraph_box box;
            TRY(box_read(b, out_shape, &box));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&b->result->boxes, &box, 1));
            out_shape->paragraph_defaults.box = b->result->boxes.length;
        }
    }
    if (out_shape->heading_default && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(heading_defaults(b, out_shape->heading_level, parent, node, out_shape->heading_set));
    }
    if (out_shape->position && parent_context.values.position)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_NESTED_SCRIPT, node, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(append_context(b, node, parent, own_issue(out_shape->info), out_context));
    if (out_shape->position)
    {
        ((litryn_typography_context *)b->result->contexts.data)[*out_context].values.position =
            out_shape->position;
    }
    /* Its first-line twin (litryn_typography_context.first_line): an inline context's own
     * properties, the candidates just applied, over its parent's twin. */
    ((litryn_typography_context *)b->result->contexts.data)[*out_context].first_line = 0;
    if (!out_shape->paragraph && parent_context.first_line &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        size_t twin;
        TRY(append_context(b, node, parent_context.first_line - 1, false, &twin));
        litryn_typography_context *contexts = b->result->contexts.data;
        contexts[*out_context].first_line = twin + 1;
        contexts[twin].values.position = contexts[*out_context].values.position;
    }
    if (out_shape->paragraph)
    {
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->contexts.data)[*out_context];
        context->paragraph_scope = *out_context;
        context->paragraph_defaults = out_shape->paragraph_defaults;
        context->paragraph_composition = out_shape->paragraph_composition;
        memcpy(context->paragraph_style, out_shape->paragraph_style,
               sizeof(context->paragraph_style));
        context->local_composition = out_shape->local_composition;
        context->list_item = out_shape->list_item;
        context->container = out_shape->container;
    }
    ((litryn_typography_context *)b->result->contexts.data)[*out_context].inner_block =
        out_shape->list ||
        (out_shape->figure && !(out_shape->object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED)) ||
        out_shape->equation || out_shape->table_kind == 1 ||
        out_shape->literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING ||
        out_shape->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE;
    if (out_shape->table_kind)
    {
        /* A table's own scope is outside its rows; a row's or cell's is its part. */
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->contexts.data)[*out_context];
        context->table_kind = out_shape->table_kind;
        context->table_at =
            out_shape->table_kind == 1 ? (uint32_t)(b->table + 1) : out_shape->table_part;
        context->table_ordinal = out_shape->table_kind > 1 ? cell_ordinal(b) : 0;
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)))
    {
        /* Its first line's style (LANGUAGE_12 §4): the scope's twin, its text with that style's
         * text properties over it; the scope's inline contexts make theirs from it. */
        litryn_vector_clear(&b->candidates);
        TRY(collect_named_id(b, out_shape->paragraph_defaults.first_line_style, node, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        size_t twin;
        TRY(append_context(b, node, *out_context, false, &twin));
        litryn_typography_context *contexts = b->result->contexts.data;
        contexts[*out_context].paragraph_defaults.first_line_context = twin + 1;
        contexts[*out_context].first_line = twin + 1;
        contexts[twin].paragraph_defaults = contexts[*out_context].paragraph_defaults;
        contexts[twin].first_line = 0;
    }
    if (out_shape->paragraph && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        (out_shape->paragraph_defaults.specified & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE)))
    {
        /* Its drop cap's style (LANGUAGE_12 §4): a context of the scope's text with that
         * style's text properties over it, which the cap letters take; over the first line's,
         * which holds the cap, when the scope has one. */
        litryn_vector_clear(&b->candidates);
        TRY(collect_named_id(b, out_shape->paragraph_defaults.drop_cap_style, node, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        const size_t first_line =
            ((const litryn_typography_context *)b->result->contexts.data)[*out_context].first_line;
        size_t cap;
        TRY(append_context(b, node, first_line ? first_line - 1 : *out_context, false, &cap));
        litryn_typography_context *scope =
            &((litryn_typography_context *)b->result->contexts.data)[*out_context];
        scope->paragraph_defaults.drop_cap_context = cap + 1;
        litryn_typography_context *cap_context =
            &((litryn_typography_context *)b->result->contexts.data)[cap];
        cap_context->paragraph_defaults = scope->paragraph_defaults;
        cap_context->first_line = 0;
        if (scope->first_line)
        {
            ((litryn_typography_context *)b->result->contexts.data)[scope->first_line - 1]
                .paragraph_defaults.drop_cap_context = cap + 1;
        }
    }
    /* A context starts as a copy of its parent's; the structure it stands for is its own. */
    ((litryn_typography_context *)b->result->contexts.data)[*out_context].semantic =
        LITRYN_TYPOGRAPHY_SEMANTIC_NONE;
    if (out_shape->semantic)
    {
        const size_t at = b->result->text.length;
        if (out_shape->semantic_text_length)
        {
            TRY(litryn_vector_append(&b->result->text, out_shape->semantic_text,
                                     out_shape->semantic_text_length));
        }
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->contexts.data)[*out_context];
        context->semantic = out_shape->semantic;
        memcpy(context->semantic_label, out_shape->semantic_label, sizeof(context->semantic_label));
        context->semantic_text = at;
        context->semantic_text_length = out_shape->semantic_text_length;
        context->semantic_has_text = out_shape->semantic_text != NULL;
    }
    if (out_shape->list)
    {
        litryn_typography_context *context =
            &((litryn_typography_context *)b->result->contexts.data)[*out_context];
        context->list_depth = parent_context.list_depth + 1;
        context->list_ordered = out_shape->list_ordered;
        context->list_start = out_shape->list_start;
        context->list_native = out_shape->list_native;
    }
    if (out_shape->labelled)
    {
        memcpy(((litryn_typography_context *)b->result->contexts.data)[*out_context].item_label,
               out_shape->label, sizeof(out_shape->label));
    }
    if (out_shape->literal != LITRYN_TYPOGRAPHY_LITERAL_NONE)
    {
        ((litryn_typography_context *)b->result->contexts.data)[*out_context].literal =
            out_shape->literal;
    }
    if (out_shape->nobreak)
    {
        ((litryn_typography_context *)b->result->contexts.data)[*out_context].nobreak = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_build_authored(builder *b, litryn_authored_handle node,
                                               size_t parent, shape *out_shape, size_t *out_context)
{
    if (b->budget == NULL)
    {
        b->owner = (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED,
                                       .occurrence = b->result->contexts.length};
    }
    b->shape = out_shape;
    b->parent = parent;
    TRY(collect(b, node, out_shape));
    b->shape = NULL;
    if (litryn_authored_handle_equal(node, b->root_content))
    {
        TRY(collect_defaults(b));
        if (b->request->publishing)
        {
            litryn_publishing_view view;
            TRY(litryn_publishing_get(b->request->publishing, &view));
            const litryn_publishing_story *story = &view.stories[b->request->story];
            /* The document style's paragraph properties are the root of paragraph inheritance
             * (LANGUAGE_12 §6): the story's, as the graph resolved them from it. */
            inherit_paragraph(&out_shape->paragraph_defaults, &story->paragraph, true);
            if (story->style != SIZE_MAX)
            {
                /* Resolve authored document defaults before the story scope.
                 * This presentation-only context supplies em/inheritance;
                 * it adds no occurrence or independent editing authority. */
                size_t defaults;
                TRY(append_context(b, b->configuration, parent, false, &defaults));
                parent = defaults;
                litryn_vector_clear(&b->candidates);
                TRY(collect_named_id(b, story->style_id, story->body, NULL));
            }
        }
    }
    TRY(finish_context(b, node, parent, out_shape, out_context));
    if (litryn_authored_handle_equal(node, b->root_content) && !out_shape->paragraph &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* The root's text outside any block takes them too (litryn_text_flow paragraph scope 0). */
        ((litryn_typography_context *)b->result->contexts.data)[*out_context].paragraph_defaults =
            out_shape->paragraph_defaults;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_build_baseline(builder *b)
{
    const litryn_typography_baseline *input = &b->request->baseline;
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_typography_context context = {.identity = {.domain = LITRYN_FLOW_BASELINE},
                                         .owner = none,
                                         .parent = LITRYN_TYPOGRAPHY_NONE};
    litryn_typography_values *values = &context.values;
    size_t start = b->result->text.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, input->font_family_length));
    TRY(litryn_vector_append(&b->result->text, input->font_family, input->font_family_length));
    TRY(finish_text(b, start, none, LITRYN_TYPOGRAPHY_FONT_FAMILY, &values->font_family));
    start = b->result->text.length;
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, input->language_length));
    TRY(litryn_vector_append(&b->result->text, input->language, input->language_length));
    TRY(finish_text(b, start, none, LITRYN_TYPOGRAPHY_LANGUAGE, &values->language));
    const litryn_quantity quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = input->font_size};
    bool equal;
    if (litryn_quantity_equal(quantity, quantity, &equal) != LITRYN_OK ||
        input->font_size.em.numerator != 0 || input->font_size.absolute.numerator == 0 ||
        input->font_size.absolute.negative)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_SIZE);
    }
    if (input->weight != LITRYN_TYPOGRAPHY_NORMAL_WEIGHT && input->weight != LITRYN_TYPOGRAPHY_BOLD)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_WEIGHT);
    }
    if (input->style != LITRYN_TYPOGRAPHY_NORMAL_STYLE && input->style != LITRYN_TYPOGRAPHY_ITALIC)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_FONT_STYLE);
    }
    if ((input->decoration & ~(LITRYN_TYPOGRAPHY_STRIKE | LITRYN_TYPOGRAPHY_UNDERLINE |
                               LITRYN_TYPOGRAPHY_OVERLINE)) != 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                      LITRYN_TYPOGRAPHY_TEXT_DECORATION);
    }
    values->font_size = input->font_size;
    values->weight = input->weight;
    values->style = input->style;
    values->decoration = input->decoration;
    for (size_t p = 0; p < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++p)
    {
        context.properties[p] =
            (litryn_typography_provenance){.owner = {.domain = LITRYN_FLOW_BASELINE},
                                           .route = LITRYN_TYPOGRAPHY_BASELINE,
                                           .rank = LITRYN_TYPOGRAPHY_ENGINE_DEFAULT,
                                           .contribution = LITRYN_TYPOGRAPHY_BASELINE_CONTRIBUTION,
                                           .inherited_context = LITRYN_TYPOGRAPHY_NONE,
                                           .basis_context = LITRYN_TYPOGRAPHY_NONE,
                                           .baseline_origin = input->origin_id,
                                           .supplier = none,
                                           .value = none,
                                           .configuration = none,
                                           .style_binding = none,
                                           .style_value = none};
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&b->result->contexts, &context, 1));
    ++b->resolution.work.contexts;
    return LITRYN_OK;
}

static litryn_result validate_literal(builder *b, litryn_authored_origin origin,
                                      litryn_authored_handle owner)
{
    const litryn_source *own = litryn_authored_result_origin_source(
        b->request->authored, &origin, b->request->source_id, b->request->source);
    if (!own || !litryn_authored_result_origin_fits(b->request->authored, &origin))
    {
        return structure_error(b, owner);
    }
    litryn_source_cursor cursor;
    TRY(litryn_source_cursor_seek(own, origin.start, &cursor));
    size_t remaining = origin.length;
    litryn_utf8_decoder decoder = {.valid = true};
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t length;
        if (!litryn_source_cursor_span(&cursor, &bytes, &length))
        {
            return structure_error(b, owner);
        }
        if (length > remaining)
        {
            length = remaining;
        }
        for (size_t i = 0; i < length; ++i)
        {
            (void)litryn_utf8_decode_byte(&decoder, bytes[i]);
            if (!decoder.valid)
            {
                return structure_error(b, owner);
            }
        }
        b->resolution.work.source_bytes += length;
        litryn_source_cursor_advance(&cursor, length);
        remaining -= length;
    }
    return decoder.have == 0 ? LITRYN_OK : structure_error(b, owner);
}

static litryn_result project_text(builder *b, litryn_authored_handle node, size_t context)
{
    size_t count;
    size_t logical = 0;
    TRY(litryn_authored_result_text_fragment_count(b->request->authored, node, &count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_typography_fragment fragment = {
            .owner =
                ((const litryn_typography_context *)b->result->contexts.data)[context].identity,
            .text = node,
            .fragment_index = i,
            .context = context,
            .logical_start = logical};
        TRY(litryn_authored_result_text_fragment(b->request->authored, node, i,
                                                 &fragment.authored));
        switch (fragment.authored.kind)
        {
            case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            case LITRYN_AUTHORED_TEXT_VERBATIM:
                TRY(validate_literal(b, fragment.authored.origin, node));
                fragment.logical_length = fragment.authored.origin.length;
                break;
            case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            {
                unsigned char bytes[4];
                fragment.logical_length = litryn_utf8_encode_scalar(fragment.authored.value, bytes);
                if (fragment.logical_length == 0)
                {
                    return structure_error(b, node);
                }
                break;
            }
            case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
                fragment.logical_length = litryn_space_scalar_length(fragment.authored.value);
                break;
            case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_HARD_BREAK:
                fragment.logical_length = 1;
                break;
            default:
                return structure_error(b, node);
        }
        if (logical > SIZE_MAX - fragment.logical_length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        logical += fragment.logical_length;
        TRY(litryn_vector_append(&b->result->fragments, &fragment, 1));
        ++b->resolution.work.fragments;
    }
    return LITRYN_OK;
}

typedef struct frame
{
    litryn_authored_handle node;
    size_t parent, context, next;
    shape shape;
    bool entered;
} frame;

static litryn_result walk(builder *b, litryn_vector *stack)
{
    while (stack->length != 0)
    {
        frame *top = &((frame *)stack->data)[stack->length - 1];
        if (!top->entered)
        {
            TRY(litryn_typography_build_authored(b, top->node, top->parent, &top->shape,
                                                 &top->context));
            top->entered = true;
            if (top->shape.info.kind == LITRYN_AUTHORED_TEXT)
            {
                TRY(project_text(b, top->node, top->context));
            }
        }
        const size_t count = top->shape.style ? 1 : top->shape.info.child_count;
        if (top->next == count)
        {
            --stack->length;
            continue;
        }
        litryn_authored_handle child;
        if (top->shape.style)
        {
            child = top->shape.body;
        }
        else
        {
            TRY(litryn_authored_result_child(b->request->authored, top->node, top->next, &child));
        }
        ++top->next;
        if (litryn_authored_handle_equal(child, b->configuration) ||
            (litryn_authored_handle_equal(top->node, b->root_content) && root_style(b, child)))
        {
            continue; /* The document's configuration and its style declarations decide, not show.
                       */
        }
        const frame next = {.node = child, .parent = top->context};
        TRY(litryn_vector_append(stack, &next, 1));
    }
    return LITRYN_OK;
}

/* A `\\style` declaration directly at the root: read through the document style, never laid out. */
static bool root_style(builder *b, litryn_authored_handle child)
{
    litryn_authored_node_info n;
    char spelled[8] = {0};
    bool fits = false;
    return litryn_authored_result_node(b->request->authored, child, &n) == LITRYN_OK &&
           n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
           name(b, child, spelled, sizeof(spelled), &fits) == LITRYN_OK && fits &&
           !strcmp(spelled, "style");
}

litryn_result litryn_typography_build_root(builder *b)
{
    const litryn_authored_result *authored = b->request->authored;
    const litryn_authored_handle root = litryn_authored_result_root(authored);
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, root, &info));
    if (own_issue(info))
    {
        return structure_error(b, root);
    }
    litryn_authored_reference body;
    TRY(litryn_authored_result_reference(authored, root, 0, &body));
    if (body.kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT)
    {
        return structure_error(b, root);
    }
    b->root_content = body.target;
    litryn_document_config config;
    if (b->request->publishing)
    {
        TRY(litryn_publishing_bind(b->request->publishing, b->request->source,
                                   b->request->source_id, authored, b->request->story,
                                   &b->root_content));
        TRY(litryn_document_config_publishing(b->request->source, b->request->source_id, authored,
                                              b->budget, b->request->publishing, b->request->story,
                                              &config));
    }
    else
    {
        TRY(litryn_document_config_collect(b->request->source, b->request->source_id, authored,
                                           b->budget, &config));
    }
    ++b->resolution.work.configuration_queries;
    b->resolution.work.configuration_options += config.options;
    b->resolution.work.source_bytes += config.source_bytes;
    b->resolution.work.name_queries += config.options;
    if (config.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        litryn_typography_outcome outcome = LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE;
        if (config.outcome == LITRYN_DOCUMENT_CONFIG_STRUCTURE)
        {
            outcome = LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE;
        }
        else if (config.outcome == LITRYN_DOCUMENT_CONFIG_TYPE)
        {
            outcome = LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR;
        }
        else if (config.outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT)
        {
            outcome = LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION;
        }
        return refuse(b, outcome, config.subject, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    b->configuration = config.declaration;
    b->style_binding = config.style_binding;
    b->style_value = config.style_value;
    return LITRYN_OK;
}

static litryn_result build(builder *b, litryn_vector *stack)
{
    const litryn_authored_result *authored = b->request->authored;
    TRY(litryn_typography_build_root(b));
    TRY(litryn_typography_build_baseline(b));
    litryn_authored_handle node = b->root_content;
    size_t parent = 0;
    for (size_t i = 0; i < b->request->path_length; ++i)
    {
        shape current_shape;
        size_t context;
        TRY(litryn_typography_build_authored(b, node, parent, &current_shape, &context));
        const litryn_typography_edge edge = b->request->path[i];
        if (edge.entry)
        {
            if (!current_shape.style || edge.index != current_shape.body_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            node = current_shape.body;
        }
        else
        {
            if (current_shape.style || edge.index >= current_shape.info.child_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(litryn_authored_result_child(authored, node, edge.index, &node));
        }
        parent = context;
        ++b->resolution.work.ancestry_edges;
    }
    const frame first = {.node = node, .parent = parent};
    TRY(litryn_vector_append(stack, &first, 1));
    return walk(b, stack);
}

litryn_result litryn_typography_resolve(litryn_allocator allocator,
                                        const litryn_typography_request *request,
                                        litryn_typography_resolution *out)
{
    if (request == NULL || out == NULL || !litryn_allocator_is_valid(allocator) ||
        request->source == NULL || request->authored == NULL ||
        (request->path_length != 0 && request->path == NULL) ||
        (request->baseline.font_family_length != 0 && request->baseline.font_family == NULL) ||
        (request->baseline.language_length != 0 && request->baseline.language == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_validate_source(
        request->authored, 0, request->source_id, request->source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_typography_result *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_typography_result),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_typography_result){
        .allocator = allocator, .authored = request->authored, .has_source = true};
    builder b = {.request = request,
                 .result = result,
                 .resolution = {.outcome = LITRYN_TYPOGRAPHY_RESOLVED,
                                .subject = litryn_authored_handle_null(),
                                .property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT}};
    litryn_vector stack = {0};
    status = litryn_authored_result_source(request->authored, 0, &result->source);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->contexts, allocator, sizeof(litryn_typography_context),
                                    _Alignof(litryn_typography_context));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&result->fragments, allocator, sizeof(litryn_typography_fragment),
                               _Alignof(litryn_typography_fragment));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->text, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->boxes, allocator, sizeof(litryn_paragraph_box),
                                    _Alignof(litryn_paragraph_box));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->tables, allocator, sizeof(litryn_table),
                                    _Alignof(litryn_table));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->table_parts, allocator, sizeof(litryn_table_part),
                                    _Alignof(litryn_table_part));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->gradients, allocator, sizeof(litryn_gradient),
                                    _Alignof(litryn_gradient));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.candidates, allocator, sizeof(candidate), _Alignof(candidate));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&stack, allocator, sizeof(frame), _Alignof(frame));
    }
    if (status == LITRYN_OK)
    {
        status = build(&b, &stack);
    }
    litryn_vector_destroy(&stack);
    litryn_vector_destroy(&b.candidates);
    if (status == LITRYN_OK && b.resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b.resolution.result = result;
    }
    else
    {
        litryn_typography_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.resolution;
    }
    return status;
}

void litryn_typography_destroy(litryn_typography_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->contexts);
    litryn_vector_destroy(&result->fragments);
    litryn_vector_destroy(&result->text);
    litryn_vector_destroy(&result->boxes);
    litryn_vector_destroy(&result->tables);
    litryn_vector_destroy(&result->table_parts);
    litryn_vector_destroy(&result->gradients);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_typography_result));
}

size_t litryn_typography_context_count(const litryn_typography_result *result)
{
    return result == NULL ? 0 : result->contexts.length;
}

size_t litryn_typography_fragment_count(const litryn_typography_result *result)
{
    return result == NULL ? 0 : result->fragments.length;
}

const unsigned char *litryn_typography_semantic_text(const litryn_typography_result *result,
                                                     const litryn_typography_context *context)
{
    return (const unsigned char *)result->text.data + context->semantic_text;
}

litryn_result litryn_typography_get_context(const litryn_typography_result *result, size_t index,
                                            litryn_typography_context *out)
{
    if (result == NULL || out == NULL || index >= result->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_typography_context *)result->contexts.data)[index];
    return LITRYN_OK;
}

const litryn_typography_context *
litryn_typography_context_at(const litryn_typography_result *result, size_t index)
{
    return result && index < result->contexts.length
               ? &((const litryn_typography_context *)result->contexts.data)[index]
               : NULL;
}

litryn_result litryn_typography_get_fragment(const litryn_typography_result *result, size_t index,
                                             litryn_typography_fragment *out)
{
    if (result == NULL || out == NULL || index >= result->fragments.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_typography_fragment *)result->fragments.data)[index];
    return LITRYN_OK;
}

litryn_result litryn_typography_get_text(const litryn_typography_result *result,
                                         litryn_typography_text text, const char **out)
{
    if (result == NULL || out == NULL || text.offset > result->text.length ||
        text.length > result->text.length - text.offset)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (const char *)result->text.data + text.offset;
    return LITRYN_OK;
}

const litryn_authored_result *litryn_typography_authored(const litryn_typography_result *result)
{
    return result == NULL ? NULL : result->authored;
}

litryn_result litryn_typography_source(const litryn_typography_result *result,
                                       litryn_authored_source_entry *out)
{
    if (result == NULL || out == NULL || !result->has_source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = result->source;
    return LITRYN_OK;
}

litryn_result litryn_typography_build_init(builder *b, litryn_allocator allocator)
{
    litryn_typography_result *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_typography_result), (void **)&r));
    *r = (litryn_typography_result){.allocator = allocator,
                                    .authored = b->request->authored,
                                    .has_source = b->request->authored != NULL};
    b->result = r;
    TRY(litryn_vector_init(&r->contexts, allocator, sizeof(litryn_typography_context),
                           _Alignof(litryn_typography_context)));
    TRY(litryn_vector_init(&r->fragments, allocator, sizeof(litryn_typography_fragment),
                           _Alignof(litryn_typography_fragment)));
    TRY(litryn_vector_init(&r->text, allocator, 1, 1));
    TRY(litryn_vector_init(&r->boxes, allocator, sizeof(litryn_paragraph_box),
                           _Alignof(litryn_paragraph_box)));
    TRY(litryn_vector_init(&r->tables, allocator, sizeof(litryn_table), _Alignof(litryn_table)));
    TRY(litryn_vector_init(&r->table_parts, allocator, sizeof(litryn_table_part),
                           _Alignof(litryn_table_part)));
    TRY(litryn_vector_init(&r->gradients, allocator, sizeof(litryn_gradient),
                           _Alignof(litryn_gradient)));
    TRY(litryn_vector_init(&b->candidates, allocator, sizeof(candidate), _Alignof(candidate)));
    if (b->request->authored != NULL)
    {
        TRY(litryn_authored_result_source(b->request->authored, 0, &r->source));
    }
    return LITRYN_OK;
}

static bool setting_text(const litryn_content_value *value, litryn_content_handle node,
                         const char *key, char *out, size_t capacity)
{
    litryn_content_setting s;
    if (!litryn_content_setting_find(value, node, key, &s) || s.text_length >= capacity)
    {
        return false;
    }
    memcpy(out, s.text, s.text_length);
    out[s.text_length] = 0;
    return true;
}

static litryn_result native_style(builder *b, const litryn_content_value *value,
                                  litryn_content_handle node, litryn_content_node info, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    char id[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (info.style_name_length)
    {
        if (info.style_name_length >= sizeof(id) || !b->request->publishing || info.property_count)
        {
            return structure_error(b, none);
        }
        memcpy(id, info.style_name, info.style_name_length);
    }
    if (!info.paragraph_style)
    {
        return collect_named_id(b, id, none, NULL);
    }
    if (!b->request->publishing)
    {
        return structure_error(b, none);
    }
    out->style = out->paragraph = true;
    if (id[0])
    {
        memcpy(out->paragraph_style, id, sizeof(id));
        TRY(collect_named_id(b, id, none, &out->paragraph_defaults));
    }
    litryn_composition_resolution composition = {0};
    TRY(litryn_composition_resolve_scope(b->result->allocator, b->request->source,
                                         b->request->source_id, b->request->authored, b->budget,
                                         b->request->publishing, b->request->story,
                                         id[0] ? id : NULL, none, &composition));
    litryn_document_config_outcome outcome = composition.outcome;
    for (size_t i = 0; i < info.setting_count && outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_setting s;
        TRY(litryn_content_setting_at(value, node, i, &s));
        static const char prefix[] = "composition.";
        if (strncmp(s.key, prefix, sizeof(prefix) - 1))
        {
            return structure_error(b, none);
        }
        const char *path = s.key + sizeof(prefix) - 1;
        const bool symbol = s.kind == LITRYN_CONTENT_SETTING_SYMBOL;
        if (!strcmp(path, "composer"))
        {
            const bool line = symbol && s.text_length == 4 && !memcmp(s.text, "line", 4);
            if (!line && !(symbol && s.text_length == 9 && !memcmp(s.text, "paragraph", 9)))
            {
                outcome = LITRYN_DOCUMENT_CONFIG_UNSUPPORTED;
                continue;
            }
            out->paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_COMPOSER;
            out->paragraph_defaults.line_oriented = line;
            continue;
        }
        /* A Lua Boolean, as `hyphenate = true`, is the word source writes. */
        const bool boolean = s.kind == LITRYN_CONTENT_SETTING_BOOLEAN;
        const unsigned char *word =
            boolean ? (const unsigned char *)(s.boolean ? "true" : "false") : s.text;
        outcome = litryn_composition_apply(&composition.spec, path, symbol || boolean ? word : NULL,
                                           boolean ? (s.boolean ? 4u : 5u) : s.text_length,
                                           s.kind == LITRYN_CONTENT_SETTING_QUANTITY ? &s.quantity
                                                                                     : NULL);
    }
    if (outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        outcome = litryn_composition_validate(&composition.spec);
    }
    if (outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, composition.subject,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->paragraph_composition = composition.spec;
    out->paragraph_composition.present = out->paragraph_composition.optimized = true;
    return LITRYN_OK;
}

/* A generated heading's or caption's number, as read-only text before its body. This occurrence
 * in this story is its identity in the evaluated index; with none, it has no number. */
static litryn_result generated_number(builder *b, shape *out)
{
    const litryn_semantic_entry *entry =
        b->request->semantics ? litryn_semantic_find_generated(
                                    b->request->semantics, b->request->story, b->owner.occurrence)
                              : NULL;
    return entry && entry->number[0] ? generated_text(out, entry->number, " ") : LITRYN_OK;
}

/* Generated semantic vocabulary with the shape its authored form has, so both reach the same
 * defaults, declared styles and flow. None of it names a source span or grants an edit. */
static litryn_result native_semantic(builder *b, const litryn_content_value *value,
                                     litryn_content_handle node, litryn_content_node info,
                                     size_t parent, size_t edge, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const litryn_typography_context *up =
        &((const litryn_typography_context *)b->result->contexts.data)[parent];
    litryn_content_setting s;
    switch (info.kind)
    {
        case LITRYN_CONTENT_HEADING:
        {
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_HEADING;
            (void)setting_text(value, node, "id", out->semantic_label, sizeof(out->semantic_label));
            if (up->list_item)
            {
                return structure_error(b, none);
            }
            /* A generated heading takes an enclosing block's paragraph scope rather than a second.
             */
            out->style = true;
            out->paragraph = !up->paragraph_scope;
            out->heading_level = info.heading_level;
            TRY(generated_number(b, out));
            return heading_styles(b, none, out);
        }
        case LITRYN_CONTENT_LIST:
            if (up->list_depth >= LITRYN_SEMANTIC_MAX_LIST_DEPTH)
            {
                return structure_error(b, none);
            }
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
            out->style = out->list = true;
            out->list_ordered = litryn_content_setting_find(value, node, "kind", &s) &&
                                s.text_length == 8 && !memcmp(s.text, "numbered", 8);
            out->list_start = 1;
            out->list_native = node.index + 1;
            if (litryn_content_setting_find(value, node, "start", &s))
            {
                out->list_start = (unsigned)s.quantity.as.scalar.numerator;
            }
            return LITRYN_OK;
        case LITRYN_CONTENT_ITEM:
        {
            /* Its list's `numbering:`, a style's name or a format of `{n}` (doc.list). */
            litryn_semantic_numbering numbering = {0};
            const litryn_content_handle list = {.owner = node.owner, .index = up->list_native - 1};
            if (up->list_native && litryn_content_setting_find(value, list, "numbering", &s) &&
                !litryn_semantic_numbering_read((const char *)s.text, s.text_length,
                                                s.kind == LITRYN_CONTENT_SETTING_STRING,
                                                &numbering))
            {
                numbering = (litryn_semantic_numbering){0};
            }
            if (b->request->semantics)
            {
                numbering = litryn_semantic_item_numbering(b->request->semantics, numbering,
                                                           up->list_depth);
            }
            /* `{p}` is the enclosing item's label, which its list's context inherited. */
            TRY(litryn_semantic_item_marker(up->list_ordered, up->list_start + edge, up->list_depth,
                                            &numbering, up->item_label, out->marker));
            memcpy(out->label, out->marker, sizeof(out->label));
            out->labelled = true;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
            out->style = out->paragraph = out->list_item = true;
            TRY(collect_for(b, "list", up->list_depth, up->list_ordered ? "numbered" : "bulleted",
                            none, litryn_authored_handle_null(), &out->paragraph_defaults,
                            out->paragraph_style, NULL));
            return LITRYN_OK;
        }
        case LITRYN_CONTENT_LINK:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LINK;
            if (litryn_content_setting_find(value, node, "to", &s) &&
                s.kind == LITRYN_CONTENT_SETTING_STRING)
            {
                out->semantic_text = s.text; /* An address. */
                out->semantic_text_length = s.text_length;
            }
            else
            {
                (void)setting_text(value, node, "to", out->semantic_label,
                                   sizeof(out->semantic_label));
            }
            out->style = true;
            TRY(collect_for(b, "link", 0, "", none, litryn_authored_handle_null(), NULL, NULL,
                            NULL));
            return LITRYN_OK;
        case LITRYN_CONTENT_REF:
        {
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            char label[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
            char show[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
            (void)setting_text(value, node, "to", label, sizeof(label));
            (void)setting_text(value, node, "show", show, sizeof(show));
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LINK;
            memcpy(out->semantic_label, label, sizeof(label));
            out->style = true;
            out->leaf = true;
            return reference_text(b, label,
                                  !strcmp(show, "title")    ? SHOW_TITLE
                                  : !strcmp(show, "number") ? SHOW_NUMBER
                                                            : SHOW_LABEL,
                                  out);
        }
        case LITRYN_CONTENT_FIGURE:
        {
            if (!b->request->publishing)
            {
                return structure_error(b, none);
            }
            char picture[LITRYN_PUBLISHING_PATH_BYTES];
            const bool artwork = setting_text(value, node, "artwork", picture, sizeof(picture));
            if (!artwork && !setting_text(value, node, "file", picture, sizeof(picture)))
            {
                return structure_error(b, none);
            }
            out->object_artwork = artwork;
            bool known = false;
            TRY(figure_target_known(b, picture, artwork, &known, out->object_resource));
            if (!known)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            if (!litryn_content_setting_find(value, node, "width", &s))
            {
                return structure_error(b, none);
            }
            out->object_width = s.quantity.as.length;
            if (!litryn_content_setting_find(value, node, "height", &s))
            {
                return structure_error(b, none);
            }
            out->object_height = s.quantity.as.length;
            /* A Lua figure's picture is contained in its box, as `fit: contain` contains one. */
            out->object_fit = LITRYN_PUBLISHING_FIT_CONTAIN;
            out->object_align = 4;
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE;
            (void)setting_text(value, node, "id", out->semantic_label, sizeof(out->semantic_label));
            if (litryn_content_setting_find(value, node, "alt", &s))
            {
                out->semantic_text = s.text;
                out->semantic_text_length = s.text_length;
            }
            out->style = out->figure = true;
            out->figure_keep = info.child_count != 0;
            return LITRYN_OK;
        }
        case LITRYN_CONTENT_TABLE:
            return native_table(b, value, node, info, out);
        case LITRYN_CONTENT_ROW:
            return native_row(b, value, node, out);
        case LITRYN_CONTENT_CELL:
            return native_cell(b, value, node, out);
        case LITRYN_CONTENT_VERB:
        case LITRYN_CONTENT_VERBATIM:
            /* doc.verb and doc.verbatim, as \\verb and \\verbatim (literal_scope). */
            return literal_scope(b, none, info.kind == LITRYN_CONTENT_VERBATIM, out);
        case LITRYN_CONTENT_MATH:
        case LITRYN_CONTENT_EQUATION:
        {
            /* doc.math and doc.equation (LANGUAGE_12 §12), as `\\( … \\)` and \\equation: not in a
             * heading's or caption's title, whose index entry carries no generated notation. */
            for (size_t at = parent; at != LITRYN_TYPOGRAPHY_NONE;)
            {
                TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
                const litryn_typography_context *c =
                    &((const litryn_typography_context *)b->result->contexts.data)[at];
                if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_HEADING ||
                    c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION ||
                    c->values.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
                {
                    return refuse(b, LITRYN_TYPOGRAPHY_MATH_SITE, none,
                                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
                }
                at = c->parent;
            }
            if (info.kind == LITRYN_CONTENT_MATH)
            {
                out->math = true;
                return LITRYN_OK;
            }
            char style[LITRYN_PUBLISHING_ID_BYTES] = {0};
            (void)setting_text(value, node, "style", style, sizeof(style));
            TRY(equation_paragraph(b, none, style, out));
            const litryn_semantic_entry *entry =
                b->request->semantics
                    ? litryn_semantic_find_generated(b->request->semantics, b->request->story,
                                                     b->owner.occurrence)
                    : NULL;
            return entry && entry->number[0] ? generated_text(out, entry->number, "") : LITRYN_OK;
        }
        case LITRYN_CONTENT_NOBREAK:
            /* doc.nobreak, as \\nobreak{…} (collect_nobreak): its text stays on one line. */
            out->style = out->nobreak = true;
            return LITRYN_OK;
        case LITRYN_CONTENT_CAPTION:
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
            out->style = out->paragraph = true;
            TRY(generated_number(b, out));
            TRY(collect_for(b, "caption", 0, "", none, litryn_authored_handle_null(),
                            &out->paragraph_defaults, out->paragraph_style, NULL));
            return LITRYN_OK;
        default:
            return LITRYN_OK;
    }
}

litryn_result litryn_typography_build_native(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, size_t parent, size_t edge,
                                             shape *out, size_t *context)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(value, node, &info));
    litryn_vector_clear(&b->candidates);
    if (parent >= b->result->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_handle none = litryn_authored_handle_null();
    out->own_style = none;                 /* Generated Content names no authored `style:`. */
    out->own_classes = out->own_count = 0; /* Nor any property option of an authored call. */
    out->list_style_set = false;
    if (info.kind == LITRYN_CONTENT_STRONG || info.kind == LITRYN_CONTENT_EMPHASIS ||
        info.kind == LITRYN_CONTENT_STRIKE)
    {
        const litryn_typography_property p =
            info.kind == LITRYN_CONTENT_EMPHASIS ? LITRYN_TYPOGRAPHY_FONT_STYLE
            : info.kind == LITRYN_CONTENT_STRIKE ? LITRYN_TYPOGRAPHY_TEXT_DECORATION
                                                 : LITRYN_TYPOGRAPHY_FONT_WEIGHT;
        const litryn_typography_contribution k =
            info.kind == LITRYN_CONTENT_EMPHASIS ? LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION
            : info.kind == LITRYN_CONTENT_STRIKE ? LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION
                                                 : LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION;
        TRY(append_candidate(b, p, k, none, none));
        ((candidate *)b->candidates.data)[0].native = true;
    }
    b->shape = out;
    if (info.kind == LITRYN_CONTENT_STYLE && (info.style_name_length || info.paragraph_style))
    {
        TRY(native_style(b, value, node, info, out));
    }
    else
    {
        TRY(native_semantic(b, value, node, info, parent, edge, out));
    }
    b->shape = NULL;
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < info.property_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_property p;
        TRY(litryn_content_property_at(value, node, i, &p));
        const litryn_typography_property property = typography_property(p.kind);
        if (property == LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(append_candidate(b, property, LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION, none, none));
        candidate *c = &((candidate *)b->candidates.data)[b->candidates.length - 1];
        c->native = true;
        c->typed = p;
        c->property_index = i;
    }
    return finish_context(b, none, parent, out, context);
}
