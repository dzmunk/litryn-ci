#include "command_binding.h"
#include "authored_value.h"
#include "command_names.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct field_record
{
    litryn_command_field field;
    size_t ordinal;
} field_record;

typedef struct field_index
{
    litryn_command_bytes name;
    size_t field;
} field_index;

struct litryn_command_signature
{
    /* The packed field array follows this header, including on wasm32 where
     * pointers have weaker alignment than exact quantity coefficients. */
    _Alignas(field_record) litryn_allocator allocator;
    size_t allocation, count, ordered, text_bytes;
    field_record *fields;
    field_index *index;
};

_Static_assert(_Alignof(field_record) >= _Alignof(field_index), "packed signature alignment");

typedef struct bound_record
{
    litryn_command_input input;
    size_t offset;
} bound_record;

struct litryn_command_binding
{
    litryn_allocator allocator;
    litryn_command_signature *signature;
    litryn_command_association association;
    bound_record *inputs;
    size_t input_bytes;
    litryn_vector bytes;
    litryn_command_limits limits;
    litryn_command_report report;
    size_t live;
    bool storage_limit;
};

static int compare_bytes(litryn_command_bytes a, litryn_command_bytes b)
{
    const size_t n = a.length < b.length ? a.length : b.length;
    const int order = n == 0 ? 0 : memcmp(a.data, b.data, n);
    return order != 0 ? order : a.length < b.length ? -1 : a.length > b.length ? 1 : 0;
}

static int compare_fields(const void *left, const void *right)
{
    const field_record *a = left;
    const field_record *b = right;
    if (a->field.ordered != b->field.ordered)
    {
        return a->field.ordered ? -1 : 1;
    }
    if (a->field.ordered)
    {
        return a->ordinal < b->ordinal ? -1 : a->ordinal > b->ordinal ? 1 : 0;
    }
    return compare_bytes(a->field.name, b->field.name);
}

static int compare_index(const void *left, const void *right)
{
    const field_index *a = left;
    const field_index *b = right;
    return compare_bytes(a->name, b->name);
}

/* Fixed-record heapsort keeps normalization iterative and allocation-free;
 * libc qsort does not promise caller-accounted scratch storage. */
static void swap_records(unsigned char *a, unsigned char *b, size_t width)
{
    unsigned char temporary[sizeof(field_record) + sizeof(field_index)];
    memcpy(temporary, a, width);
    memcpy(a, b, width);
    memcpy(b, temporary, width);
}

static void sift_records(unsigned char *items, size_t count, size_t root, size_t width,
                         int (*compare)(const void *, const void *))
{
    while (count > 1 && root <= (count - 2) / 2)
    {
        size_t child = root * 2 + 1;
        if (child + 1 < count && compare(items + child * width, items + (child + 1) * width) < 0)
        {
            ++child;
        }
        if (compare(items + root * width, items + child * width) >= 0)
        {
            break;
        }
        swap_records(items + root * width, items + child * width, width);
        root = child;
    }
}

static void sort_records(void *records, size_t count, size_t width,
                         int (*compare)(const void *, const void *))
{
    unsigned char *items = records;
    for (size_t root = count / 2; root != 0;)
    {
        sift_records(items, count, --root, width, compare);
    }
    for (size_t end = count; end > 1;)
    {
        --end;
        swap_records(items, items + end * width, width);
        sift_records(items, end, 0, width, compare);
    }
}

static bool limits_valid(litryn_command_limits l)
{
    return l.fields && l.bytes && l.visits && l.depth && l.storage_bytes;
}

bool litryn_command_outer_valid(litryn_authored_node_info info, bool complete)
{
    const bool descendants = (info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0;
    const litryn_u32 allowed = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                               (descendants ? LITRYN_AUTHORED_NODE_INCOMPLETE : 0u);
    return info.issue_count == 0 && (info.flags & ~allowed) == 0 && (complete || descendants);
}

/* A String and a Symbol have distinct source forms and the same owned bytes once bound. */
static bool bytes_valued(litryn_command_type type)
{
    return type == LITRYN_COMMAND_STRING || type == LITRYN_COMMAND_SYMBOL;
}

/* A colour, paint or outline is its name's bytes; a list, its items' encoding. */
static bool named_valued(litryn_command_type type)
{
    return type == LITRYN_COMMAND_COLOR || type == LITRYN_COMMAND_PAINT ||
           type == LITRYN_COMMAND_GEOMETRY;
}

bool litryn_command_type_bytes(litryn_command_type type)
{
    return bytes_valued(type) || named_valued(type) || type == LITRYN_COMMAND_LIST;
}

static bool quantity_valued(litryn_command_type type)
{
    return type >= LITRYN_COMMAND_SCALAR && type <= LITRYN_COMMAND_ANGLE;
}

/* An item is a tag byte, then a quantity's bytes, a boolean's byte, or a string's or symbol's
 * length (a size_t's bytes) and its bytes. Nothing is aligned: each part is copied out. */
litryn_result litryn_command_list_append(litryn_vector *bytes, const litryn_command_value *item)
{
    if (bytes == NULL || item == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char tag = (unsigned char)item->type;
    if (quantity_valued(item->type))
    {
        unsigned char q[1 + sizeof(litryn_quantity)];
        q[0] = tag;
        memcpy(q + 1, &item->as.quantity, sizeof(litryn_quantity));
        return litryn_vector_append(bytes, q, sizeof(q));
    }
    if (item->type == LITRYN_COMMAND_BOOLEAN)
    {
        const unsigned char b[2] = {tag, item->as.boolean ? 1u : 0u};
        return litryn_vector_append(bytes, b, 2);
    }
    if (!bytes_valued(item->type) || (item->as.string.length && !item->as.string.data))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char head[1 + sizeof(size_t)];
    head[0] = tag;
    memcpy(head + 1, &item->as.string.length, sizeof(size_t));
    litryn_result s =
        litryn_vector_reserve(bytes, bytes->length + sizeof(head) + item->as.string.length);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_append(bytes, head, sizeof(head));
    }
    if (s == LITRYN_OK && item->as.string.length)
    {
        s = litryn_vector_append(bytes, item->as.string.data, item->as.string.length);
    }
    return s;
}

bool litryn_command_list_next(litryn_command_bytes list, size_t *cursor, litryn_command_value *out)
{
    if (cursor == NULL || out == NULL || *cursor >= list.length || list.data == NULL)
    {
        return false;
    }
    const size_t left = list.length - *cursor;
    const unsigned char *at = list.data + *cursor;
    const litryn_command_type type = (litryn_command_type)at[0];
    *out = (litryn_command_value){.type = type};
    if (quantity_valued(type))
    {
        if (left < 1 + sizeof(litryn_quantity))
        {
            return false;
        }
        memcpy(&out->as.quantity, at + 1, sizeof(litryn_quantity));
        *cursor += 1 + sizeof(litryn_quantity);
        return true;
    }
    if (type == LITRYN_COMMAND_BOOLEAN)
    {
        if (left < 2)
        {
            return false;
        }
        out->as.boolean = at[1] != 0;
        *cursor += 2;
        return true;
    }
    size_t length = 0;
    if (!bytes_valued(type) || left < 1 + sizeof(size_t))
    {
        return false;
    }
    memcpy(&length, at + 1, sizeof(size_t));
    if (length > left - 1 - sizeof(size_t))
    {
        return false;
    }
    out->as.string = (litryn_command_bytes){.data = at + 1 + sizeof(size_t), .length = length};
    *cursor += 1 + sizeof(size_t) + length;
    return true;
}

size_t litryn_command_list_count(litryn_command_bytes list)
{
    size_t count = 0, cursor = 0;
    litryn_command_value item;
    while (litryn_command_list_next(list, &cursor, &item))
    {
        ++count;
    }
    return count;
}

/* A list's bytes are whole items, each valid: quantities of their kind, strict UTF-8 text. */
static bool list_valid(litryn_command_bytes list)
{
    size_t cursor = 0, count = 0;
    litryn_command_value item;
    while (litryn_command_list_next(list, &cursor, &item))
    {
        if ((quantity_valued(item.type) &&
             (!litryn_quantity_is_valid(item.as.quantity) ||
              item.as.quantity.kind !=
                  (litryn_quantity_kind)(item.type - LITRYN_COMMAND_SCALAR))) ||
            (bytes_valued(item.type) &&
             !litryn_presentation_valid_text(item.as.string.data, item.as.string.length, false,
                                             NULL)) ||
            ++count > LITRYN_COMMAND_MAX_LIST_ITEMS)
        {
            return false;
        }
    }
    return cursor == list.length;
}

static bool bytes_equal(litryn_command_bytes a, litryn_command_bytes b)
{
    return compare_bytes(a, b) == 0;
}

static litryn_command_outcome admit_string(litryn_command_field f, litryn_command_bytes value)
{
    for (size_t i = 0; i < f.choice_count; ++i)
    {
        if (bytes_equal(f.choices[i], value))
        {
            return LITRYN_COMMAND_BOUND;
        }
    }
    return f.choice_count == 0 ? LITRYN_COMMAND_BOUND : LITRYN_COMMAND_NOT_IN_ENUM;
}

static litryn_command_outcome admit_quantity(litryn_command_field f, litryn_quantity value)
{
    return f.integer && value.as.scalar.denominator != 1 ? LITRYN_COMMAND_NOT_INTEGER
                                                         : LITRYN_COMMAND_BOUND;
}

static bool quantity_of_field(litryn_command_field f, litryn_quantity value)
{
    return litryn_quantity_is_valid(value) &&
           value.kind == (litryn_quantity_kind)(f.type - LITRYN_COMMAND_SCALAR);
}

static bool constraints_valid(litryn_command_field f)
{
    if ((f.choice_count != 0 && (f.type != LITRYN_COMMAND_SYMBOL || f.choices == NULL ||
                                 f.choice_count > LITRYN_COMMAND_MAX_CHOICES)) ||
        (f.integer && f.type != LITRYN_COMMAND_SCALAR) || (f.subject && f.ordered))
    {
        return false;
    }
    for (size_t i = 0; i < f.choice_count; ++i)
    {
        if (!litryn_presentation_valid_text(f.choices[i].data, f.choices[i].length, false, NULL))
        {
            return false;
        }
        for (size_t j = 0; j < i; ++j)
        {
            if (bytes_equal(f.choices[i], f.choices[j]))
            {
                return false;
            }
        }
    }
    return true;
}

static bool default_valid(litryn_command_field f)
{
    const litryn_command_value v = f.default_value;
    if (v.type != f.type)
    {
        return false;
    }
    if (bytes_valued(f.type))
    {
        return litryn_presentation_valid_text(v.as.string.data, v.as.string.length, false, NULL) &&
               admit_string(f, v.as.string) == LITRYN_COMMAND_BOUND;
    }
    if (f.type == LITRYN_COMMAND_LIST)
    {
        return list_valid(v.as.string);
    }
    /* A colour default is written out, an RGB colour: a name needs the document. */
    if (f.type == LITRYN_COMMAND_COLOR)
    {
        return v.as.string.length == 0 && v.rgb <= 0xffffffu;
    }
    if (f.type == LITRYN_COMMAND_BOOLEAN)
    {
        return true;
    }
    if (quantity_valued(f.type))
    {
        return quantity_of_field(f, v.as.quantity) &&
               admit_quantity(f, v.as.quantity) == LITRYN_COMMAND_BOUND;
    }
    return false;
}

/* Charges one copied attribute against the schema text allowance. */
static bool charge_text(litryn_command_bytes text, size_t limit, size_t *bytes)
{
    if (text.length > limit - *bytes)
    {
        return false;
    }
    *bytes += text.length;
    return true;
}

litryn_result litryn_command_signature_create(litryn_allocator allocator,
                                              const litryn_command_field *fields, size_t count,
                                              litryn_command_limits limits,
                                              litryn_command_outcome *outcome,
                                              litryn_command_signature **out)
{
    if (!litryn_allocator_is_valid(allocator) || out == NULL || outcome == NULL ||
        !limits_valid(limits) || (count != 0 && fields == NULL) ||
        count > (SIZE_MAX - sizeof(litryn_command_signature)) /
                    (sizeof(field_record) + sizeof(field_index)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > limits.fields)
    {
        *outcome = LITRYN_COMMAND_LIMIT;
        return LITRYN_OK;
    }
    size_t bytes = 0;
    size_t ordered = 0;
    size_t choices = 0;
    size_t subjects = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_command_field f = fields[i];
        if (!charge_text(f.name, limits.bytes, &bytes))
        {
            *outcome = LITRYN_COMMAND_LIMIT;
            return LITRYN_OK;
        }
        if (!litryn_name_valid(f.name.data, f.name.length, false) ||
            f.type < LITRYN_COMMAND_STRING || f.type > LITRYN_COMMAND_LIST ||
            (f.ordered && (f.type != LITRYN_COMMAND_CONTENT || f.has_default)) ||
            (f.subject && subjects++ != 0) || !constraints_valid(f))
        {
            *outcome = LITRYN_COMMAND_INVALID_SCHEMA;
            return LITRYN_OK;
        }
        ordered += f.ordered ? 1u : 0u;
        choices += f.choice_count; /* Each is at most the fixed per-field bound. */
        for (size_t j = 0; j < f.choice_count; ++j)
        {
            if (!charge_text(f.choices[j], limits.bytes, &bytes))
            {
                *outcome = LITRYN_COMMAND_LIMIT;
                return LITRYN_OK;
            }
        }
        if (f.has_default)
        {
            if (f.type == LITRYN_COMMAND_CONTENT)
            {
                *outcome = LITRYN_COMMAND_UNSUPPORTED_DEFAULT;
                return LITRYN_OK;
            }
            if (litryn_command_type_bytes(f.type))
            {
                if (f.default_value.as.string.length > limits.bytes - bytes)
                {
                    *outcome = LITRYN_COMMAND_LIMIT;
                    return LITRYN_OK;
                }
                bytes += f.default_value.as.string.length;
            }
            if (!default_valid(f))
            {
                *outcome = LITRYN_COMMAND_INVALID_SCHEMA;
                return LITRYN_OK;
            }
        }
    }
    const size_t fixed =
        sizeof(litryn_command_signature) + count * (sizeof(field_record) + sizeof(field_index));
    if (choices > (SIZE_MAX - fixed) / sizeof(litryn_command_bytes) ||
        bytes > SIZE_MAX - fixed - choices * sizeof(litryn_command_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t allocation = fixed + choices * sizeof(litryn_command_bytes) + bytes;
    if (allocation > PTRDIFF_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (allocation > limits.storage_bytes)
    {
        *outcome = LITRYN_COMMAND_LIMIT;
        return LITRYN_OK;
    }
    litryn_command_signature *s = NULL;
    litryn_result status =
        litryn_allocate(allocator, allocation, _Alignof(max_align_t), (void **)&s);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *s = (litryn_command_signature){.allocator = allocator,
                                    .allocation = allocation,
                                    .count = count,
                                    .ordered = ordered,
                                    .text_bytes = bytes};
    s->fields = (field_record *)(s + 1);
    s->index = (field_index *)(s->fields + count);
    litryn_command_bytes *choice = (litryn_command_bytes *)(s->index + count);
    unsigned char *text = (unsigned char *)(choice + choices);
    for (size_t i = 0; i < count; ++i)
    {
        s->fields[i] = (field_record){.field = fields[i], .ordinal = i};
        litryn_command_field *f = &s->fields[i].field;
        memcpy(text, f->name.data, f->name.length);
        f->name.data = text;
        text += f->name.length;
        if (f->choice_count != 0)
        {
            const litryn_command_bytes *from = f->choices;
            f->choices = choice;
            for (size_t j = 0; j < f->choice_count; ++j)
            {
                choice[j] = from[j];
                if (choice[j].length != 0)
                {
                    memcpy(text, choice[j].data, choice[j].length);
                }
                choice[j].data = text;
                text += choice[j].length;
            }
            choice += f->choice_count;
        }
        if (f->has_default && litryn_command_type_bytes(f->type))
        {
            if (f->default_value.as.string.length != 0)
            {
                memcpy(text, f->default_value.as.string.data, f->default_value.as.string.length);
            }
            f->default_value.as.string.data = text;
            text += f->default_value.as.string.length;
        }
    }
    sort_records(s->fields, count, sizeof(field_record), compare_fields);
    for (size_t i = 0; i < count; ++i)
    {
        s->index[i] = (field_index){.name = s->fields[i].field.name, .field = i};
    }
    sort_records(s->index, count, sizeof(field_index), compare_index);
    for (size_t i = 1; i < count; ++i)
    {
        if (compare_bytes(s->index[i - 1].name, s->index[i].name) == 0)
        {
            litryn_command_signature_destroy(s);
            *outcome = LITRYN_COMMAND_INVALID_SCHEMA;
            return LITRYN_OK;
        }
    }
    *outcome = LITRYN_COMMAND_BOUND;
    *out = s;
    return LITRYN_OK;
}

void litryn_command_signature_destroy(litryn_command_signature *s)
{
    if (s != NULL)
    {
        litryn_deallocate(s->allocator, s, s->allocation, _Alignof(max_align_t));
    }
}

size_t litryn_command_signature_count(const litryn_command_signature *s)
{
    return s == NULL ? 0 : s->count;
}

litryn_result litryn_command_signature_field(const litryn_command_signature *s, size_t i,
                                             litryn_command_field *out)
{
    if (s == NULL || out == NULL || i >= s->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = s->fields[i].field;
    return LITRYN_OK;
}

const char *litryn_command_type_name(litryn_command_type type)
{
    /* The source's type names (LANGUAGE_12 §12). */
    static const char *const names[] = {"string",     "boolean", "number",   "length",
                                        "percentage", "angle",   "content",  "symbol",
                                        "color",      "paint",   "geometry", "list"};
    return type >= LITRYN_COMMAND_STRING && type <= LITRYN_COMMAND_LIST ? names[type] : "";
}

typedef struct message_writer
{
    unsigned char *out;
    size_t capacity, length;
} message_writer;

static void put_bytes(message_writer *w, const void *bytes, size_t length)
{
    const size_t n = length < w->capacity - w->length ? length : w->capacity - w->length;
    if (n != 0)
    {
        memcpy(w->out + w->length, bytes, n);
        w->length += n;
    }
}

static void put_text(message_writer *w, const char *text)
{
    put_bytes(w, text, strlen(text));
}

static void put_rational(message_writer *w, litryn_quantity_rational r, const char *suffix)
{
    char text[64];
    const int n =
        r.denominator == 1
            ? snprintf(text, sizeof(text), "%s%llu%s", r.negative ? "-" : "",
                       (unsigned long long)r.numerator, suffix)
            : snprintf(text, sizeof(text), "%s%llu/%llu%s", r.negative ? "-" : "",
                       (unsigned long long)r.numerator, (unsigned long long)r.denominator, suffix);
    if (n > 0)
    {
        put_bytes(w, text, (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1);
    }
}

static void put_quantity(message_writer *w, litryn_quantity q)
{
    if (q.kind == LITRYN_QUANTITY_LENGTH)
    {
        put_rational(w, q.as.length.absolute, "in");
        if (q.as.length.em.numerator != 0)
        {
            put_text(w, " + ");
            put_rational(w, q.as.length.em, "em");
        }
    }
    else if (q.kind == LITRYN_QUANTITY_RATIO)
    {
        put_rational(w, q.as.ratio, " of its basis");
    }
    else if (q.kind == LITRYN_QUANTITY_ANGLE)
    {
        put_rational(w, q.as.angle, "deg");
    }
    else
    {
        put_rational(w, q.as.scalar, "");
    }
}

size_t litryn_command_quantity_text(litryn_quantity value, unsigned char *out, size_t capacity)
{
    message_writer w = {.out = out, .capacity = out == NULL ? 0 : capacity};
    put_quantity(&w, value);
    return w.length;
}

static const char *quantity_cause(litryn_quantity_outcome outcome)
{
    switch (outcome)
    {
        case LITRYN_QUANTITY_UNKNOWN_UNIT:
            return "uses an unknown unit";
        case LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED:
            return "uses a contextual unit with no supported basis";
        case LITRYN_QUANTITY_CONTEXT_REQUIRED:
            return "needs a context that is not available here";
        case LITRYN_QUANTITY_TYPE_ERROR:
            return "combines kinds the quantity algebra does not admit";
        case LITRYN_QUANTITY_DIVIDE_BY_ZERO:
            return "divides by zero";
        case LITRYN_QUANTITY_OVERFLOW:
            return "does not fit exact 64-bit coefficients";
        default:
            return "is not a quantity";
    }
}

static size_t subject_of(const litryn_command_signature *s);

size_t litryn_command_explain(const litryn_command_signature *s, const litryn_command_report *r,
                              unsigned char *out, size_t capacity)
{
    if (s == NULL || r == NULL || (out == NULL && capacity != 0))
    {
        return 0;
    }
    message_writer w = {.out = out, .capacity = capacity};
    const bool known = r->field < s->count;
    litryn_command_field f = {0};
    if (known)
    {
        f = s->fields[r->field].field;
        put_text(&w, f.ordered ? "input `" : "option `");
        put_bytes(&w, f.name.data, f.name.length);
        put_text(&w, "` ");
    }
    switch (r->outcome)
    {
        case LITRYN_COMMAND_INPUT_COUNT:
        {
            char text[64];
            const int n = snprintf(text, sizeof(text), "expects %llu attached Content input(s)",
                                   (unsigned long long)s->ordered);
            w.length = 0;
            put_bytes(&w, text, n > 0 ? (size_t)n : 0);
            break;
        }
        case LITRYN_COMMAND_UNKNOWN_INPUT:
            w.length = 0;
            put_text(&w, "has no such option; it accepts:");
            for (size_t i = s->ordered; i < s->count; ++i)
            {
                put_text(&w, i == s->ordered ? " " : ", ");
                put_bytes(&w, s->fields[i].field.name.data, s->fields[i].field.name.length);
            }
            if (s->ordered == s->count)
            {
                put_text(&w, " nothing");
            }
            break;
        case LITRYN_COMMAND_DUPLICATE_INPUT:
            put_text(&w, "is supplied more than once");
            break;
        case LITRYN_COMMAND_MISSING_INPUT:
            put_text(&w, "is required, a ");
            put_text(&w, litryn_command_type_name(f.type));
            break;
        case LITRYN_COMMAND_POSITIONAL_INPUT:
            w.length = 0;
            put_text(&w, subject_of(s) != SIZE_MAX
                             ? "only the first argument, the subject, may omit its name"
                             : "arguments must be named, as in name: value");
            break;
        case LITRYN_COMMAND_TYPE_ERROR:
        case LITRYN_COMMAND_INVALID_VALUE:
            put_text(&w, "expects a ");
            put_text(&w, litryn_command_type_name(f.type));
            break;
        case LITRYN_COMMAND_UNSUPPORTED_VALUE:
            put_text(&w, "expects a ");
            put_text(&w, litryn_command_type_name(f.type));
            put_text(&w, f.type == LITRYN_COMMAND_COLOR || f.type == LITRYN_COMMAND_PAINT
                             ? "; a CMYK, Lab, spot or tint colour, or a gradient, reaches Lua "
                               "by its \\let name"
                         : f.type == LITRYN_COMMAND_GEOMETRY
                             ? "; an outline reaches Lua by its \\let name"
                         : f.type == LITRYN_COMMAND_LIST
                             ? "; a list holds numbers, quantities, strings, names and booleans, "
                               "and is written out or names the document's own \\let list"
                             : "; Symbols are not coerced and Lua is not evaluated in arguments");
            break;
        case LITRYN_COMMAND_QUANTITY_ERROR:
            put_text(&w, "expects a ");
            put_text(&w, litryn_command_type_name(f.type));
            put_text(&w, "; this value ");
            put_text(&w, quantity_cause(r->quantity_outcome));
            break;
        case LITRYN_COMMAND_NOT_IN_ENUM:
            put_text(&w, "must be one of:");
            for (size_t i = 0; i < f.choice_count; ++i)
            {
                put_text(&w, i == 0 ? " " : ", ");
                put_bytes(&w, f.choices[i].data, f.choices[i].length);
            }
            break;
        case LITRYN_COMMAND_NOT_INTEGER:
            put_text(&w, "must be a whole number");
            break;
        case LITRYN_COMMAND_LIMIT:
            w.length = 0;
            put_text(&w, "the call exceeds the binding limits");
            break;
        default:
            w.length = 0;
            put_text(&w, "the call is not a complete invocation of this command");
            break;
    }
    return w.length;
}

static void *binding_allocate(void *user, size_t bytes, size_t alignment)
{
    litryn_command_binding *b = user;
    if (bytes > b->limits.storage_bytes - b->live)
    {
        b->storage_limit = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(b->allocator, bytes, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    b->live += bytes;
    ++b->report.work.allocations;
    if (b->live > b->report.work.peak_bytes)
    {
        b->report.work.peak_bytes = b->live;
    }
    return p;
}

static void binding_release(void *user, void *p, size_t bytes, size_t alignment)
{
    litryn_command_binding *b = user;
    litryn_deallocate(b->allocator, p, bytes, alignment);
    if (p != NULL)
    {
        b->live -= bytes;
    }
}

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result refuse(litryn_command_binding *b, litryn_command_outcome outcome,
                            litryn_authored_handle subject)
{
    b->report.outcome = outcome;
    b->report.subject = subject;
    return LITRYN_OK;
}

static litryn_result origin(const litryn_command_bind_request *r, litryn_authored_handle h,
                            litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->authored, h, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(r->authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result read_segment(litryn_command_binding *b, const litryn_command_bind_request *r,
                                  litryn_authored_handle h, size_t segments,
                                  litryn_command_bytes *out)
{
    TRY(litryn_flow_charge(&b->report.work.flow, LITRYN_FLOW_LIMIT_VISITS, 1));
    ++b->report.work.names;
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(r->authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(r->authored, name, &count));
    if (count != segments)
    {
        *out = (litryn_command_bytes){0};
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_name_segment(r->authored, name, segments - 1, &o));
    TRY(litryn_flow_charge(&b->report.work.flow, LITRYN_FLOW_LIMIT_BYTES, o.length));
    if (o.length > SIZE_MAX - b->bytes.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t start = b->bytes.length;
    TRY(litryn_vector_reserve(&b->bytes, start + o.length));
    unsigned char *data = (unsigned char *)b->bytes.data + start;
    TRY(litryn_authored_result_copy_origin(r->authored, &o, r->source_id, r->source, data));
    b->report.work.source_bytes += o.length;
    b->bytes.length += o.length;
    *out = (litryn_command_bytes){.data = data, .length = o.length};
    return LITRYN_OK;
}

static litryn_result read_name(litryn_command_binding *b, const litryn_command_bind_request *r,
                               litryn_authored_handle h, litryn_command_bytes *out)
{
    return read_segment(b, r, h, 1, out);
}

/* The field a call's unnamed first argument binds to, or SIZE_MAX. */
static size_t subject_of(const litryn_command_signature *s)
{
    for (size_t i = 0; i < s->count; ++i)
    {
        if (s->fields[i].field.subject)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

static size_t lookup(const litryn_command_signature *s, litryn_command_bytes name)
{
    size_t lo = 0;
    size_t hi = s->count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const int order = compare_bytes(name, s->index[mid].name);
        if (order == 0)
        {
            return s->index[mid].field;
        }
        if (order < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    return SIZE_MAX;
}

/* Appends a value's whole source bytes, a name's qualified spelling (`house.rust`). */
static litryn_result copy_spelling(litryn_command_binding *b, const litryn_command_bind_request *r,
                                   litryn_authored_handle h)
{
    litryn_authored_origin o;
    TRY(origin(r, h, &o));
    TRY(litryn_flow_charge(&b->report.work.flow, LITRYN_FLOW_LIMIT_BYTES, o.length));
    if (o.length > SIZE_MAX - b->bytes.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t start = b->bytes.length;
    TRY(litryn_vector_reserve(&b->bytes, start + o.length));
    TRY(litryn_authored_result_copy_origin(r->authored, &o, r->source_id, r->source,
                                           (unsigned char *)b->bytes.data + start));
    b->bytes.length += o.length;
    b->report.work.source_bytes += o.length;
    return LITRYN_OK;
}

/* A colour, paint or outline: a name the calling document declares (or a built-in colour), kept as
 * written; or a colour written out, which Lua carries only as RGB (amendment 16). */
static litryn_result decode_named(litryn_command_binding *b, const litryn_command_bind_request *r,
                                  litryn_command_field f, litryn_authored_handle h,
                                  litryn_command_input *input)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (n.kind == LITRYN_AUTHORED_LUA)
    {
        return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
    }
    if (r->values == NULL || r->values->read == NULL)
    {
        return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
    }
    litryn_command_resolved got = {.list = litryn_authored_handle_null()};
    TRY(r->values->read(r->values->user, h, f.type, &got));
    if (!got.admitted)
    {
        return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        return copy_spelling(b, r, h);
    }
    if (f.type == LITRYN_COMMAND_GEOMETRY || !got.rgb_colour)
    {
        return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
    }
    input->value.rgb = got.rgb & 0xffffffu;
    return LITRYN_OK;
}

/* One item of a list: a number, a quantity (reading the document's names where it has them), a
 * string, a name or a boolean. A list or record inside is no item. */
static litryn_result decode_item(litryn_command_binding *b, const litryn_command_bind_request *r,
                                 litryn_authored_handle h, bool *admitted)
{
    *admitted = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (n.flags != 0 || n.issue_count != 0)
    {
        return LITRYN_OK;
    }
    litryn_command_value item = {.type = LITRYN_COMMAND_SYMBOL};
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        litryn_vector text;
        TRY(litryn_vector_init(&text, b->bytes.allocator, 1, 1));
        bool valid = false;
        size_t read = 0;
        litryn_result s = litryn_authored_decode_string(r->source, r->source_id, r->authored, h,
                                                        &b->report.work.flow, &text, &read, &valid);
        b->report.work.source_bytes += read;
        item = (litryn_command_value){.type = LITRYN_COMMAND_STRING,
                                      .as.string = {.data = text.data, .length = text.length}};
        if (s == LITRYN_OK && valid)
        {
            s = litryn_command_list_append(&b->bytes, &item);
            *admitted = s == LITRYN_OK;
        }
        litryn_vector_destroy(&text);
        return s;
    }
    if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        litryn_u32 scalar;
        TRY(litryn_authored_result_scalar(r->authored, h, &scalar));
        item = (litryn_command_value){.type = LITRYN_COMMAND_BOOLEAN, .as.boolean = scalar != 0};
        *admitted = true;
        return litryn_command_list_append(&b->bytes, &item);
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        /* A name the document gives a quantity is that quantity; any other is a name. */
        litryn_quantity_evaluation q = {.outcome = LITRYN_QUANTITY_INVALID_VALUE};
        if (r->names != NULL)
        {
            TRY(litryn_quantity_evaluate_named(b->bytes.allocator, r->source, r->source_id,
                                               r->authored, h, r->names, &b->report.work.flow, &q));
        }
        if (q.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            unsigned char head[1 + sizeof(size_t)] = {(unsigned char)LITRYN_COMMAND_SYMBOL};
            const size_t at = b->bytes.length;
            TRY(litryn_vector_append(&b->bytes, head, sizeof(head)));
            TRY(copy_spelling(b, r, h));
            const size_t length = b->bytes.length - at - sizeof(head);
            memcpy((unsigned char *)b->bytes.data + at + 1, &length, sizeof(size_t));
            *admitted = true;
            return LITRYN_OK;
        }
        item = (litryn_command_value){
            .type = (litryn_command_type)(LITRYN_COMMAND_SCALAR + (int)q.value.kind),
            .as.quantity = q.value};
        *admitted = true;
        return litryn_command_list_append(&b->bytes, &item);
    }
    if (n.kind != LITRYN_AUTHORED_NUMBER_LITERAL && n.kind != LITRYN_AUTHORED_UNARY &&
        n.kind != LITRYN_AUTHORED_BINARY && n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(b->bytes.allocator, r->source, r->source_id, r->authored, h,
                                       r->names, &b->report.work.flow, &q));
    b->report.work.quantity_nodes += q.nodes_visited;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        b->report.quantity_outcome = q.outcome;
        return LITRYN_OK;
    }
    item = (litryn_command_value){
        .type = (litryn_command_type)(LITRYN_COMMAND_SCALAR + (int)q.value.kind),
        .as.quantity = q.value};
    *admitted = true;
    return litryn_command_list_append(&b->bytes, &item);
}

/* A list written out, `[3pt, 2pt]`, or a `\let` list by name, the document's or a library's,
 * whose items read the names of the source that holds them; a refusal inside a library's is
 * located at the name. */
static litryn_result decode_list(litryn_command_binding *b, const litryn_command_bind_request *r,
                                 litryn_command_field f, litryn_authored_handle h,
                                 litryn_command_input *input)
{
    (void)f;
    (void)input;
    litryn_command_bind_request held;
    const litryn_authored_handle spelled = h;
    bool foreign = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        if (r->values == NULL || r->values->read == NULL)
        {
            return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
        }
        litryn_command_resolved got = {.list = litryn_authored_handle_null()};
        TRY(r->values->read(r->values->user, h, LITRYN_COMMAND_LIST, &got));
        if (!got.admitted)
        {
            return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
        }
        if (!litryn_authored_handle_is_valid(got.list))
        {
            return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
        }
        if (got.list_authored != NULL)
        {
            held = *r;
            held.source = got.list_source;
            held.source_id = got.list_id;
            held.authored = got.list_authored;
            held.names = got.list_names;
            r = &held;
            foreign = true;
        }
        const litryn_authored_handle named = got.list;
        TRY(litryn_authored_result_node(r->authored, named, &n));
        h = named;
    }
    if (n.kind != LITRYN_AUTHORED_SEQUENCE || n.flags != 0 || n.issue_count != 0 ||
        n.child_count != 0)
    {
        return refuse(b, LITRYN_COMMAND_TYPE_ERROR, foreign ? spelled : h);
    }
    if (n.entry_count > LITRYN_COMMAND_MAX_LIST_ITEMS)
    {
        return refuse(b, LITRYN_COMMAND_LIMIT, foreign ? spelled : h);
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        TRY(litryn_flow_charge(&b->report.work.flow, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(r->authored, h, i, &e));
        bool admitted = false;
        TRY(decode_item(b, r, e.target, &admitted));
        if (!admitted)
        {
            return refuse(b,
                          b->report.quantity_outcome != LITRYN_QUANTITY_EVALUATED
                              ? LITRYN_COMMAND_QUANTITY_ERROR
                              : LITRYN_COMMAND_UNSUPPORTED_VALUE,
                          foreign ? spelled : e.target);
        }
    }
    return LITRYN_OK;
}

static litryn_result decode_value(litryn_command_binding *b, const litryn_command_bind_request *r,
                                  size_t field, litryn_authored_handle h, bool trailing)
{
    litryn_command_input *input = &b->inputs[field].input;
    const litryn_command_field f = b->signature->fields[field].field;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, h, &n));
    TRY(origin(r, h, &input->value_origin));
    input->authored_value = h;
    input->value.type = f.type;
    if (f.type == LITRYN_COMMAND_CONTENT)
    {
        if (!trailing)
        {
            if (n.kind != LITRYN_AUTHORED_CONTENT_VALUE || n.child_count != 1 ||
                !litryn_command_outer_valid(n, true))
            {
                return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
            }
            TRY(litryn_authored_result_child(r->authored, h, 0, &h));
        }
        litryn_authored_node_info body;
        TRY(litryn_authored_result_node(r->authored, h, &body));
        if (body.kind != LITRYN_AUTHORED_CONTENT || !litryn_command_outer_valid(body, true))
        {
            return refuse(b, LITRYN_COMMAND_INVALID_INVOCATION, h);
        }
        const litryn_content_binding binding = {.source = r->source,
                                                .authored = r->authored,
                                                .reference = {.input_ordinal = field,
                                                              .identity = r->identity,
                                                              .version = r->version,
                                                              .source_id = r->source_id,
                                                              .revision = r->revision,
                                                              .source_length = r->source_length,
                                                              .content = h}};
        TRY(litryn_content_check_binding(&binding));
        input->value.as.content = binding.reference;
        return LITRYN_OK;
    }
    if (named_valued(f.type) || f.type == LITRYN_COMMAND_LIST)
    {
        if (n.flags != 0)
        {
            return refuse(b, LITRYN_COMMAND_INVALID_VALUE, h);
        }
        const size_t start = b->bytes.length;
        TRY(f.type == LITRYN_COMMAND_LIST ? decode_list(b, r, f, h, input)
                                          : decode_named(b, r, f, h, input));
        if (b->report.outcome != LITRYN_COMMAND_BOUND)
        {
            return LITRYN_OK;
        }
        /* Temporary offset; repaired once byte storage stops growing. */
        input->value.as.string = (litryn_command_bytes){.length = b->bytes.length - start};
        b->inputs[field].offset = start;
        b->report.work.decoded_bytes += input->value.as.string.length;
        return LITRYN_OK;
    }
    const bool names_symbol = f.type == LITRYN_COMMAND_SYMBOL;
    /* A quantity argument may read a shared value or a value function where the caller has them. */
    const bool scoped =
        r->names != NULL && quantity_valued(f.type) &&
        (n.kind == LITRYN_AUTHORED_SYMBOL || n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION);
    if (n.kind == LITRYN_AUTHORED_LUA ||
        (n.kind == LITRYN_AUTHORED_SYMBOL && !names_symbol && !scoped))
    {
        return refuse(b, LITRYN_COMMAND_UNSUPPORTED_VALUE, h);
    }
    if (n.flags != 0)
    {
        return refuse(b, LITRYN_COMMAND_INVALID_VALUE, h);
    }
    if (bytes_valued(f.type))
    {
        const size_t start = b->bytes.length;
        if (n.kind == LITRYN_AUTHORED_SYMBOL && names_symbol)
        {
            litryn_command_bytes spelling;
            TRY(read_name(b, r, h, &spelling));
            if (spelling.length == 0)
            {
                return refuse(b, LITRYN_COMMAND_INVALID_VALUE, h);
            }
        }
        else
        {
            if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || f.type == LITRYN_COMMAND_SYMBOL)
            {
                return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
            }
            bool valid = false;
            size_t read = 0;
            TRY(litryn_authored_decode_string(r->source, r->source_id, r->authored, h,
                                              &b->report.work.flow, &b->bytes, &read, &valid));
            b->report.work.source_bytes += read;
            if (!valid)
            {
                return refuse(b, LITRYN_COMMAND_INVALID_VALUE, h);
            }
        }
        /* Temporary offset; repaired once byte storage stops growing. */
        input->value.as.string = (litryn_command_bytes){.length = b->bytes.length - start};
        b->report.work.decoded_bytes += input->value.as.string.length;
        b->inputs[field].offset = start;
        const litryn_command_bytes decoded = {.data = (const unsigned char *)b->bytes.data + start,
                                              .length = input->value.as.string.length};
        const litryn_command_outcome admitted = admit_string(f, decoded);
        input->value.as.string.data = NULL;
        return admitted == LITRYN_COMMAND_BOUND ? LITRYN_OK : refuse(b, admitted, h);
    }
    if (f.type == LITRYN_COMMAND_BOOLEAN)
    {
        if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
        {
            return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
        }
        litryn_u32 scalar;
        TRY(litryn_authored_result_scalar(r->authored, h, &scalar));
        input->value.as.boolean = scalar != 0;
        return LITRYN_OK;
    }
    if (n.kind != LITRYN_AUTHORED_NUMBER_LITERAL && n.kind != LITRYN_AUTHORED_UNARY &&
        n.kind != LITRYN_AUTHORED_BINARY && !scoped)
    {
        return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
    }
    litryn_quantity_evaluation q;
    TRY(litryn_quantity_evaluate_named(b->bytes.allocator, r->source, r->source_id, r->authored, h,
                                       r->names, &b->report.work.flow, &q));
    b->report.work.quantity_nodes += q.nodes_visited;
    b->report.work.source_bytes += q.spelling_bytes;
    b->report.quantity_outcome = q.outcome;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return refuse(b, LITRYN_COMMAND_QUANTITY_ERROR, h);
    }
    if (q.value.kind != (litryn_quantity_kind)(f.type - LITRYN_COMMAND_SCALAR))
    {
        return refuse(b, LITRYN_COMMAND_TYPE_ERROR, h);
    }
    input->value.as.quantity = q.value;
    const litryn_command_outcome admitted = admit_quantity(f, q.value);
    return admitted == LITRYN_COMMAND_BOUND ? LITRYN_OK : refuse(b, admitted, h);
}

static litryn_result initialize(litryn_command_binding *b, const litryn_command_bind_request *r)
{
    const litryn_allocator a = {
        .user = b, .allocate = binding_allocate, .deallocate = binding_release};
    TRY(litryn_vector_init(&b->bytes, a, 1, 1));
    const litryn_command_signature *old = r->signature;
    if (old->count > r->limits.fields || old->text_bytes > r->limits.bytes)
    {
        return refuse(b, LITRYN_COMMAND_LIMIT, r->invocation);
    }
    TRY(litryn_allocate(a, old->allocation, _Alignof(max_align_t), (void **)&b->signature));
    litryn_command_signature *s = b->signature;
    memcpy(s, old, old->allocation);
    s->allocator = a;
    s->fields = (field_record *)(s + 1);
    s->index = (field_index *)(s->fields + s->count);
    const unsigned char *const from = (const unsigned char *)old;
    const unsigned char *const to = (const unsigned char *)s;
#define REBASE(bytes_) \
    do \
    { \
        if ((bytes_).data != NULL) \
            (bytes_).data = to + ((bytes_).data - from); \
    } while (0)
    for (size_t i = 0; i < s->count; ++i)
    {
        litryn_command_field *f = &s->fields[i].field;
        REBASE(f->name);
        if (f->has_default && litryn_command_type_bytes(f->type))
        {
            REBASE(f->default_value.as.string);
        }
        if (f->choice_count != 0)
        {
            litryn_command_bytes *choices =
                (litryn_command_bytes *)(void *)(s->index + s->count) +
                (f->choices -
                 (const litryn_command_bytes *)(const void *)(old->index + old->count));
            for (size_t j = 0; j < f->choice_count; ++j)
            {
                REBASE(choices[j]);
            }
            f->choices = choices;
        }
        REBASE(s->index[i].name);
    }
#undef REBASE
    if (s->count > SIZE_MAX / sizeof(bound_record))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    b->input_bytes = s->count * sizeof(bound_record);
    if (b->input_bytes != 0)
    {
        TRY(litryn_allocate(a, b->input_bytes, _Alignof(max_align_t), (void **)&b->inputs));
        memset(b->inputs, 0, b->input_bytes);
    }
    for (size_t i = 0; i < s->count; ++i)
    {
        const litryn_command_field f = s->fields[i].field;
        b->inputs[i].input = (litryn_command_input){
            .presence = f.has_default ? LITRYN_COMMAND_DEFAULTED : LITRYN_COMMAND_ABSENT,
            .value = f.has_default ? f.default_value : (litryn_command_value){.type = f.type},
            .source_ordinal = SIZE_MAX};
    }
    b->report.work.fields = s->count;
    return LITRYN_OK;
}

static litryn_result bind(litryn_command_binding *b, const litryn_command_bind_request *r)
{
    TRY(initialize(b, r));
    if (b->report.outcome != LITRYN_COMMAND_BOUND)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(r->authored, r->invocation, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_origin whole;
    TRY(origin(r, r->invocation, &whole));
    if (!litryn_authored_result_origin_source(r->authored, &whole, r->source_id, r->source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Its own file's bytes, the main file's or one it
                                                 includes (LANGUAGE_12 §7). */
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(r->authored, r->invocation, &construct));
    if (!litryn_command_outer_valid(n, construct.complete) || !construct.has_name ||
        n.child_count != 0 || n.reference_count != 0)
    {
        return refuse(b, LITRYN_COMMAND_INVALID_INVOCATION, r->invocation);
    }
    litryn_command_bytes name;
    TRY(read_segment(b, r, r->invocation, r->qualified ? 2 : 1, &name));
    if (compare_bytes(name, r->name) != 0)
    {
        return refuse(b, LITRYN_COMMAND_NAME_MISMATCH, r->invocation);
    }
    size_t ordered = 0;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        TRY(litryn_flow_charge(&b->report.work.flow, LITRYN_FLOW_LIMIT_VISITS, 1));
        ++b->report.work.entries;
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(r->authored, r->invocation, i, &entry));
        size_t index = SIZE_MAX;
        litryn_authored_handle value = entry.target;
        const bool trailing = entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
        if (trailing)
        {
            if (ordered == b->signature->ordered)
            {
                /* An empty body after a command that takes none means nothing. */
                litryn_authored_node_info body;
                TRY(litryn_authored_result_node(r->authored, entry.target, &body));
                if (body.child_count == 0 && body.entry_count == 0 && body.flags == 0 &&
                    body.issue_count == 0)
                {
                    continue;
                }
                return refuse(b, LITRYN_COMMAND_INPUT_COUNT, entry.target);
            }
            index = ordered++;
        }
        else if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_node(r->authored, entry.target, &binding));
            if (binding.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
            {
                /* Only the first argument may omit its name, and only for the subject. */
                index = i == 0 ? subject_of(b->signature) : SIZE_MAX;
                litryn_authored_entry child;
                if (index == SIZE_MAX || binding.entry_count != 1 ||
                    litryn_authored_result_entry(r->authored, entry.target, 0, &child) !=
                        LITRYN_OK ||
                    child.kind != LITRYN_AUTHORED_ENTRY_VALUE)
                {
                    return refuse(b, LITRYN_COMMAND_POSITIONAL_INPUT, entry.target);
                }
                value = child.target;
            }
            else
            {
                if (binding.kind != LITRYN_AUTHORED_BINDING || binding.entry_count != 1 ||
                    binding.child_count != 0 || !litryn_command_outer_valid(binding, true))
                {
                    return refuse(b, LITRYN_COMMAND_INVALID_INVOCATION, entry.target);
                }
                TRY(read_name(b, r, entry.target, &name));
                index = lookup(b->signature, name);
                if (index == SIZE_MAX || b->signature->fields[index].field.ordered)
                {
                    return refuse(b, LITRYN_COMMAND_UNKNOWN_INPUT, entry.target);
                }
                litryn_authored_entry child;
                TRY(litryn_authored_result_entry(r->authored, entry.target, 0, &child));
                if (child.kind != LITRYN_AUTHORED_ENTRY_VALUE)
                {
                    return refuse(b, LITRYN_COMMAND_INVALID_INVOCATION, entry.target);
                }
                value = child.target;
            }
        }
        else
        {
            return refuse(b, LITRYN_COMMAND_INVALID_INVOCATION, entry.target);
        }
        b->report.field = index;
        litryn_command_input *input = &b->inputs[index].input;
        if (input->presence == LITRYN_COMMAND_SUPPLIED)
        {
            return refuse(b, LITRYN_COMMAND_DUPLICATE_INPUT, entry.target);
        }
        input->presence = LITRYN_COMMAND_SUPPLIED;
        input->has_supplier = true;
        input->supplier = entry.target;
        input->source_ordinal = i;
        TRY(origin(r, entry.target, &input->origin));
        TRY(decode_value(b, r, index, value, trailing));
        if (b->report.outcome != LITRYN_COMMAND_BOUND)
        {
            return LITRYN_OK;
        }
    }
    if (ordered != b->signature->ordered)
    {
        return refuse(b, LITRYN_COMMAND_INPUT_COUNT, r->invocation);
    }
    for (size_t i = 0; i < b->signature->count; ++i)
    {
        litryn_command_input *input = &b->inputs[i].input;
        if (input->presence == LITRYN_COMMAND_ABSENT)
        {
            b->report.field = i;
            return refuse(b, LITRYN_COMMAND_MISSING_INPUT, r->invocation);
        }
        if (input->presence == LITRYN_COMMAND_SUPPLIED &&
            litryn_command_type_bytes(input->value.type))
        {
            input->value.as.string.data =
                (const unsigned char *)b->bytes.data + b->inputs[i].offset;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_command_bind(litryn_allocator allocator, const litryn_command_bind_request *r,
                                  litryn_command_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL || r->source == NULL ||
        r->authored == NULL || r->signature == NULL || !limits_valid(r->limits) ||
        !litryn_name_valid(r->name.data, r->name.length, true))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->revision != litryn_source_revision(r->source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (r->source_length != litryn_source_length(r->source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_command_report report = {.outcome = LITRYN_COMMAND_BOUND,
                                    .field = SIZE_MAX,
                                    .subject = r->invocation,
                                    .work = {.flow = {.max_visits = r->limits.visits,
                                                      .max_bytes = r->limits.bytes,
                                                      .max_records = r->limits.fields,
                                                      .max_logical = r->limits.bytes,
                                                      .max_depth = r->limits.depth}}};
    if (sizeof(litryn_command_binding) > r->limits.storage_bytes)
    {
        report.outcome = LITRYN_COMMAND_LIMIT;
        *out = report;
        return LITRYN_OK;
    }
    litryn_command_binding *b = NULL;
    litryn_result status =
        litryn_allocate(allocator, sizeof(*b), _Alignof(max_align_t), (void **)&b);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *b = (litryn_command_binding){.allocator = allocator,
                                  .limits = r->limits,
                                  .report = report,
                                  .live = sizeof(*b),
                                  .association = {.source_id = r->source_id,
                                                  .revision = r->revision,
                                                  .identity = r->identity,
                                                  .version = r->version,
                                                  .source_length = r->source_length,
                                                  .invocation = r->invocation}};
    b->report.work.allocations = 1;
    b->report.work.peak_bytes = sizeof(*b);
    status = bind(b, r);
    report = b->report;
    if (b->storage_limit || status == LITRYN_ERROR_LIMIT)
    {
        report.outcome = LITRYN_COMMAND_LIMIT;
        status = LITRYN_OK;
    }
    if (status != LITRYN_OK || report.outcome != LITRYN_COMMAND_BOUND)
    {
        litryn_command_binding_destroy(b);
    }
    else
    {
        report.result = b;
    }
    if (status == LITRYN_OK)
    {
        *out = report;
    }
    return status;
}

void litryn_command_binding_destroy(litryn_command_binding *b)
{
    if (b == NULL)
    {
        return;
    }
    litryn_command_signature_destroy(b->signature);
    litryn_vector_destroy(&b->bytes);
    binding_release(b, b->inputs, b->input_bytes, _Alignof(max_align_t));
    litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(max_align_t));
}

size_t litryn_command_binding_count(const litryn_command_binding *b)
{
    return b == NULL ? 0 : b->signature->count;
}

litryn_result litryn_command_binding_input(const litryn_command_binding *b, size_t i,
                                           litryn_command_field *field, litryn_command_input *input)
{
    if (b == NULL || field == NULL || input == NULL || i >= b->signature->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *field = b->signature->fields[i].field;
    *input = b->inputs[i].input;
    return LITRYN_OK;
}

litryn_result litryn_command_binding_association(const litryn_command_binding *b,
                                                 litryn_command_association *out)
{
    if (b == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = b->association;
    return LITRYN_OK;
}

litryn_result litryn_command_content_input(litryn_content_builder *builder,
                                           const litryn_command_binding *binding, size_t field,
                                           const litryn_source *source,
                                           const litryn_authored_result *authored,
                                           litryn_content_outcome *outcome,
                                           litryn_content_handle *out)
{
    litryn_command_association association;
    litryn_command_field schema;
    litryn_command_input input;
    litryn_result status = litryn_command_binding_association(binding, &association);
    if (status == LITRYN_OK)
    {
        status = litryn_command_binding_input(binding, field, &schema, &input);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (schema.type != LITRYN_COMMAND_CONTENT || input.presence != LITRYN_COMMAND_SUPPLIED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_binding body = {source, authored, input.value.as.content};
    return litryn_content_input(builder, &body, association.invocation, outcome, out);
}
