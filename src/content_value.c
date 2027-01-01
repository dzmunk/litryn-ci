#include "content_value.h"
#include "counter_format.h"
#include "math_parse.h"
#include "space_kind.h"
#include "utf8.h"
#include <limits.h>
#include <string.h>

typedef struct buffer
{
    void *data;
    size_t count;
    size_t capacity;
    size_t width;
} buffer;

typedef struct node
{
    litryn_content_kind kind;
    unsigned heading_level;
    bool paragraph_style;
    size_t identity, depth;
    bool callback_fragment, direct_input;
    size_t edge, edges, property, properties, text, bytes, setting, settings;
    litryn_content_reference reference;
} node;

/* Text sits in the byte buffer, at an offset that moves during compaction. */
typedef struct setting_record
{
    litryn_content_setting value;
    size_t text;
} setting_record;

typedef struct property
{
    litryn_content_property value;
    size_t text;
} property;

struct litryn_content_builder
{
    litryn_allocator allocator;
    litryn_content_limits limits;
    litryn_content_generator generator;
    size_t command_bytes;
    litryn_content_work work;
    buffer nodes, edges, properties, settings, bytes;
};

struct litryn_content_value
{
    litryn_allocator allocator;
    litryn_content_generator generator;
    size_t command_bytes;
    buffer nodes, edges, properties, settings, bytes;
    size_t root;
};

static litryn_result copy_command(litryn_content_builder *b, const litryn_content_command *command,
                                  litryn_content_command **out, size_t *bytes);

static litryn_result allocate(litryn_content_builder *b, size_t size, void **out)
{
    if (size > b->limits.storage_bytes - b->work.live_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (b->work.allocations == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status = litryn_allocate(b->allocator, size, _Alignof(max_align_t), out);
    if (status == LITRYN_OK)
    {
        ++b->work.allocations;
        b->work.live_bytes += size;
        if (b->work.live_bytes > b->work.peak_bytes)
        {
            b->work.peak_bytes = b->work.live_bytes;
        }
    }
    return status;
}

static void release(litryn_content_builder *b, void *data, size_t size)
{
    litryn_deallocate(b->allocator, data, size, _Alignof(max_align_t));
    if (data != NULL)
    {
        b->work.live_bytes -= size;
    }
}

static litryn_result reserve(litryn_content_builder *b, buffer *v, size_t count)
{
    if (count <= v->capacity)
    {
        return LITRYN_OK;
    }
    size_t capacity = v->capacity == 0 ? 8 : v->capacity;
    while (capacity < count)
    {
        if (capacity > SIZE_MAX / 2)
        {
            capacity = count;
            break;
        }
        capacity *= 2;
    }
    if (capacity > SIZE_MAX / v->width)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *data = NULL;
    litryn_result status = allocate(b, capacity * v->width, &data);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (v->count != 0)
    {
        memcpy(data, v->data, v->count * v->width);
    }
    release(b, v->data, v->capacity * v->width);
    v->data = data;
    v->capacity = capacity;
    return LITRYN_OK;
}

static litryn_result refusal(litryn_content_outcome *outcome, litryn_content_outcome reason)
{
    *outcome = reason;
    return LITRYN_OK;
}

/* Whether a property holds text bytes the value owns: a family, a language, a maths face, a
 * `features` list (canonical, litryn_presentation_features_canonical), or a colour or text stroke
 * given by name (`doc.color{color = 'rust'}`, `text_stroke = 'pen'`). */
static bool text_property(const litryn_content_property *p)
{
    return p->kind == LITRYN_PRESENTATION_FAMILY || p->kind == LITRYN_PRESENTATION_LANGUAGE ||
           p->kind == LITRYN_PRESENTATION_MATH_FONT || p->kind == LITRYN_PRESENTATION_FEATURES ||
           ((p->kind == LITRYN_PRESENTATION_COLOR || p->kind == LITRYN_PRESENTATION_TEXT_STROKE) &&
            p->named);
}

/* low <= value <= high, each a rational's magnitude and sign (litryn_quantity_compare). */
static bool within(litryn_quantity_rational value, litryn_quantity_rational low,
                   litryn_quantity_rational high)
{
    const litryn_quantity a = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = value};
    litryn_quantity_order first;
    litryn_quantity_order second;
    return value.denominator &&
           litryn_quantity_compare(
               a, (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = low}, &first) ==
               LITRYN_OK &&
           litryn_quantity_compare(
               a, (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = high}, &second) ==
               LITRYN_OK &&
           first.outcome == LITRYN_QUANTITY_EVALUATED &&
           second.outcome == LITRYN_QUANTITY_EVALUATED && first.order >= 0 && second.order <= 0;
}

bool litryn_content_transform_valid(litryn_presentation_property kind, litryn_quantity q)
{
    if (!litryn_quantity_is_valid(q))
    {
        return false;
    }
    switch (kind)
    {
        case LITRYN_PRESENTATION_BASELINE_SHIFT:
            /* Absolute parts are inches: 1000pt is 125/9 in. */
            return q.kind == LITRYN_QUANTITY_LENGTH &&
                   (!q.as.length.absolute.numerator ||
                    within(q.as.length.absolute, (litryn_quantity_rational){125, 9, true},
                           (litryn_quantity_rational){125, 9, false})) &&
                   (!q.as.length.em.numerator ||
                    within(q.as.length.em, (litryn_quantity_rational){100, 1, true},
                           (litryn_quantity_rational){100, 1, false}));
        case LITRYN_PRESENTATION_HORIZONTAL_SCALE:
        case LITRYN_PRESENTATION_VERTICAL_SCALE:
            return q.kind == LITRYN_QUANTITY_RATIO &&
                   within(q.as.ratio, (litryn_quantity_rational){1, 100, false},
                          (litryn_quantity_rational){10, 1, false});
        case LITRYN_PRESENTATION_SLANT:
            return q.kind == LITRYN_QUANTITY_ANGLE &&
                   (!q.as.angle.numerator ||
                    within(q.as.angle, (litryn_quantity_rational){85, 1, true},
                           (litryn_quantity_rational){85, 1, false}));
        case LITRYN_PRESENTATION_FONT_WIDTH:
        {
            unsigned thousandths;
            return litryn_content_font_width(q, &thousandths);
        }
        default:
            return false;
    }
}

bool litryn_content_font_width(litryn_quantity q, unsigned *thousandths)
{
    if (!litryn_quantity_is_valid(q) || q.kind != LITRYN_QUANTITY_RATIO ||
        !within(q.as.ratio, (litryn_quantity_rational){1, 100, false},
                (litryn_quantity_rational){10, 1, false}) ||
        q.as.ratio.numerator > UINT64_MAX / 1000 ||
        q.as.ratio.numerator * 1000 % q.as.ratio.denominator)
    {
        return false;
    }
    *thousandths = (unsigned)(q.as.ratio.numerator * 1000 / q.as.ratio.denominator);
    return true;
}

/* Whether a text stroke's line is one source's `text-stroke:` takes (litryn_content_property):
 * known parts, a name only alone or as the paint, an sRGB paint, a positive width and a join
 * of three. */
static bool stroke_valid(const litryn_content_property *p)
{
    const unsigned written = p->stroke.written;
    const litryn_quantity_length w = p->stroke.width;
    return !(written & ~(unsigned)(LITRYN_CONTENT_STROKE_PAINT | LITRYN_CONTENT_STROKE_WIDTH |
                                   LITRYN_CONTENT_STROKE_JOIN)) &&
           (!p->named || !written || (written & LITRYN_CONTENT_STROKE_PAINT)) &&
           (!(written & LITRYN_CONTENT_STROKE_PAINT) || p->named ||
            (p->stroke.color >> 24) == 1u) &&
           (!(written & LITRYN_CONTENT_STROKE_WIDTH) ||
            (litryn_quantity_length_valid(w) && !w.absolute.negative && !w.em.negative &&
             (w.absolute.numerator || w.em.numerator))) &&
           (!(written & LITRYN_CONTENT_STROKE_JOIN) || p->stroke.join <= 2);
}

static litryn_result storage_status(litryn_result status, litryn_content_outcome *outcome)
{
    return status == LITRYN_ERROR_LIMIT ? refusal(outcome, LITRYN_CONTENT_STORAGE_LIMIT) : status;
}

litryn_result litryn_content_builder_create(litryn_allocator allocator,
                                            litryn_content_limits limits,
                                            litryn_content_generator generator,
                                            litryn_content_builder **out)
{
    if (!litryn_allocator_is_valid(allocator) || out == NULL || generator.command != NULL ||
        limits.storage_bytes == 0 || limits.nodes == 0 || limits.edges == 0 ||
        limits.text_bytes == 0 || limits.depth == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (limits.storage_bytes < sizeof(litryn_content_builder))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_content_builder *b = NULL;
    litryn_result status =
        litryn_allocate(allocator, sizeof(*b), _Alignof(max_align_t), (void **)&b);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *b = (litryn_content_builder){
        .allocator = allocator,
        .limits = limits,
        .generator = generator,
        .work = {.allocations = 1, .live_bytes = sizeof(*b), .peak_bytes = sizeof(*b)},
        .nodes = {.width = sizeof(node)},
        .edges = {.width = sizeof(size_t)},
        .properties = {.width = sizeof(property)},
        .settings = {.width = sizeof(setting_record)},
        .bytes = {.width = 1}};
    *out = b;
    return LITRYN_OK;
}

void litryn_content_builder_destroy(litryn_content_builder *b)
{
    if (b != NULL)
    {
        release(b, (void *)b->generator.command, b->command_bytes);
        release(b, b->nodes.data, b->nodes.capacity * b->nodes.width);
        release(b, b->edges.data, b->edges.capacity * b->edges.width);
        release(b, b->properties.data, b->properties.capacity * b->properties.width);
        release(b, b->settings.data, b->settings.capacity * b->settings.width);
        release(b, b->bytes.data, b->bytes.capacity);
        litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(max_align_t));
    }
}

litryn_result litryn_content_builder_work(const litryn_content_builder *b, litryn_content_work *out)
{
    if (b == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = b->work;
    return LITRYN_OK;
}

bool litryn_content_builder_has(const litryn_content_builder *b, litryn_content_handle handle)
{
    return b != NULL && handle.owner == b && handle.index < b->nodes.count;
}

static bool text_valid(const unsigned char *bytes, size_t length, size_t *visited)
{
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        ++*visited;
        (void)litryn_utf8_decode_byte(&decoder, bytes[i]);
        if (!decoder.valid)
        {
            return false;
        }
    }
    return decoder.have == 0;
}

/* One append path owns quota checks, postorder edges and atomic logical publication. */
static litryn_result append_settings(litryn_content_builder *b, node n,
                                     const litryn_content_handle *children,
                                     const litryn_content_property *properties,
                                     const unsigned char *text,
                                     const litryn_content_setting *settings,
                                     litryn_content_outcome *outcome, litryn_content_handle *out)
{
    if (b == NULL || outcome == NULL || out == NULL || (n.edges != 0 && children == NULL) ||
        n.edges > SIZE_MAX / sizeof(*children) || (n.properties != 0 && properties == NULL) ||
        (n.bytes != 0 && text == NULL) || n.properties > LITRYN_PRESENTATION_PROPERTY_COUNT ||
        (n.settings != 0 && settings == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->nodes.count == b->limits.nodes || b->nodes.count == SIZE_MAX)
    {
        return refusal(outcome, LITRYN_CONTENT_NODE_LIMIT);
    }
    if (n.edges > b->limits.edges - b->edges.count)
    {
        return refusal(outcome, LITRYN_CONTENT_EDGE_LIMIT);
    }
    n.depth = 1;
    for (size_t i = 0; i < n.edges; ++i)
    {
        if (!litryn_content_builder_has(b, children[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t depth = ((const node *)b->nodes.data)[children[i].index].depth;
        if (depth >= b->limits.depth)
        {
            return refusal(outcome, LITRYN_CONTENT_DEPTH_LIMIT);
        }
        if (depth + 1 > n.depth)
        {
            n.depth = depth + 1;
        }
    }
    size_t bytes = n.bytes;
    unsigned seen = 0;
    for (size_t i = 0; i < n.properties; ++i)
    {
        const litryn_content_property *p = &properties[i];
        if (p->kind < LITRYN_PRESENTATION_FAMILY || p->kind >= LITRYN_PRESENTATION_PROPERTY_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (p->named && p->kind != LITRYN_PRESENTATION_COLOR &&
            p->kind != LITRYN_PRESENTATION_TEXT_STROKE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (p->kind == LITRYN_PRESENTATION_TEXT_STROKE && !stroke_valid(p))
        {
            return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        const unsigned bit = 1u << (unsigned)p->kind;
        if ((seen & bit) != 0)
        {
            return refusal(outcome, LITRYN_CONTENT_INVALID_INPUT);
        }
        seen |= bit;
        if (p->kind == LITRYN_PRESENTATION_SIZE)
        {
            if (!litryn_quantity_is_valid(p->as.size))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (p->as.size.kind != LITRYN_QUANTITY_LENGTH)
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
        }
        else if (p->kind == LITRYN_PRESENTATION_TRACKING)
        {
            /* An em length of the text's own size, -0.1em to 1em, as source's (TEXT_COMPOSITION).
             */
            const litryn_quantity_rational em = p->as.size.as.length.em;
            if (!litryn_quantity_is_valid(p->as.size))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (p->as.size.kind != LITRYN_QUANTITY_LENGTH ||
                p->as.size.as.length.absolute.numerator != 0 ||
                (em.numerator != 0 &&
                 (em.negative ? em.numerator > UINT64_MAX / 10 || em.numerator * 10 > em.denominator
                              : em.numerator > em.denominator)))
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
        }
        else if (p->kind >= LITRYN_PRESENTATION_BASELINE_SHIFT &&
                 p->kind <= LITRYN_PRESENTATION_FONT_WIDTH)
        {
            /* A character transform or a font width, as source's (litryn_content_transform_valid).
             */
            if (!litryn_quantity_is_valid(p->as.size))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (!litryn_content_transform_valid(p->kind, p->as.size))
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
        }
        else if ((p->kind >= LITRYN_PRESENTATION_CAPS &&
                  p->kind <= LITRYN_PRESENTATION_DIGIT_SPACING &&
                  p->as.choice > (p->kind == LITRYN_PRESENTATION_CAPS ? 3u : 2u)) ||
                 (p->kind == LITRYN_PRESENTATION_KERNING && p->as.choice > 2) ||
                 (p->kind == LITRYN_PRESENTATION_STRONG &&
                  (!p->as.choice || p->as.choice > 1000u)) ||
                 (p->kind == LITRYN_PRESENTATION_EMPHASIS &&
                  p->as.choice > LITRYN_CONTENT_ITALIC_TOGGLE) ||
                 (p->kind == LITRYN_PRESENTATION_OVERPRINT && p->as.choice > 3) ||
                 (p->kind == LITRYN_PRESENTATION_STYLISTIC_SETS && p->as.choice >> 20))
        {
            return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        else if (text_property(p))
        {
            if ((p->as.text.length != 0 && p->as.text.data == NULL) ||
                p->as.text.length > SIZE_MAX - bytes)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            bytes += p->as.text.length;
        }
    }
    for (size_t i = 0; i < n.settings; ++i)
    {
        if ((settings[i].text_length != 0 && settings[i].text == NULL) ||
            settings[i].text_length > SIZE_MAX - bytes ||
            (settings[i].kind == LITRYN_CONTENT_SETTING_QUANTITY &&
             !litryn_quantity_is_valid(settings[i].quantity)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bytes += settings[i].text_length;
    }
    if (bytes > b->limits.text_bytes - b->work.text_bytes)
    {
        return refusal(outcome, LITRYN_CONTENT_TEXT_LIMIT);
    }
    b->work.text_bytes +=
        bytes; /* Includes refused validation work; never retried without charge. */
    if (!text_valid(text, n.bytes, &b->work.validated_bytes))
    {
        return refusal(outcome, LITRYN_CONTENT_INVALID_TEXT);
    }
    for (size_t i = 0; i < n.properties; ++i)
    {
        const litryn_content_property *p = &properties[i];
        if (p->kind == LITRYN_PRESENTATION_FEATURES)
        {
            /* A canonical list, `[]` (no bytes) none. */
            b->work.validated_bytes += p->as.text.length;
            if (!litryn_presentation_features_canonical(p->as.text.data, p->as.text.length))
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
        }
        else if (text_property(p))
        {
            size_t visited = 0;
            const bool valid =
                p->kind == LITRYN_PRESENTATION_FAMILY
                    ? litryn_presentation_family_list(p->as.text.data, p->as.text.length, &visited)
                    : litryn_presentation_valid_text(p->as.text.data, p->as.text.length, true,
                                                     &visited);
            b->work.validated_bytes += visited;
            if (!valid || p->as.text.length == 0)
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
        }
    }
    for (size_t i = 0; i < n.settings; ++i)
    {
        size_t visited = 0;
        const bool valid = litryn_presentation_valid_text(settings[i].text, settings[i].text_length,
                                                          false, &visited);
        b->work.validated_bytes += visited;
        if (!valid)
        {
            return refusal(outcome, LITRYN_CONTENT_INVALID_TEXT);
        }
    }
    if (bytes > SIZE_MAX - b->bytes.count || n.properties > SIZE_MAX - b->properties.count ||
        n.settings > SIZE_MAX - b->settings.count)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status = reserve(b, &b->nodes, b->nodes.count + 1);
    if (status == LITRYN_OK)
    {
        status = reserve(b, &b->edges, b->edges.count + n.edges);
    }
    if (status == LITRYN_OK)
    {
        status = reserve(b, &b->properties, b->properties.count + n.properties);
    }
    if (status == LITRYN_OK)
    {
        status = reserve(b, &b->settings, b->settings.count + n.settings);
    }
    if (status == LITRYN_OK)
    {
        status = reserve(b, &b->bytes, b->bytes.count + bytes);
    }
    if (status != LITRYN_OK)
    {
        return storage_status(status, outcome);
    }
    n.edge = b->edges.count;
    n.property = b->properties.count;
    n.setting = b->settings.count;
    n.text = b->bytes.count;
    n.identity = b->nodes.count + 1;
    n.callback_fragment = b->generator.command != NULL;
    size_t at = n.text;
    if (n.bytes != 0)
    {
        memcpy((unsigned char *)b->bytes.data + at, text, n.bytes);
        b->work.copied_bytes += n.bytes;
    }
    at += n.bytes;
    for (size_t i = 0; i < n.properties; ++i)
    {
        property p = {.value = properties[i], .text = at};
        if (text_property(&p.value))
        {
            unsigned char *destination = (unsigned char *)b->bytes.data + at;
            if (p.value.as.text.length)
            {
                memcpy(destination, p.value.as.text.data, p.value.as.text.length);
            }
            b->work.copied_bytes += p.value.as.text.length;
            if (p.value.kind == LITRYN_PRESENTATION_LANGUAGE &&
                !litryn_presentation_language(destination, p.value.as.text.length))
            {
                return refusal(outcome, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
            at += p.value.as.text.length;
            p.value.as.text.data = NULL;
        }
        ((property *)b->properties.data)[n.property + i] = p;
    }
    for (size_t i = 0; i < n.settings; ++i)
    {
        setting_record record = {.value = settings[i], .text = at};
        if (record.value.text_length != 0)
        {
            memcpy((unsigned char *)b->bytes.data + at, record.value.text,
                   record.value.text_length);
            b->work.copied_bytes += record.value.text_length;
            at += record.value.text_length;
        }
        record.value.text = NULL;
        ((setting_record *)b->settings.data)[n.setting + i] = record;
    }
    for (size_t i = 0; i < n.edges; ++i)
    {
        ((size_t *)b->edges.data)[n.edge + i] = children[i].index;
    }
    ((node *)b->nodes.data)[b->nodes.count] = n;
    *out = (litryn_content_handle){b, b->nodes.count++};
    b->edges.count += n.edges;
    b->properties.count += n.properties;
    b->settings.count += n.settings;
    b->bytes.count = at;
    b->work.nodes = b->nodes.count;
    b->work.edges = b->edges.count;
    if (n.depth > b->work.depth)
    {
        b->work.depth = n.depth;
    }
    if (n.kind == LITRYN_CONTENT_AUTHORED)
    {
        ++b->work.references;
    }
    if (n.kind == LITRYN_CONTENT_FORWARD)
    {
        ++b->work.forwards;
    }
    return refusal(outcome, LITRYN_CONTENT_BUILT);
}

static litryn_result append(litryn_content_builder *b, node n,
                            const litryn_content_handle *children,
                            const litryn_content_property *properties, const unsigned char *text,
                            litryn_content_outcome *outcome, litryn_content_handle *out)
{
    return append_settings(b, n, children, properties, text, NULL, outcome, out);
}

litryn_result litryn_content_text(litryn_content_builder *builder, const unsigned char *bytes,
                                  size_t length, litryn_content_outcome *outcome,
                                  litryn_content_handle *out)
{
    return append(builder, (node){.kind = LITRYN_CONTENT_TEXT, .bytes = length}, NULL, NULL, bytes,
                  outcome, out);
}

litryn_result litryn_content_sequence(litryn_content_builder *builder,
                                      const litryn_content_handle *children, size_t count,
                                      litryn_content_outcome *outcome, litryn_content_handle *out)
{
    return append(builder, (node){.kind = LITRYN_CONTENT_SEQUENCE, .edges = count}, children, NULL,
                  NULL, outcome, out);
}

static bool word_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* Letters, digits and hyphens from a letter, a hyphen only before a letter or digit (LANGUAGE
 * §12, "Tokens"), with one optional library qualifier: `house.body`. */
static bool name_valid(const unsigned char *name, size_t length)
{
    if (!length)
    {
        return false;
    }
    bool start = true, qualified = false;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = name[i];
        if (c == '.' && !start && !qualified && i + 1 < length)
        {
            qualified = start = true;
            continue;
        }
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!(letter ||
              (!start && (word_byte(c) || (c == '-' && i + 1 < length && word_byte(name[i + 1]))))))
        {
            return false;
        }
        start = false;
    }
    return true;
}

typedef struct setting_spec
{
    const char *key;
    litryn_content_setting_kind kind;
} setting_spec;

/* `numbering:` is a style's name or a format string, as in source (LANGUAGE §8). */
static const setting_spec heading_settings[] = {
    {"level", LITRYN_CONTENT_SETTING_QUANTITY},   {"id", LITRYN_CONTENT_SETTING_SYMBOL},
    {"numbering", LITRYN_CONTENT_SETTING_SYMBOL}, {"numbering", LITRYN_CONTENT_SETTING_STRING},
    {"start", LITRYN_CONTENT_SETTING_QUANTITY},   {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec list_settings[] = {{"kind", LITRYN_CONTENT_SETTING_SYMBOL},
                                             {"start", LITRYN_CONTENT_SETTING_QUANTITY},
                                             {"numbering", LITRYN_CONTENT_SETTING_SYMBOL},
                                             {"numbering", LITRYN_CONTENT_SETTING_STRING},
                                             {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
/* A link's target is an id (a Symbol) or an address (a String), as in source. */
static const setting_spec link_settings[] = {{"target", LITRYN_CONTENT_SETTING_STRING},
                                             {"target", LITRYN_CONTENT_SETTING_SYMBOL},
                                             {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec ref_settings[] = {{"target", LITRYN_CONTENT_SETTING_SYMBOL},
                                            {"show", LITRYN_CONTENT_SETTING_SYMBOL},
                                            {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
/* `\\figure(id, kind, numbering, start, anchor, align, span, style, x, y)` (LANGUAGE §3, §5,
 * §8); its picture is a VISUAL child, which holds its size and alternative text. */
static const setting_spec figure_settings[] = {
    {"id", LITRYN_CONTENT_SETTING_SYMBOL},        {"kind", LITRYN_CONTENT_SETTING_SYMBOL},
    {"numbering", LITRYN_CONTENT_SETTING_SYMBOL}, {"numbering", LITRYN_CONTENT_SETTING_STRING},
    {"start", LITRYN_CONTENT_SETTING_QUANTITY},   {"anchor", LITRYN_CONTENT_SETTING_SYMBOL},
    {"align", LITRYN_CONTENT_SETTING_SYMBOL},     {"span", LITRYN_CONTENT_SETTING_SYMBOL},
    {"span", LITRYN_CONTENT_SETTING_QUANTITY},    {"style", LITRYN_CONTENT_SETTING_SYMBOL},
    {"x", LITRYN_CONTENT_SETTING_QUANTITY},       {"y", LITRYN_CONTENT_SETTING_QUANTITY},
    {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec no_settings[] = {{NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec equation_settings[] = {
    {"id", LITRYN_CONTENT_SETTING_SYMBOL},        {"style", LITRYN_CONTENT_SETTING_SYMBOL},
    {"numbering", LITRYN_CONTENT_SETTING_SYMBOL}, {"numbering", LITRYN_CONTENT_SETTING_STRING},
    {"start", LITRYN_CONTENT_SETTING_QUANTITY},   {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
/* `\\space(kind)`: thin, hair, em, en or digit (LANGUAGE §4). */
static const setting_spec space_settings[] = {{"kind", LITRYN_CONTENT_SETTING_SYMBOL},
                                              {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec today_settings[] = {{"format", LITRYN_CONTENT_SETTING_STRING},
                                              {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec quote_settings[] = {{"style", LITRYN_CONTENT_SETTING_SYMBOL},
                                              {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
/* The document's own (LITRYN_CONTENT_STAND_IN); no Lua constructor gives a verb a setting. */
static const setting_spec literal_settings[] = {{"stand-in", LITRYN_CONTENT_SETTING_BOOLEAN},
                                                {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec item_settings[] = {{"id", LITRYN_CONTENT_SETTING_SYMBOL},
                                             {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec note_settings[] = {
    {"id", LITRYN_CONTENT_SETTING_SYMBOL},        {"style", LITRYN_CONTENT_SETTING_SYMBOL},
    {"numbering", LITRYN_CONTENT_SETTING_SYMBOL}, {"numbering", LITRYN_CONTENT_SETTING_STRING},
    {"start", LITRYN_CONTENT_SETTING_QUANTITY},   {"mark-style", LITRYN_CONTENT_SETTING_SYMBOL},
    {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};
static const setting_spec contents_settings[] = {
    {"of", LITRYN_CONTENT_SETTING_SYMBOL},      {"kind", LITRYN_CONTENT_SETTING_SYMBOL},
    {"depth", LITRYN_CONTENT_SETTING_QUANTITY}, {"page-numbers", LITRYN_CONTENT_SETTING_BOOLEAN},
    {"style", LITRYN_CONTENT_SETTING_SYMBOL},   {NULL, LITRYN_CONTENT_SETTING_SYMBOL}};

static const litryn_content_setting *setting_named(const litryn_content_setting *settings,
                                                   size_t count, const char *key)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!strcmp(settings[i].key, key))
        {
            return &settings[i];
        }
    }
    return NULL;
}

/* A table's, row's or cell's option keys (LANGUAGE §8), flat: a record's parts and a list's
 * entries are dotted segments of the option's key. Each segment is checked here with its value's
 * kind; what a value means, its range and how parts combine are realization's, as in source. */
enum
{
    OPT_PAINT,   /* A name: a colour, a gradient for a fill, `none`. */
    OPT_LINE,    /* A name, or a line record's parts. */
    OPT_STROKE,  /* A line, or a record of edges each a line. */
    OPT_SIDES,   /* A length, or a record of top, right, bottom, left lengths. */
    OPT_CORNERS, /* A length, or a record of the four corners' lengths. */
    OPT_WIDTHS,  /* A list of lengths, percentages and `fr` shares, or one alone. */
    OPT_NAMES,   /* A list of Symbols, or one alone. */
    OPT_NAME,    /* A Symbol. */
    OPT_NUMBER,  /* A quantity: a length, a percentage or a number. */
    OPT_NAME_OR_NUMBER,
    OPT_NUMBERING,
    OPT_FLAG /* A Boolean. */
};

typedef struct table_option
{
    const char *key;
    unsigned char form;
} table_option;

static const table_option table_options[] = {{"id", OPT_NAME},
                                             {"column-widths", OPT_WIDTHS},
                                             {"column-align", OPT_NAMES},
                                             {"width", OPT_NUMBER},
                                             {"header-rows", OPT_NUMBER},
                                             {"footer-rows", OPT_NUMBER},
                                             {"cell-inset", OPT_SIDES},
                                             {"fill", OPT_PAINT},
                                             {"stroke", OPT_STROKE},
                                             {"corner", OPT_CORNERS},
                                             {"row-rule", OPT_LINE},
                                             {"column-rule", OPT_LINE},
                                             {"header-style", OPT_NAME},
                                             {"align", OPT_NAME},
                                             {"style", OPT_NAME},
                                             {"numbering", OPT_NUMBERING},
                                             {"start", OPT_NUMBER},
                                             {"alternate-fill", OPT_PAINT},
                                             {"span", OPT_NAME_OR_NUMBER},
                                             {"anchor", OPT_NAME},
                                             {"x", OPT_NUMBER},
                                             {"y", OPT_NUMBER},
                                             {"space-before", OPT_NUMBER},
                                             {"space-after", OPT_NUMBER},
                                             {"keep-together", OPT_FLAG},
                                             {NULL, 0}};
static const table_option row_options[] = {{"fill", OPT_PAINT},
                                           {"stroke", OPT_STROKE},
                                           {"min-height", OPT_NUMBER},
                                           {"style", OPT_NAME},
                                           {NULL, 0}};
static const table_option cell_options[] = {{"span", OPT_NUMBER},     {"fill", OPT_PAINT},
                                            {"stroke", OPT_STROKE},   {"corner", OPT_CORNERS},
                                            {"inset", OPT_SIDES},     {"vertical-align", OPT_NAME},
                                            {"style", OPT_NAME},      {"row-span", OPT_NUMBER},
                                            {"rotation", OPT_NUMBER}, {NULL, 0}};

static bool word_in(const char *word, size_t length, const char *const *words)
{
    for (; *words; ++words)
    {
        if (strlen(*words) == length && !memcmp(*words, word, length))
        {
            return true;
        }
    }
    return false;
}

/* `1` to `limit`, written without a leading zero in at most nine digits. */
static bool index_segment(const char *at, size_t length, unsigned long limit)
{
    unsigned long n = 0;
    if (!length || length > 9 || at[0] == '0')
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        if (at[i] < '0' || at[i] > '9')
        {
            return false;
        }
        n = n * 10 + (unsigned long)(at[i] - '0');
    }
    return n <= limit;
}

/* The rest of a line's key after its option (and edge): a whole line, or one part. */
static bool line_key(const char *rest, litryn_content_setting_kind kind)
{
    static const char *const words[] = {"cap", "join", "position", NULL};
    const bool paint =
        kind == LITRYN_CONTENT_SETTING_SYMBOL || kind == LITRYN_CONTENT_SETTING_COLOR;
    if (!*rest)
    {
        return paint;
    }
    if (*rest++ != '.')
    {
        return false;
    }
    if (!strcmp(rest, "paint"))
    {
        return paint;
    }
    if (word_in(rest, strlen(rest), words))
    {
        return kind == LITRYN_CONTENT_SETTING_SYMBOL;
    }
    if (!strcmp(rest, "width"))
    {
        return kind == LITRYN_CONTENT_SETTING_QUANTITY;
    }
    if (!strcmp(rest, "dash"))
    {
        return kind == LITRYN_CONTENT_SETTING_QUANTITY; /* One length, on and off alike. */
    }
    return !strncmp(rest, "dash.", 5) && index_segment(rest + 5, strlen(rest + 5), ULONG_MAX) &&
           kind == LITRYN_CONTENT_SETTING_QUANTITY;
}

static bool table_key(litryn_content_kind kind, const litryn_content_setting *s)
{
    const table_option *o = kind == LITRYN_CONTENT_TABLE ? table_options
                            : kind == LITRYN_CONTENT_ROW ? row_options
                                                         : cell_options;
    const char *dot = strchr(s->key, '.');
    const size_t length = dot ? (size_t)(dot - s->key) : strlen(s->key);
    while (o->key && (strlen(o->key) != length || memcmp(o->key, s->key, length)))
    {
        ++o;
    }
    if (!o->key)
    {
        return false;
    }
    const char *rest = s->key + length;
    const litryn_content_setting_kind k = s->kind;
    static const char *const sides[] = {"top", "right", "bottom", "left", NULL};
    static const char *const corners[] = {"top-left", "top-right", "bottom-right", "bottom-left",
                                          NULL};
    switch (o->form)
    {
        case OPT_PAINT:
            return !*rest &&
                   (k == LITRYN_CONTENT_SETTING_SYMBOL || k == LITRYN_CONTENT_SETTING_COLOR);
        case OPT_NAME:
            return !*rest && k == LITRYN_CONTENT_SETTING_SYMBOL;
        case OPT_NUMBER:
            return !*rest && k == LITRYN_CONTENT_SETTING_QUANTITY;
        case OPT_FLAG:
            return !*rest && k == LITRYN_CONTENT_SETTING_BOOLEAN;
        case OPT_NAME_OR_NUMBER:
            return !*rest &&
                   (k == LITRYN_CONTENT_SETTING_SYMBOL || k == LITRYN_CONTENT_SETTING_QUANTITY);
        case OPT_NUMBERING:
            return !*rest &&
                   (k == LITRYN_CONTENT_SETTING_SYMBOL || k == LITRYN_CONTENT_SETTING_STRING);
        case OPT_LINE:
            return line_key(rest, k);
        case OPT_STROKE:
        {
            if (*rest == '.')
            {
                const char *edge = rest + 1;
                const char *end = strchr(edge, '.');
                const size_t n = end ? (size_t)(end - edge) : strlen(edge);
                if (word_in(edge, n, sides))
                {
                    return line_key(edge + n, k);
                }
            }
            return line_key(rest, k);
        }
        case OPT_SIDES:
        case OPT_CORNERS:
            if (!*rest)
            {
                return k == LITRYN_CONTENT_SETTING_QUANTITY;
            }
            return *rest == '.' &&
                   word_in(rest + 1, strlen(rest + 1), o->form == OPT_SIDES ? sides : corners) &&
                   k == LITRYN_CONTENT_SETTING_QUANTITY;
        case OPT_WIDTHS:
        case OPT_NAMES:
            return (!*rest ||
                    (*rest == '.' && index_segment(rest + 1, strlen(rest + 1), UINT_MAX))) &&
                   (o->form == OPT_NAMES
                        ? k == LITRYN_CONTENT_SETTING_SYMBOL
                        : k == LITRYN_CONTENT_SETTING_QUANTITY || k == LITRYN_CONTENT_SETTING_FR);
        default:
            return false;
    }
}

/* Whether a table's, row's or cell's settings and children have its form: a table's children
 * its rows and at most one caption, first or last; a row's its cells, each a written cell or a
 * bare cell's inline Content; a cell's its one body, which may hold lists and block scopes. No
 * heading, item, figure, caption or table stands in a row or cell. An `fr` share is positive. */
static litryn_content_outcome table_outcome(const litryn_content_builder *b,
                                            litryn_content_kind kind,
                                            const litryn_content_handle *children,
                                            size_t child_count,
                                            const litryn_content_setting *settings, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_content_setting *s = &settings[i];
        if (!table_key(kind, s) || setting_named(settings, i, s->key))
        {
            return LITRYN_CONTENT_UNSUPPORTED_PROPERTY;
        }
        if ((s->kind == LITRYN_CONTENT_SETTING_SYMBOL && !name_valid(s->text, s->text_length)) ||
            (s->kind == LITRYN_CONTENT_SETTING_COLOR && s->color > 0xffffffu) ||
            (s->kind == LITRYN_CONTENT_SETTING_FR &&
             (s->quantity.kind != LITRYN_QUANTITY_SCALAR || s->quantity.as.scalar.negative ||
              !s->quantity.as.scalar.numerator)))
        {
            return LITRYN_CONTENT_INVALID_INPUT;
        }
    }
    const litryn_content_setting *numbering = setting_named(settings, count, "numbering");
    litryn_semantic_numbering read;
    if (numbering &&
        !litryn_semantic_numbering_read((const char *)numbering->text, numbering->text_length,
                                        numbering->kind == LITRYN_CONTENT_SETTING_STRING, &read))
    {
        return LITRYN_CONTENT_INVALID_INPUT;
    }
    const node *nodes = b->nodes.data;
    size_t rows = 0;
    for (size_t i = 0; i < child_count; ++i)
    {
        const litryn_content_kind child = nodes[children[i].index].kind;
        if (kind == LITRYN_CONTENT_TABLE)
        {
            const bool caption = child == LITRYN_CONTENT_CAPTION;
            if ((!caption && child != LITRYN_CONTENT_ROW) ||
                (caption && i != 0 && i + 1 != child_count))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            rows += !caption;
        }
        else if (child == LITRYN_CONTENT_HEADING || child == LITRYN_CONTENT_ITEM ||
                 child == LITRYN_CONTENT_FIGURE || child == LITRYN_CONTENT_CAPTION ||
                 child == LITRYN_CONTENT_TABLE || child == LITRYN_CONTENT_ROW ||
                 (kind == LITRYN_CONTENT_CELL && child == LITRYN_CONTENT_CELL) ||
                 (kind == LITRYN_CONTENT_ROW &&
                  (child == LITRYN_CONTENT_FORWARD || child == LITRYN_CONTENT_AUTHORED ||
                   child == LITRYN_CONTENT_LIST || child == LITRYN_CONTENT_VERBATIM ||
                   child == LITRYN_CONTENT_EQUATION || child == LITRYN_CONTENT_QUOTE ||
                   child == LITRYN_CONTENT_CONTENTS || child == LITRYN_CONTENT_ENDNOTES ||
                   (child == LITRYN_CONTENT_STYLE && nodes[children[i].index].paragraph_style))))
        {
            /* A row's own value is a bare cell's inline text; a forwarded input, a list or a
             * block scope stands in a written cell, which holds blocks. */
            return LITRYN_CONTENT_INVALID_INPUT;
        }
    }
    if ((kind == LITRYN_CONTENT_TABLE && (!rows || child_count > rows + 1)) ||
        (kind == LITRYN_CONTENT_ROW && !child_count) ||
        (kind == LITRYN_CONTENT_CELL && child_count != 1))
    {
        return LITRYN_CONTENT_INVALID_INPUT;
    }
    return LITRYN_CONTENT_BUILT;
}

/* Admission mirrors the source forms, so a generated construct is never a looser one. */
static litryn_content_outcome
native_outcome(const litryn_content_builder *b, litryn_content_kind kind,
               const litryn_content_handle *children, size_t child_count,
               const litryn_content_setting *settings, size_t count, unsigned *level)
{
    const setting_spec *spec =
        kind == LITRYN_CONTENT_HEADING                                      ? heading_settings
        : kind == LITRYN_CONTENT_LIST                                       ? list_settings
        : kind == LITRYN_CONTENT_ITEM                                       ? item_settings
        : kind == LITRYN_CONTENT_LINK                                       ? link_settings
        : kind == LITRYN_CONTENT_REF                                        ? ref_settings
        : kind == LITRYN_CONTENT_FIGURE                                     ? figure_settings
        : kind == LITRYN_CONTENT_SPACE                                      ? space_settings
        : kind == LITRYN_CONTENT_TODAY                                      ? today_settings
        : kind == LITRYN_CONTENT_EQUATION                                   ? equation_settings
        : kind == LITRYN_CONTENT_QUOTE                                      ? quote_settings
        : kind == LITRYN_CONTENT_CONTENTS                                   ? contents_settings
        : kind == LITRYN_CONTENT_FOOTNOTE || kind == LITRYN_CONTENT_ENDNOTE ? note_settings
        : kind == LITRYN_CONTENT_VERB || kind == LITRYN_CONTENT_VERBATIM    ? literal_settings
                                                                            : no_settings;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_content_setting *s = &settings[i];
        const setting_spec *known = spec;
        while (known->key && (strcmp(known->key, s->key) || known->kind != s->kind))
        {
            ++known;
        }
        if (!known->key || setting_named(settings, i, s->key))
        {
            return LITRYN_CONTENT_UNSUPPORTED_PROPERTY;
        }
        if (s->kind == LITRYN_CONTENT_SETTING_SYMBOL && !name_valid(s->text, s->text_length))
        {
            return LITRYN_CONTENT_INVALID_INPUT;
        }
    }
    const node *nodes = b->nodes.data;
    size_t pictures = 0;
    for (size_t i = 0; i < child_count; ++i)
    {
        const litryn_content_kind child = nodes[children[i].index].kind;
        if ((kind == LITRYN_CONTENT_LIST && child != LITRYN_CONTENT_ITEM) ||
            (kind == LITRYN_CONTENT_FIGURE && child != LITRYN_CONTENT_CAPTION &&
             child != LITRYN_CONTENT_VISUAL) ||
            /* A visual is a figure's picture, or stands in text (LANGUAGE §5): not among a
             * list's items, a table's rows or a row's cells. */
            (child == LITRYN_CONTENT_VISUAL &&
             (kind == LITRYN_CONTENT_TABLE || kind == LITRYN_CONTENT_ROW)))
        {
            return LITRYN_CONTENT_INVALID_INPUT;
        }
        /* A figure holds at most one picture and one caption, above or below it as written. */
        pictures += child == LITRYN_CONTENT_VISUAL;
    }
    /* `numbering:` is read as source reads it (LANGUAGE §8). */
    const litryn_content_setting *numbering = setting_named(settings, count, "numbering");
    litryn_semantic_numbering read;
    if (numbering &&
        !litryn_semantic_numbering_read((const char *)numbering->text, numbering->text_length,
                                        numbering->kind == LITRYN_CONTENT_SETTING_STRING, &read))
    {
        return LITRYN_CONTENT_INVALID_INPUT;
    }
    const litryn_content_setting *first = NULL;
    switch (kind)
    {
        case LITRYN_CONTENT_HEADING:
        {
            /* The level defaults to 1, as in source. */
            first = setting_named(settings, count, "level");
            const litryn_quantity_rational one = {1, 1, false};
            const litryn_quantity_rational *scalar =
                !first                                           ? &one
                : first->quantity.kind == LITRYN_QUANTITY_SCALAR ? &first->quantity.as.scalar
                                                                 : NULL;
            if (!scalar || scalar->negative || scalar->denominator != 1 || scalar->numerator < 1 ||
                scalar->numerator > 6 || child_count != 1)
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            *level = (unsigned)scalar->numerator;
            break;
        }
        case LITRYN_CONTENT_LIST:
            first = setting_named(settings, count, "kind");
            if (first && !(first->text_length == 8 && !memcmp(first->text, "bulleted", 8)) &&
                !(first->text_length == 8 && !memcmp(first->text, "numbered", 8)))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            first = setting_named(settings, count, "start");
            if (first &&
                (first->quantity.kind != LITRYN_QUANTITY_SCALAR ||
                 first->quantity.as.scalar.negative || first->quantity.as.scalar.denominator != 1 ||
                 first->quantity.as.scalar.numerator < 1 ||
                 first->quantity.as.scalar.numerator > UINT_MAX))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_LINK:
            if (child_count != 1 || !setting_named(settings, count, "target"))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_REF:
            first = setting_named(settings, count, "show");
            if (child_count != 0 || !setting_named(settings, count, "target") ||
                (first && !(first->text_length == 5 && !memcmp(first->text, "title", 5)) &&
                 !(first->text_length == 5 && !memcmp(first->text, "label", 5)) &&
                 !(first->text_length == 6 && !memcmp(first->text, "number", 6)) &&
                 !(first->text_length == 11 && !memcmp(first->text, "label-title", 11))))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_FIGURE:
            first = setting_named(settings, count, "start");
            if (pictures > 1 || child_count - pictures > 1 ||
                (first && (first->quantity.kind != LITRYN_QUANTITY_SCALAR ||
                           first->quantity.as.scalar.negative ||
                           first->quantity.as.scalar.denominator != 1 ||
                           first->quantity.as.scalar.numerator < 1 ||
                           first->quantity.as.scalar.numerator > UINT_MAX)))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_ITEM:
        case LITRYN_CONTENT_CAPTION:
        case LITRYN_CONTENT_NOBREAK:
        case LITRYN_CONTENT_QUOTE:
            if (child_count != 1)
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_SPACE:
        case LITRYN_CONTENT_NEWLINE:
        {
            const litryn_content_setting *named = setting_named(settings, count, "kind");
            if (child_count != 0 ||
                (named && !litryn_space_kind_scalar(named->text, named->text_length)))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        }
        case LITRYN_CONTENT_FOOTNOTE:
        case LITRYN_CONTENT_ENDNOTE:
            /* Its body, and a `start` that is a whole number from 1, as source's. */
            first = setting_named(settings, count, "start");
            if (child_count != 1 || (first && (first->quantity.kind != LITRYN_QUANTITY_SCALAR ||
                                               first->quantity.as.scalar.negative ||
                                               first->quantity.as.scalar.denominator != 1 ||
                                               first->quantity.as.scalar.numerator < 1 ||
                                               first->quantity.as.scalar.numerator > UINT_MAX)))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_TAB:
        case LITRYN_CONTENT_PAGE_COUNT:
        case LITRYN_CONTENT_PAGE_NUMBER:
        case LITRYN_CONTENT_TODAY:
        case LITRYN_CONTENT_ENDNOTES:
            if (child_count != 0)
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        case LITRYN_CONTENT_CONTENTS:
        {
            /* What source's `\\contents` admits: headings, tables or one kind of figure, and a
             * depth from 1 to 6 for headings only (tables and figures have no levels). */
            const litryn_content_setting *of = setting_named(settings, count, "of");
            const bool tables = of && of->text_length == 5 && !memcmp(of->text, "table", 5);
            const bool figures = of && of->text_length == 6 && !memcmp(of->text, "figure", 6);
            const litryn_content_setting *depth = setting_named(settings, count, "depth");
            if (child_count != 0 ||
                (of && !tables && !figures &&
                 !(of->text_length == 7 && !memcmp(of->text, "heading", 7))) ||
                (setting_named(settings, count, "kind") && !figures) ||
                (depth && (tables || figures || depth->quantity.kind != LITRYN_QUANTITY_SCALAR ||
                           depth->quantity.as.scalar.negative ||
                           depth->quantity.as.scalar.denominator != 1 ||
                           depth->quantity.as.scalar.numerator < 1 ||
                           depth->quantity.as.scalar.numerator > 6)))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        }
        case LITRYN_CONTENT_EQUATION:
        case LITRYN_CONTENT_MATH:
        case LITRYN_CONTENT_VISUAL:
        case LITRYN_CONTENT_VERB:
        case LITRYN_CONTENT_VERBATIM:
            /* Its body is literal: one text, no Content inside it; an equation's `start` is a
             * whole number from 1, as source's. */
            first = setting_named(settings, count, "start");
            if (first &&
                (first->quantity.kind != LITRYN_QUANTITY_SCALAR ||
                 first->quantity.as.scalar.negative || first->quantity.as.scalar.denominator != 1 ||
                 first->quantity.as.scalar.numerator < 1 ||
                 first->quantity.as.scalar.numerator > UINT_MAX))
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            if (child_count != 1 || nodes[children[0].index].kind != LITRYN_CONTENT_TEXT)
            {
                return LITRYN_CONTENT_INVALID_INPUT;
            }
            break;
        default:
            return LITRYN_CONTENT_INVALID_INPUT;
    }
    return LITRYN_CONTENT_BUILT;
}

litryn_result litryn_content_native(litryn_content_builder *b, litryn_content_kind kind,
                                    const litryn_content_handle *children, size_t child_count,
                                    const litryn_content_setting *settings, size_t count,
                                    litryn_content_outcome *outcome, litryn_content_handle *out)
{
    if (b == NULL || outcome == NULL || out == NULL || (count != 0 && settings == NULL) ||
        (child_count != 0 && children == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < child_count; ++i)
    {
        if (!litryn_content_builder_has(b, children[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    unsigned level = 0;
    const bool table =
        kind == LITRYN_CONTENT_TABLE || kind == LITRYN_CONTENT_ROW || kind == LITRYN_CONTENT_CELL;
    const litryn_content_outcome refused =
        table ? table_outcome(b, kind, children, child_count, settings, count)
              : native_outcome(b, kind, children, child_count, settings, count, &level);
    if (refused != LITRYN_CONTENT_BUILT)
    {
        return refusal(outcome, refused);
    }
    if (kind == LITRYN_CONTENT_MATH || kind == LITRYN_CONTENT_EQUATION)
    {
        /* Notation source's parser refuses is refused here, at its construction (LANGUAGE
         * §12): an equation's `&` and `\\\\` stand at its top level, inline maths' nowhere. */
        const node *text = &((const node *)b->nodes.data)[children[0].index];
        static const unsigned char none[1] = {0};
        litryn_math_tree tree = {0};
        litryn_math_parse_report parsed = {0};
        const litryn_result status = litryn_math_parse(
            b->allocator, text->bytes ? (const unsigned char *)b->bytes.data + text->text : none,
            text->bytes, kind == LITRYN_CONTENT_EQUATION, &tree, &parsed);
        litryn_math_tree_destroy(&tree);
        b->work.validated_bytes += text->bytes;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (parsed.problem != LITRYN_MATH_PARSED)
        {
            return refusal(outcome, LITRYN_CONTENT_INVALID_INPUT);
        }
    }
    return append_settings(
        b, (node){.kind = kind, .heading_level = level, .edges = child_count, .settings = count},
        children, NULL, NULL, settings, outcome, out);
}

litryn_result litryn_content_block(litryn_content_builder *b, const unsigned char *name,
                                   size_t length, const litryn_content_setting *composition,
                                   size_t count, litryn_content_handle body,
                                   litryn_content_outcome *outcome, litryn_content_handle *out)
{
    if (!b || !outcome || !out || (!name && length) || (count && !composition))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length && !name_valid(name, length))
    {
        return refusal(outcome, LITRYN_CONTENT_INVALID_INPUT);
    }
    return append_settings(b,
                           (node){.kind = LITRYN_CONTENT_STYLE,
                                  .paragraph_style = true,
                                  .edges = 1,
                                  .bytes = length,
                                  .settings = count},
                           &body, NULL, name, composition, outcome, out);
}

litryn_result litryn_content_named_style(litryn_content_builder *builder, const unsigned char *name,
                                         size_t length, bool paragraph, litryn_content_handle body,
                                         litryn_content_outcome *outcome,
                                         litryn_content_handle *out)
{
    if (!builder || !outcome || !out || (!name && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!name_valid(name, length))
    {
        return refusal(outcome, LITRYN_CONTENT_INVALID_INPUT);
    }
    return append(builder,
                  (node){.kind = LITRYN_CONTENT_STYLE,
                         .paragraph_style = paragraph,
                         .edges = 1,
                         .bytes = length},
                  &body, NULL, name, outcome, out);
}

litryn_result litryn_content_presentation(litryn_content_builder *builder, litryn_content_kind kind,
                                          litryn_content_handle body,
                                          const litryn_content_property *properties, size_t count,
                                          litryn_content_outcome *outcome,
                                          litryn_content_handle *out)
{
    if (kind < LITRYN_CONTENT_STRONG || kind > LITRYN_CONTENT_STYLE ||
        (kind != LITRYN_CONTENT_STYLE && count != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return append(builder, (node){.kind = kind, .edges = 1, .properties = count}, &body, properties,
                  NULL, outcome, out);
}

litryn_result litryn_content_check_binding(const litryn_content_binding *binding)
{
    if (binding == NULL || binding->source == NULL || binding->authored == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_reference *r = &binding->reference;
    if (r->revision != litryn_source_revision(binding->source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (r->source_length != litryn_source_length(binding->source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_authored_result_validate_source(binding->authored, 0, r->source_id, binding->source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(binding->authored, r->content, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return info.kind == LITRYN_AUTHORED_CONTENT ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static void swap_binding(litryn_content_binding *a, litryn_content_binding *b)
{
    const litryn_content_binding temporary = *a;
    *a = *b;
    *b = temporary;
}

static void sift_bindings(litryn_content_binding *items, size_t count, size_t root)
{
    while (count > 1 && root <= (count - 2) / 2)
    {
        size_t child = root * 2 + 1;
        if (child + 1 < count &&
            items[child].reference.input_ordinal < items[child + 1].reference.input_ordinal)
        {
            ++child;
        }
        if (items[root].reference.input_ordinal >= items[child].reference.input_ordinal)
        {
            break;
        }
        swap_binding(&items[root], &items[child]);
        root = child;
    }
}

void litryn_content_sort_bindings(litryn_content_binding *items, size_t count)
{
    for (size_t root = count / 2; root != 0;)
    {
        sift_bindings(items, count, --root);
    }
    for (size_t end = count; end > 1;)
    {
        --end;
        swap_binding(items, items + end);
        sift_bindings(items, end, 0);
    }
}

litryn_result litryn_content_authored(litryn_content_builder *builder,
                                      const litryn_content_binding *binding,
                                      litryn_content_outcome *outcome, litryn_content_handle *out)
{
    litryn_result status = litryn_content_check_binding(binding);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return append(builder, (node){.kind = LITRYN_CONTENT_AUTHORED, .reference = binding->reference},
                  NULL, NULL, NULL, outcome, out);
}

litryn_result litryn_content_input(litryn_content_builder *b, const litryn_content_binding *body,
                                   litryn_authored_handle invocation,
                                   litryn_content_outcome *outcome, litryn_content_handle *out)
{
    if (b == NULL || body == NULL || b->generator.command == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_command *command = b->generator.command;
    const litryn_content_reference r = body->reference;
    if (r.identity != command->identity || r.version != command->definition.ordinal ||
        !litryn_authored_handle_equal(invocation, command->invocation) ||
        r.source_id.value != (b->generator.library_call ? b->generator.call_source_id.value
                                                        : b->generator.source_id.value) ||
        r.revision !=
            (b->generator.library_call ? b->generator.call_revision : b->generator.revision) ||
        r.source_length != (b->generator.library_call ? b->generator.call_source_length
                                                      : b->generator.source_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_content_check_binding(body);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return append(b, (node){.kind = LITRYN_CONTENT_AUTHORED, .direct_input = true, .reference = r},
                  NULL, NULL, NULL, outcome, out);
}

litryn_result litryn_content_forward(litryn_content_builder *b, litryn_content_handle input,
                                     litryn_content_outcome *outcome, litryn_content_handle *out)
{
    if (b == NULL || outcome == NULL || out == NULL || !litryn_content_builder_has(b, input))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const node n = ((const node *)b->nodes.data)[input.index];
    if (b->generator.command == NULL || n.kind != LITRYN_CONTENT_AUTHORED || !n.direct_input ||
        !n.callback_fragment || n.reference.identity != b->generator.command->identity ||
        n.reference.version != b->generator.command->definition.ordinal)
    {
        return refusal(outcome, LITRYN_CONTENT_INVALID_INPUT);
    }
    return append(b, (node){.kind = LITRYN_CONTENT_FORWARD, .edges = 1, .reference = n.reference},
                  &input, NULL, NULL, outcome, out);
}

static void free_buffer(litryn_allocator allocator, buffer *v)
{
    litryn_deallocate(allocator, v->data, v->capacity * v->width, _Alignof(max_align_t));
}

void litryn_content_destroy(litryn_content_value *v)
{
    if (v != NULL)
    {
        free_buffer(v->allocator, &v->nodes);
        free_buffer(v->allocator, &v->edges);
        free_buffer(v->allocator, &v->properties);
        free_buffer(v->allocator, &v->settings);
        free_buffer(v->allocator, &v->bytes);
        litryn_deallocate(v->allocator, (void *)v->generator.command, v->command_bytes,
                          _Alignof(max_align_t));
        litryn_deallocate(v->allocator, v, sizeof(*v), _Alignof(max_align_t));
    }
}

static litryn_result exact_buffer(litryn_content_builder *b, buffer *v, size_t count, size_t width)
{
    *v = (buffer){.width = width};
    if (count == 0)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / width)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status = allocate(b, count * width, &v->data);
    if (status == LITRYN_OK)
    {
        v->capacity = v->count = count;
    }
    return status;
}

static litryn_result copy_bytes(const buffer *source, size_t start, buffer *destination,
                                size_t offset, size_t count)
{
    if (start > source->count || count > source->count - start || offset > destination->count ||
        count > destination->count - offset ||
        (count != 0 && (source->data == NULL || destination->data == NULL)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count != 0)
    {
        memcpy((unsigned char *)destination->data + offset,
               (const unsigned char *)source->data + start, count);
    }
    return LITRYN_OK;
}

litryn_result litryn_content_finish(litryn_content_builder *b, litryn_content_handle root,
                                    litryn_content_outcome *outcome, litryn_content_value **out)
{
    if (!litryn_content_builder_has(b, root) || outcome == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->nodes.count > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t *map = NULL;
    litryn_result status = allocate(b, b->nodes.count * sizeof(*map), (void **)&map);
    if (status != LITRYN_OK)
    {
        return storage_status(status, outcome);
    }
    for (size_t i = 0; i < b->nodes.count; ++i)
    {
        map[i] = SIZE_MAX;
    }
    map[root.index] = 0;
    const node *nodes = b->nodes.data;
    const size_t *edges = b->edges.data;
    const property *properties = b->properties.data;
    const setting_record *settings = b->settings.data;
    for (size_t i = b->nodes.count; i-- > 0;)
    {
        if (map[i] == SIZE_MAX)
        {
            continue;
        }
        for (size_t j = 0; j < nodes[i].edges; ++j)
        {
            map[edges[nodes[i].edge + j]] = 0;
        }
    }
    size_t nc = 0;
    size_t ec = 0;
    size_t pc = 0;
    size_t sc = 0;
    size_t bc = 0;
    for (size_t i = 0; i < b->nodes.count; ++i)
    {
        if (map[i] == SIZE_MAX)
        {
            continue;
        }
        map[i] = nc++;
        ec += nodes[i].edges;
        pc += nodes[i].properties;
        sc += nodes[i].settings;
        bc += nodes[i].bytes;
        for (size_t j = 0; j < nodes[i].settings; ++j)
        {
            bc += settings[nodes[i].setting + j].value.text_length;
        }
        for (size_t j = 0; j < nodes[i].properties; ++j)
        {
            const property *p = &properties[nodes[i].property + j];
            if (text_property(&p->value))
            {
                bc += p->value.as.text.length;
            }
        }
    }
    const size_t before = b->work.live_bytes;
    litryn_content_value *v = NULL;
    status = allocate(b, sizeof(*v), (void **)&v);
    if (status == LITRYN_OK)
    {
        *v = (litryn_content_value){
            .allocator = b->allocator, .generator = b->generator, .root = map[root.index]};
        v->generator.command = NULL;
        if (b->generator.command != NULL)
        {
            litryn_content_command *command = NULL;
            status = copy_command(b, b->generator.command, &command, &v->command_bytes);
            v->generator.command = command;
        }
        if (status == LITRYN_OK)
        {
            status = exact_buffer(b, &v->nodes, nc, sizeof(node));
        }
        if (status == LITRYN_OK)
        {
            status = exact_buffer(b, &v->edges, ec, sizeof(size_t));
        }
        if (status == LITRYN_OK)
        {
            status = exact_buffer(b, &v->properties, pc, sizeof(property));
        }
        if (status == LITRYN_OK)
        {
            status = exact_buffer(b, &v->settings, sc, sizeof(setting_record));
        }
        if (status == LITRYN_OK)
        {
            status = exact_buffer(b, &v->bytes, bc, 1);
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_content_destroy(v);
        b->work.live_bytes = before;
        release(b, map, b->nodes.count * sizeof(*map));
        return storage_status(status, outcome);
    }
    ec = pc = sc = bc = 0;
    for (size_t i = 0; i < b->nodes.count; ++i)
    {
        if (map[i] == SIZE_MAX)
        {
            continue;
        }
        node n = nodes[i];
        n.edge = ec;
        n.property = pc;
        n.setting = sc;
        n.text = bc;
        for (size_t j = 0; j < n.edges; ++j)
        {
            ((size_t *)v->edges.data)[ec++] = map[edges[nodes[i].edge + j]];
        }
        if (n.bytes != 0)
        {
            status = copy_bytes(&b->bytes, nodes[i].text, &v->bytes, bc, n.bytes);
            if (status != LITRYN_OK)
            {
                goto failed;
            }
        }
        bc += n.bytes;
        for (size_t j = 0; j < n.properties; ++j)
        {
            property p = properties[nodes[i].property + j];
            if (text_property(&p.value))
            {
                status = copy_bytes(&b->bytes, p.text, &v->bytes, bc, p.value.as.text.length);
                if (status != LITRYN_OK)
                {
                    goto failed;
                }
                p.text = bc;
                bc += p.value.as.text.length;
            }
            ((property *)v->properties.data)[pc++] = p;
        }
        for (size_t j = 0; j < n.settings; ++j)
        {
            setting_record record = settings[nodes[i].setting + j];
            if (record.value.text_length != 0)
            {
                status =
                    copy_bytes(&b->bytes, record.text, &v->bytes, bc, record.value.text_length);
                if (status != LITRYN_OK)
                {
                    goto failed;
                }
            }
            record.text = bc;
            bc += record.value.text_length;
            ((setting_record *)v->settings.data)[sc++] = record;
        }
        ((node *)v->nodes.data)[map[i]] = n;
    }
    b->work.result_bytes = b->work.live_bytes - before;
    b->work.finalized_nodes = nc;
    b->work.finalized_edges = ec;
    b->work.finalized_bytes = bc;
    /* The result transfers to an independent owner; its allocation remains included
     * in peak charge but subsequent builder operations do not own it. */
    b->work.live_bytes = before;
    release(b, map, b->nodes.count * sizeof(*map));
    *out = v;
    return refusal(outcome, LITRYN_CONTENT_BUILT);
failed:
    litryn_content_destroy(v);
    b->work.live_bytes = before;
    release(b, map, b->nodes.count * sizeof(*map));
    return status;
}

litryn_result litryn_content_copy(litryn_allocator allocator, const litryn_content_value *value,
                                  const litryn_content_generator *generator,
                                  litryn_content_input_at *input, const void *inputs,
                                  litryn_content_value **out)
{
    /* A finished value holds the builder's exact buffers. Finish a borrowed view to give
     * the copy independent storage, including the called command's name. */
    litryn_content_builder view = {.allocator = allocator,
                                   .limits.storage_bytes = SIZE_MAX,
                                   .generator = generator ? *generator : value->generator,
                                   .nodes = value->nodes,
                                   .edges = value->edges,
                                   .properties = value->properties,
                                   .settings = value->settings,
                                   .bytes = value->bytes};
    litryn_content_value *copy = NULL;
    litryn_content_outcome outcome;
    litryn_result r =
        litryn_content_finish(&view, (litryn_content_handle){&view, value->root}, &outcome, &copy);
    if (r == LITRYN_OK && outcome != LITRYN_CONTENT_BUILT)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK && generator)
    {
        node *nodes = copy->nodes.data;
        for (size_t i = 0; r == LITRYN_OK && i < copy->nodes.count; ++i)
        {
            if (nodes[i].kind == LITRYN_CONTENT_AUTHORED || nodes[i].kind == LITRYN_CONTENT_FORWARD)
            {
                litryn_content_reference *ref = &nodes[i].reference;
                r = input ? input(inputs, ref->input_ordinal, ref) : LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_content_destroy(copy);
        return r;
    }
    *out = copy;
    return LITRYN_OK;
}

litryn_content_handle litryn_content_root(const litryn_content_value *value)
{
    return (litryn_content_handle){value, value == NULL ? SIZE_MAX : value->root};
}

static const node *query(const litryn_content_value *value, litryn_content_handle handle)
{
    return value != NULL && handle.owner == value && handle.index < value->nodes.count
               ? &((const node *)value->nodes.data)[handle.index]
               : NULL;
}

litryn_result litryn_content_inspect(const litryn_content_value *value,
                                     litryn_content_handle handle, litryn_content_node *out)
{
    const node *n = query(value, handle);
    if (n == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out =
        (litryn_content_node){.kind = n->kind,
                              .heading_level = n->heading_level,
                              .style_name = n->kind == LITRYN_CONTENT_STYLE && n->bytes
                                                ? (const unsigned char *)value->bytes.data + n->text
                                                : NULL,
                              .style_name_length = n->kind == LITRYN_CONTENT_STYLE ? n->bytes : 0,
                              .paragraph_style = n->paragraph_style,
                              .identity = n->identity,
                              .child_count = n->edges,
                              .property_count = n->properties,
                              .setting_count = n->settings,
                              .depth = n->depth,
                              .generator = value->generator,
                              .reference = n->reference};
    out->generator.setup_fragment = value->generator.command != NULL && !n->callback_fragment;
    return LITRYN_OK;
}

litryn_result litryn_content_child(const litryn_content_value *value, litryn_content_handle handle,
                                   size_t ordinal, litryn_content_handle *out)
{
    const node *n = query(value, handle);
    if (n == NULL || out == NULL || ordinal >= n->edges)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_content_handle){value, ((const size_t *)value->edges.data)[n->edge + ordinal]};
    return LITRYN_OK;
}

litryn_result litryn_content_bytes(const litryn_content_value *value, litryn_content_handle handle,
                                   const unsigned char **out, size_t *length)
{
    const node *n = query(value, handle);
    if (n == NULL || out == NULL || length == NULL || n->kind != LITRYN_CONTENT_TEXT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = n->bytes == 0 ? NULL : (const unsigned char *)value->bytes.data + n->text;
    *length = n->bytes;
    return LITRYN_OK;
}

litryn_result litryn_content_setting_at(const litryn_content_value *value,
                                        litryn_content_handle handle, size_t ordinal,
                                        litryn_content_setting *out)
{
    const node *n = query(value, handle);
    if (n == NULL || out == NULL || ordinal >= n->settings)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const setting_record *record =
        &((const setting_record *)value->settings.data)[n->setting + ordinal];
    *out = record->value;
    out->text = out->text_length ? (const unsigned char *)value->bytes.data + record->text : NULL;
    return LITRYN_OK;
}

bool litryn_content_setting_find(const litryn_content_value *value, litryn_content_handle handle,
                                 const char *key, litryn_content_setting *out)
{
    const node *n = query(value, handle);
    for (size_t i = 0; n != NULL && i < n->settings; ++i)
    {
        if (!strcmp(((const setting_record *)value->settings.data)[n->setting + i].value.key, key))
        {
            return litryn_content_setting_at(value, handle, i, out) == LITRYN_OK;
        }
    }
    return false;
}

litryn_result litryn_content_property_at(const litryn_content_value *value,
                                         litryn_content_handle handle, size_t ordinal,
                                         litryn_content_property *out)
{
    const node *n = query(value, handle);
    if (n == NULL || out == NULL || ordinal >= n->properties)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const property *p = &((const property *)value->properties.data)[n->property + ordinal];
    litryn_content_property result = p->value;
    if (text_property(&result))
    {
        result.as.text.data = (const unsigned char *)value->bytes.data + p->text;
    }
    *out = result;
    return LITRYN_OK;
}

/* One compact copy owned by the builder, with no schema, VM or snapshot pointer, `*bytes` long and
 * aligned as max_align_t. */
static litryn_result copy_command(litryn_content_builder *b, const litryn_content_command *command,
                                  litryn_content_command **out, size_t *bytes)
{
    if (command == NULL || command->definition.name == NULL || command->definition.name_length == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t cap = b->limits.storage_bytes - b->work.live_bytes;
    const size_t length = command->definition.name_length;
    if (cap < sizeof(*command) || length > cap - sizeof(*command))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t total = sizeof(*command) + length;
    litryn_content_command *copy = NULL;
    const litryn_result s =
        litryn_allocate(b->allocator, total, _Alignof(max_align_t), (void **)&copy);
    if (s != LITRYN_OK)
    {
        return s;
    }
    unsigned char *name = (unsigned char *)(copy + 1);
    memcpy(name, command->definition.name, length);
    *copy = *command;
    copy->definition.name = name;
    *out = copy;
    *bytes = total;
    ++b->work.allocations;
    b->work.live_bytes += total;
    if (b->work.live_bytes > b->work.peak_bytes)
    {
        b->work.peak_bytes = b->work.live_bytes;
    }
    return LITRYN_OK;
}

litryn_result litryn_content_builder_command(litryn_content_builder *b,
                                             const litryn_content_command *command)
{
    if (b == NULL || b->generator.command != NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_content_command *copy = NULL;
    const litryn_result s = copy_command(b, command, &copy, &b->command_bytes);
    if (s == LITRYN_OK)
    {
        b->generator.command = copy;
    }
    return s;
}
