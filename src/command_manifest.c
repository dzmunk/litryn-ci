#include "command_manifest.h"
#include "authored_value.h"
#include "color_value.h"
#include "command_names.h"
#include "presentation_value.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

typedef struct text_span
{
    size_t offset, length;
} text_span;

typedef struct stored_entry
{
    litryn_command_manifest_entry view;
    text_span id;
} stored_entry;

struct litryn_command_manifest
{
    litryn_allocator allocator;
    litryn_vector entries; /* stored_entry */
    litryn_vector text;    /* Owned attribute bytes; views point here once complete. */
};

typedef struct reader
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    litryn_command_manifest_limits limits;
    litryn_command_manifest_report report;
    litryn_command_manifest *manifest;
    /* Declaration-local staging. `text` never moves after reservation; `lists` holds list
     * defaults' encodings, in field order, placed once the fields are read. */
    litryn_vector fields, choices, text, lists;
} reader;

static litryn_result refuse(reader *r, litryn_command_manifest_outcome outcome,
                            litryn_authored_handle subject, const char *message)
{
    r->report.outcome = outcome;
    r->report.subject = subject;
    r->report.message = message;
    return LITRYN_OK;
}

#define REFUSED(r) ((r)->report.outcome != LITRYN_COMMAND_MANIFEST_VALID)

static litryn_result node_at(reader *r, litryn_authored_handle h, litryn_authored_node_info *out)
{
    TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_result_node(r->authored, h, out);
}

static litryn_result whole_origin(const litryn_authored_result *authored, litryn_authored_handle h,
                                  litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, h, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool bytes_is(litryn_command_bytes b, const char *text)
{
    return b.length == strlen(text) && (b.length == 0 || memcmp(b.data, text, b.length) == 0);
}

/* Copies an unqualified name; a qualified or absent name yields empty bytes. */
static litryn_result read_name(reader *r, litryn_authored_handle h, litryn_command_bytes *out)
{
    *out = (litryn_command_bytes){0};
    TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_VISITS, 1));
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(r->authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(r->authored, name, &count));
    if (count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_name_segment(r->authored, name, 0, &o));
    if (o.length > r->text.capacity - r->text.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_BYTES, o.length));
    unsigned char *at = (unsigned char *)r->text.data + r->text.length;
    TRY(litryn_authored_result_copy_origin(r->authored, &o, r->id, r->source, at));
    r->text.length += o.length;
    *out = (litryn_command_bytes){.data = at, .length = o.length};
    return LITRYN_OK;
}

static litryn_result read_symbol(reader *r, litryn_authored_handle h, litryn_command_bytes *out,
                                 const char *message)
{
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL || n.flags != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    TRY(read_name(r, h, out));
    return out->length == 0 ? refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message) : LITRYN_OK;
}

/* Decoded Strings are never longer than their source spelling, so reservation of the
 * declaration's extent keeps every staged pointer valid. */
static litryn_result read_string(reader *r, litryn_authored_handle h, litryn_command_bytes *out,
                                 const char *message)
{
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || n.flags != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    const void *before = r->text.data;
    const size_t start = r->text.length;
    size_t read = 0;
    bool valid = false;
    TRY(litryn_authored_decode_string(r->source, r->id, r->authored, h, &r->report.work, &r->text,
                                      &read, &valid));
    if (r->text.data != before)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!valid)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    *out = (litryn_command_bytes){.data = (const unsigned char *)r->text.data + start,
                                  .length = r->text.length - start};
    return LITRYN_OK;
}

static litryn_result read_boolean(reader *r, litryn_authored_handle h, bool *out,
                                  const char *message)
{
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || n.flags != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    litryn_u32 scalar;
    TRY(litryn_authored_result_scalar(r->authored, h, &scalar));
    *out = scalar != 0;
    return LITRYN_OK;
}

/* One `name: value` under an invocation or record. */
static litryn_result binding_at(reader *r, litryn_authored_handle owner, size_t index,
                                litryn_authored_entry_kind role, litryn_authored_handle *binding,
                                litryn_command_bytes *name, litryn_authored_handle *value)
{
    litryn_authored_entry e;
    TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_entry(r->authored, owner, index, &e));
    *binding = e.target;
    litryn_authored_node_info n;
    TRY(node_at(r, e.target, &n));
    if (e.kind != role || n.kind != LITRYN_AUTHORED_BINDING || n.flags != 0 || n.issue_count != 0 ||
        n.entry_count != 1 || n.child_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, e.target,
                      role == LITRYN_AUTHORED_ENTRY_ARGUMENT
                          ? "After its name, \\command takes named options, as in "
                            "\\command(note, inputs: (gap: 6pt)){ ... }"
                          : "A schema record holds name: value fields");
    }
    TRY(read_name(r, e.target, name));
    litryn_authored_entry child;
    TRY(litryn_authored_result_entry(r->authored, e.target, 0, &child));
    if (child.kind != LITRYN_AUTHORED_ENTRY_VALUE || name->length == 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, e.target,
                      "A schema field needs an unqualified name and a value");
    }
    *value = child.target;
    return LITRYN_OK;
}

static litryn_result record_at(reader *r, litryn_authored_handle h, litryn_authored_node_info *n,
                               const char *message)
{
    TRY(node_at(r, h, n));
    if (n->kind != LITRYN_AUTHORED_RECORD || n->flags != 0 || n->issue_count != 0 ||
        n->child_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    return LITRYN_OK;
}

/* An input's value decides it: a type name means required, `\choice([a, b])` is one of those
 * names with the first the default, and any other value is the default, giving the type. */
typedef struct type_name
{
    const char *name;
    litryn_command_type type;
    bool integer;
} type_name;

/* The closed set of LANGUAGE_12 §12 "Inputs". */
static const type_name type_names[] = {
    {"length", LITRYN_COMMAND_LENGTH, false},     {"percentage", LITRYN_COMMAND_RATIO, false},
    {"angle", LITRYN_COMMAND_ANGLE, false},       {"number", LITRYN_COMMAND_SCALAR, false},
    {"integer", LITRYN_COMMAND_SCALAR, true},     {"string", LITRYN_COMMAND_STRING, false},
    {"boolean", LITRYN_COMMAND_BOOLEAN, false},   {"symbol", LITRYN_COMMAND_SYMBOL, false},
    {"color", LITRYN_COMMAND_COLOR, false},       {"paint", LITRYN_COMMAND_PAINT, false},
    {"geometry", LITRYN_COMMAND_GEOMETRY, false}, {"content", LITRYN_COMMAND_CONTENT, false},
    {"list", LITRYN_COMMAND_LIST, false},
};

static const char input_message[] =
    "An input is a default value, a type name such as length, or \\choice([a, b])";

/* A Lua body sees each input as a local, hyphens as underscores: that spelling must be free. */
static bool lua_name_reserved(litryn_command_bytes name)
{
    static const char *const reserved[] = {
        "body",  "doc",  "mm",     "pt",  "cm",     "pc",     "em",       "inch", "and",   "break",
        "do",    "else", "elseif", "end", "false",  "for",    "function", "goto", "if",    "in",
        "local", "nil",  "not",    "or",  "repeat", "return", "then",     "true", "until", "while"};
    char mapped[16];
    if (name.length >= sizeof(mapped))
    {
        return false;
    }
    for (size_t i = 0; i < name.length; ++i)
    {
        mapped[i] = name.data[i] == '-' ? '_' : (char)name.data[i];
    }
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
    {
        if (strlen(reserved[i]) == name.length && memcmp(reserved[i], mapped, name.length) == 0)
        {
            return true;
        }
    }
    return false;
}

static bool same_lua_name(litryn_command_bytes a, litryn_command_bytes b)
{
    if (a.length != b.length)
    {
        return false;
    }
    for (size_t i = 0; i < a.length; ++i)
    {
        const unsigned char x = a.data[i] == '-' ? '_' : a.data[i];
        const unsigned char y = b.data[i] == '-' ? '_' : b.data[i];
        if (x != y)
        {
            return false;
        }
    }
    return true;
}

static litryn_result read_choice(reader *r, litryn_authored_handle h, litryn_command_field *f)
{
    static const char message[] = "\\choice takes one list of names, as in \\choice([left, right])";
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    litryn_authored_entry e;
    litryn_authored_node_info argument;
    if (n.entry_count != 1 || n.flags != 0 || n.issue_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    TRY(litryn_authored_result_entry(r->authored, h, 0, &e));
    TRY(node_at(r, e.target, &argument));
    if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
        argument.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT || argument.entry_count != 1)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    TRY(litryn_authored_result_entry(r->authored, e.target, 0, &e));
    litryn_authored_node_info list;
    TRY(node_at(r, e.target, &list));
    if (list.kind != LITRYN_AUTHORED_SEQUENCE || list.flags != 0 || list.issue_count != 0 ||
        list.child_count != 0 || list.entry_count == 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    if (list.entry_count > LITRYN_COMMAND_MAX_CHOICES)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_SCHEMA, h, "\\choice admits at most 64 names");
    }
    const litryn_authored_handle values = e.target;
    for (size_t i = 0; i < list.entry_count; ++i)
    {
        TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(r->authored, values, i, &e));
        litryn_command_bytes choice;
        TRY(read_symbol(r, e.target, &choice, message));
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
        TRY(litryn_vector_append(&r->choices, &choice, 1));
        if (i == 0)
        {
            f->default_value.as.string = choice;
        }
    }
    f->type = LITRYN_COMMAND_SYMBOL;
    f->choice_count = list.entry_count;
    f->has_default = true;
    f->default_value.type = LITRYN_COMMAND_SYMBOL;
    return LITRYN_OK;
}

/* A list default, `dash: [3pt, 2pt]`: numbers, quantities, strings, booleans and names, written
 * out (LANGUAGE_12 §12: a default is literal data). */
static litryn_result read_list_default(reader *r, litryn_authored_handle h, litryn_command_field *f)
{
    static const char message[] =
        "A list default holds numbers, lengths, percentages, angles, strings, names and booleans";
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    if (n.flags != 0 || n.issue_count != 0 || n.child_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    if (n.entry_count > LITRYN_COMMAND_MAX_LIST_ITEMS)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, h, "A list default has at most 256 items");
    }
    const size_t start = r->lists.length;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_flow_charge(&r->report.work, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_entry(r->authored, h, i, &e));
        litryn_authored_node_info item;
        TRY(node_at(r, e.target, &item));
        litryn_command_value v = {.type = LITRYN_COMMAND_SYMBOL};
        if (item.flags != 0 || item.issue_count != 0)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, e.target, message);
        }
        if (item.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(read_symbol(r, e.target, &v.as.string, message));
        }
        else if (item.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            v.type = LITRYN_COMMAND_STRING;
            TRY(read_string(r, e.target, &v.as.string, message));
        }
        else if (item.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
        {
            v.type = LITRYN_COMMAND_BOOLEAN;
            TRY(read_boolean(r, e.target, &v.as.boolean, message));
        }
        else if (item.kind == LITRYN_AUTHORED_NUMBER_LITERAL ||
                 item.kind == LITRYN_AUTHORED_UNARY || item.kind == LITRYN_AUTHORED_BINARY)
        {
            litryn_quantity_evaluation q;
            TRY(litryn_quantity_evaluate(r->allocator, r->source, r->id, r->authored, e.target,
                                         &r->report.work, &q));
            r->report.quantity_outcome = q.outcome;
            if (q.outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, e.target, message);
            }
            v.type = (litryn_command_type)(LITRYN_COMMAND_SCALAR + (int)q.value.kind);
            v.as.quantity = q.value;
        }
        else
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, e.target, message);
        }
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
        TRY(litryn_command_list_append(&r->lists, &v));
    }
    f->type = LITRYN_COMMAND_LIST;
    f->has_default = true;
    f->default_value = (litryn_command_value){.type = LITRYN_COMMAND_LIST,
                                              .as.string = {.length = r->lists.length - start}};
    return LITRYN_OK;
}

static litryn_result read_input(reader *r, litryn_command_bytes name,
                                litryn_authored_handle binding, litryn_authored_handle value)
{
    if (lua_name_reserved(name))
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_NAME, binding,
                      "This input name is reserved in Lua (a keyword, body, doc or a unit)");
    }
    const litryn_command_field *fields = r->fields.data;
    for (size_t i = 0; i < r->fields.length; ++i)
    {
        if (same_lua_name(fields[i].name, name))
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_DUPLICATE, binding, "An input is named twice");
        }
    }
    litryn_command_field f = {.name = name};
    litryn_authored_node_info n;
    TRY(node_at(r, value, &n));
    if (n.flags != 0 || n.issue_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value, input_message);
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        litryn_command_bytes spelled;
        TRY(read_symbol(r, value, &spelled, input_message));
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
        const type_name *type = NULL;
        for (size_t i = 0; i < sizeof(type_names) / sizeof(type_names[0]); ++i)
        {
            if (bytes_is(spelled, type_names[i].name))
            {
                type = &type_names[i];
            }
        }
        if (type != NULL)
        {
            f.type = type->type;
            f.integer = type->integer;
        }
        else
        {
            f.type = LITRYN_COMMAND_SYMBOL;
            f.has_default = true;
            f.default_value =
                (litryn_command_value){.type = LITRYN_COMMAND_SYMBOL, .as.string = spelled};
        }
    }
    else if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        f.type = LITRYN_COMMAND_STRING;
        f.has_default = true;
        f.default_value.type = f.type;
        TRY(read_string(r, value, &f.default_value.as.string, input_message));
    }
    else if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        f.type = LITRYN_COMMAND_BOOLEAN;
        f.has_default = true;
        f.default_value.type = f.type;
        TRY(read_boolean(r, value, &f.default_value.as.boolean, input_message));
    }
    else if (n.kind == LITRYN_AUTHORED_NUMBER_LITERAL || n.kind == LITRYN_AUTHORED_UNARY ||
             n.kind == LITRYN_AUTHORED_BINARY)
    {
        litryn_quantity_evaluation q;
        TRY(litryn_quantity_evaluate(r->allocator, r->source, r->id, r->authored, value,
                                     &r->report.work, &q));
        r->report.quantity_outcome = q.outcome;
        if (q.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value,
                          "A default is a number, a length or a percentage");
        }
        f.type = (litryn_command_type)(LITRYN_COMMAND_SCALAR + (int)q.value.kind);
        f.has_default = true;
        f.default_value = (litryn_command_value){.type = f.type, .as.quantity = q.value};
    }
    else if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_command_bytes called;
        TRY(read_name(r, value, &called));
        if (!bytes_is(called, "choice"))
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value, input_message);
        }
        TRY(read_choice(r, value, &f));
    }
    else if (n.kind == LITRYN_AUTHORED_SEQUENCE)
    {
        TRY(read_list_default(r, value, &f));
    }
    else if (n.kind == LITRYN_AUTHORED_RECORD)
    {
        /* A colour default is written out: a name means nothing before the document. */
        litryn_color_evaluation colour;
        TRY(litryn_color_evaluate(r->allocator, r->source, r->id, r->authored, value, NULL, NULL,
                                  &r->report.work, &colour));
        if (colour.outcome != LITRYN_COLOR_EVALUATED || !colour.literal)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value,
                          "A colour default is an RGB record, as in (r: 30, g: 60, b: 90)");
        }
        f.type = LITRYN_COMMAND_COLOR;
        f.has_default = true;
        f.default_value = (litryn_command_value){.type = f.type, .rgb = colour.rgb & 0xffffffu};
    }
    else
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value, input_message);
    }
    return REFUSED(r) ? LITRYN_OK : litryn_vector_append(&r->fields, &f, 1);
}

static litryn_result store_text(reader *r, litryn_command_bytes bytes, text_span *out)
{
    *out = (text_span){.offset = r->manifest->text.length, .length = bytes.length};
    return bytes.length == 0 ? LITRYN_OK
                             : litryn_vector_append(&r->manifest->text, bytes.data, bytes.length);
}

/* The name is the subject, written first: `\command(note, ...)`. */
static litryn_result read_subject_name(reader *r, litryn_authored_handle h,
                                       litryn_authored_node_info n, litryn_command_bytes *out)
{
    static const char message[] = "\\command needs its name first, as in \\command(note, ...)";
    if (n.entry_count == 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h, message);
    }
    litryn_authored_entry e;
    litryn_authored_node_info argument;
    TRY(litryn_authored_result_entry(r->authored, h, 0, &e));
    TRY(node_at(r, e.target, &argument));
    if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
        argument.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT || argument.entry_count != 1)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h, message);
    }
    TRY(litryn_authored_result_entry(r->authored, e.target, 0, &e));
    return read_symbol(r, e.target, out, message);
}

static litryn_result read_keyword(reader *r, litryn_authored_handle value, const char *const *names,
                                  size_t count, const char *message, size_t *out)
{
    litryn_command_bytes spelled;
    TRY(read_symbol(r, value, &spelled, message));
    for (size_t i = 0; !REFUSED(r) && i < count; ++i)
    {
        if (bytes_is(spelled, names[i]))
        {
            *out = i;
            return LITRYN_OK;
        }
    }
    return REFUSED(r) ? LITRYN_OK : refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value, message);
}

/* A value function is exact arithmetic of its inputs: numbers, operators and input names. */
static litryn_result check_value(reader *r, litryn_authored_handle h, size_t depth)
{
    static const char message[] =
        "value: is arithmetic of the command's inputs, as in value: n * 4.5mm";
    litryn_authored_node_info n;
    TRY(node_at(r, h, &n));
    if (depth > r->limits.schema.depth)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, h, "The value expression is too deep");
    }
    if (n.flags != 0 || n.issue_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    if (n.kind == LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        litryn_command_bytes name;
        TRY(read_symbol(r, h, &name, message));
        const litryn_command_field *fields = r->fields.data;
        for (size_t i = 0; !REFUSED(r) && i < r->fields.length; ++i)
        {
            if (fields[i].name.length == name.length &&
                memcmp(fields[i].name.data, name.data, name.length) == 0)
            {
                return LITRYN_OK;
            }
        }
        return REFUSED(r) ? LITRYN_OK
                          : refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h,
                                   "value: names only the command's inputs");
    }
    if (n.kind != LITRYN_AUTHORED_BINARY && n.kind != LITRYN_AUTHORED_UNARY)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, h, message);
    }
    for (size_t i = 0; i < n.entry_count && !REFUSED(r); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(r->authored, h, i, &e));
        TRY(check_value(r, e.target, depth + 1));
    }
    return LITRYN_OK;
}

static litryn_result read_declaration(reader *r, litryn_authored_handle h,
                                      litryn_authored_node_info n, litryn_authored_origin whole)
{
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(r->authored, h, &construct));
    if (!litryn_command_outer_valid(n, construct.complete) || !construct.has_name ||
        n.child_count != 0)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h,
                      "\\command needs a complete option list and Lua body");
    }
    if (r->manifest->entries.length == r->limits.commands)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, h, "Too many command declarations");
    }
    if (whole.length > r->limits.schema.bytes)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, h, "The declaration exceeds schema bytes");
    }
    /* The schema limits bound each declaration's reading, not the document's: a document holds
     * any number of declarations (ROADMAP D11). */
    r->report.work.visits = r->report.work.bytes = r->report.work.records = 0;
    r->report.work.logical = 0;
    /* Names read below go through a fixed reservation; see read_string. */
    litryn_vector_clear(&r->text);
    litryn_vector_clear(&r->fields);
    litryn_vector_clear(&r->choices);
    litryn_vector_clear(&r->lists);
    TRY(litryn_vector_reserve(&r->text, whole.length + 1));
    stored_entry stored = {.view = {.whole = whole}};
    litryn_command_bytes id = {0};
    TRY(read_subject_name(r, h, n, &id));
    if (REFUSED(r))
    {
        return LITRYN_OK;
    }
    if (!litryn_name_valid(id.data, id.length, true))
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_NAME, h, "The name is not a valid command name");
    }
    /* Built-in names, \\choice of inputs, and names set aside for planned commands. */
    static const char *const planned[] = {"choice", "index", "cite", "bibliography", "glossary"};
    bool reserved = litryn_command_reserved(id.data, id.length);
    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        reserved |= bytes_is(id, planned[i]);
    }
    if (reserved)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_NAME, h,
                      "The name is a built-in command or reserved for one");
    }
    if (litryn_command_manifest_find(r->manifest, id) != SIZE_MAX)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_DUPLICATE, h,
                      "This command is already declared; declare each name once");
    }
    litryn_authored_handle inputs = litryn_authored_handle_null();
    litryn_authored_handle subject = litryn_authored_handle_null();
    litryn_authored_handle takes = litryn_authored_handle_null();
    litryn_authored_handle returns = litryn_authored_handle_null();
    litryn_authored_handle function = litryn_authored_handle_null();
    for (size_t i = 1; i < n.entry_count; ++i)
    {
        litryn_authored_handle binding;
        litryn_authored_handle value;
        litryn_command_bytes key;
        TRY(binding_at(r, h, i, LITRYN_AUTHORED_ENTRY_ARGUMENT, &binding, &key, &value));
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
        litryn_authored_handle *slot = bytes_is(key, "inputs")    ? &inputs
                                       : bytes_is(key, "subject") ? &subject
                                       : bytes_is(key, "takes")   ? &takes
                                       : bytes_is(key, "returns") ? &returns
                                       : bytes_is(key, "value")   ? &function
                                                                  : NULL;
        if (slot == NULL)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_UNKNOWN_FIELD, binding,
                          "\\command accepts inputs, subject, takes, returns and value");
        }
        if (litryn_authored_handle_is_valid(*slot))
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, binding,
                          "A \\command option may appear only once");
        }
        *slot = value;
    }
    if (litryn_authored_handle_is_valid(inputs))
    {
        litryn_authored_node_info record;
        TRY(record_at(r, inputs, &record, "inputs is a record such as (depth: length, gap: 6pt)"));
        for (size_t i = 0; i < record.entry_count && !REFUSED(r); ++i)
        {
            litryn_authored_handle binding;
            litryn_authored_handle value;
            litryn_command_bytes name;
            TRY(binding_at(r, inputs, i, LITRYN_AUTHORED_ENTRY_FIELD, &binding, &name, &value));
            if (!REFUSED(r))
            {
                TRY(read_input(r, name, binding, value));
            }
        }
    }
    /* Each input is a Lua local, and a Lua function holds at most 200; the rest stay the
     * body's. */
    if (!REFUSED(r) && r->fields.length > LITRYN_COMMAND_MANIFEST_MAX_INPUTS)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, inputs, "A command has at most 128 inputs");
    }
    if (!REFUSED(r) && litryn_authored_handle_is_valid(subject))
    {
        litryn_command_bytes named;
        TRY(read_symbol(r, subject, &named, "subject names one of the inputs"));
        litryn_command_field *fields = r->fields.data;
        size_t at = SIZE_MAX;
        for (size_t i = 0; !REFUSED(r) && i < r->fields.length; ++i)
        {
            at = fields[i].name.length == named.length &&
                         memcmp(fields[i].name.data, named.data, named.length) == 0
                     ? i
                     : at;
        }
        if (!REFUSED(r) && at == SIZE_MAX)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_SCHEMA, subject,
                          "subject names one of the inputs");
        }
        if (!REFUSED(r))
        {
            fields[at].subject = true;
        }
    }
    size_t taken = LITRYN_COMMAND_TAKES_NONE;
    size_t returned = LITRYN_COMMAND_RETURNS_INLINE;
    if (!REFUSED(r) && litryn_authored_handle_is_valid(takes))
    {
        static const char *const names[] = {"none", "inline", "blocks"};
        TRY(read_keyword(r, takes, names, 3, "takes is inline, blocks or none", &taken));
    }
    litryn_command_type result = LITRYN_COMMAND_CONTENT;
    bool result_integer = false;
    if (!REFUSED(r) && litryn_authored_handle_is_valid(returns))
    {
        /* inline, blocks, visual, or a value's type name; `content` is what inline returns. */
        static const char message[] =
            "returns is inline, blocks, visual or a value type such as length or color";
        litryn_command_bytes spelled;
        TRY(read_symbol(r, returns, &spelled, message));
        static const char *const names[] = {"inline", "blocks", "visual"};
        returned = SIZE_MAX;
        for (size_t i = 0; !REFUSED(r) && i < 3; ++i)
        {
            returned = bytes_is(spelled, names[i]) ? i : returned;
        }
        for (size_t i = 0;
             !REFUSED(r) && returned == SIZE_MAX && i < sizeof(type_names) / sizeof(type_names[0]);
             ++i)
        {
            if (bytes_is(spelled, type_names[i].name) &&
                type_names[i].type != LITRYN_COMMAND_CONTENT)
            {
                returned = LITRYN_COMMAND_RETURNS_VALUE;
                result = type_names[i].type;
                result_integer = type_names[i].integer;
            }
        }
        if (!REFUSED(r) && returned == SIZE_MAX)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, returns, message);
        }
    }
    if (REFUSED(r))
    {
        return LITRYN_OK;
    }
    if (taken != LITRYN_COMMAND_TAKES_NONE)
    {
        static const unsigned char body[] = "body";
        const litryn_command_field f = {
            .name = {.data = body, .length = 4}, .type = LITRYN_COMMAND_CONTENT, .ordered = true};
        TRY(litryn_vector_append(&r->fields, &f, 1));
    }
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(r->authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_PAYLOAD)
        {
            stored.view.body = o;
            stored.view.has_body = true;
        }
    }
    stored.view.value = function;
    if (litryn_authored_handle_is_valid(function))
    {
        if (stored.view.has_body)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h,
                          "A \\command has a value: or a Lua body in braces, not both");
        }
        if (litryn_authored_handle_is_valid(takes) || litryn_authored_handle_is_valid(returns))
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h,
                          "A value: command takes no body and returns its value");
        }
        const litryn_command_field *fields = r->fields.data;
        for (size_t i = 0; i < r->fields.length; ++i)
        {
            if (fields[i].type != LITRYN_COMMAND_SCALAR &&
                fields[i].type != LITRYN_COMMAND_LENGTH && fields[i].type != LITRYN_COMMAND_RATIO)
            {
                return refuse(r, LITRYN_COMMAND_MANIFEST_SCHEMA, h,
                              "A value: command's inputs are numbers, integers, lengths or "
                              "percentages");
            }
        }
        TRY(check_value(r, function, 0));
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
    }
    else if (!stored.view.has_body)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_STRUCTURE, h,
                      "\\command needs its Lua in braces, as in \\command(note){ return body }, "
                      "or a value:");
    }
    stored.view.takes = (litryn_command_takes)taken;
    stored.view.returns = (litryn_command_returns)returned;
    stored.view.result = result;
    stored.view.result_integer = result_integer;
    /* Choices were appended in field order; their storage has stopped moving. */
    litryn_command_field *fields = r->fields.data;
    const litryn_command_bytes *choices = r->choices.data;
    size_t choice = 0, listed = 0;
    for (size_t i = 0; i < r->fields.length; ++i)
    {
        if (fields[i].choice_count != 0)
        {
            fields[i].choices = choices + choice;
            choice += fields[i].choice_count;
        }
        /* List defaults likewise: their encodings were appended in field order. */
        if (fields[i].has_default && fields[i].type == LITRYN_COMMAND_LIST)
        {
            fields[i].default_value.as.string.data = (const unsigned char *)r->lists.data + listed;
            listed += fields[i].default_value.as.string.length;
        }
    }
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome = LITRYN_COMMAND_BOUND;
    TRY(litryn_command_signature_create(r->allocator, fields, r->fields.length, r->limits.schema,
                                        &outcome, &signature));
    if (outcome != LITRYN_COMMAND_BOUND)
    {
        r->report.schema_outcome = outcome;
        return refuse(r,
                      outcome == LITRYN_COMMAND_LIMIT ? LITRYN_COMMAND_MANIFEST_LIMIT
                                                      : LITRYN_COMMAND_MANIFEST_SCHEMA,
                      h,
                      outcome == LITRYN_COMMAND_LIMIT
                          ? "The signature exceeds its limits"
                          : "The signature is inconsistent: check duplicate input names and "
                            "repeated choices");
    }
    stored.view.signature = signature;
    litryn_result s = store_text(r, id, &stored.id);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_append(&r->manifest->entries, &stored, 1);
    }
    if (s != LITRYN_OK)
    {
        litryn_command_signature_destroy(signature);
    }
    return s;
}

static litryn_command_bytes view_text(const litryn_command_manifest *m, text_span span)
{
    return span.length == 0
               ? (litryn_command_bytes){0}
               : (litryn_command_bytes){.data = (const unsigned char *)m->text.data + span.offset,
                                        .length = span.length};
}

/* Views become stable only now; names are compared through them. */
static void publish_views(litryn_command_manifest *m)
{
    stored_entry *entries = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        entries[i].view.id = view_text(m, entries[i].id);
    }
}

bool litryn_command_manifest_limits_valid(litryn_command_manifest_limits l)
{
    return l.commands && l.schema.fields && l.schema.bytes && l.schema.visits && l.schema.depth &&
           l.schema.storage_bytes;
}

litryn_result litryn_command_manifest_is_declaration(const litryn_source *source,
                                                     litryn_source_id id,
                                                     const litryn_authored_result *authored,
                                                     litryn_authored_handle node, bool *out)
{
    if (source == NULL || authored == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, node, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, node, &construct));
    if (!construct.has_name)
    {
        return LITRYN_OK;
    }
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &count));
    if (count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_name_segment(authored, name, 0, &o));
    char spelled[sizeof(LITRYN_COMMAND_MANIFEST_DECLARATION)];
    if (o.length != sizeof(spelled) - 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(authored, &o, id, source, spelled));
    *out = memcmp(spelled, LITRYN_COMMAND_MANIFEST_DECLARATION, o.length) == 0;
    return LITRYN_OK;
}

static litryn_result collect(reader *r)
{
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(r->authored, &root));
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->authored, root, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        /* Root breadth is not schema work; only real declarations charge the allowance. */
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(r->authored, root, i, &child));
        bool declaration = false;
        TRY(litryn_command_manifest_is_declaration(r->source, r->id, r->authored, child,
                                                   &declaration));
        if (!declaration)
        {
            continue;
        }
        litryn_authored_node_info n;
        litryn_authored_origin whole;
        TRY(node_at(r, child, &n));
        TRY(whole_origin(r->authored, child, &whole));
        r->report.origin = whole;
        TRY(read_declaration(r, child, n, whole));
        if (REFUSED(r))
        {
            return LITRYN_OK;
        }
    }
    publish_views(r->manifest);
    return LITRYN_OK;
}

void litryn_command_manifest_destroy(litryn_command_manifest *m)
{
    if (m == NULL)
    {
        return;
    }
    const stored_entry *entries = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        litryn_command_signature_destroy((litryn_command_signature *)entries[i].view.signature);
    }
    litryn_vector_destroy(&m->entries);
    litryn_vector_destroy(&m->text);
    litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_command_manifest));
}

litryn_result litryn_command_manifest_collect(litryn_allocator allocator,
                                              const litryn_source *source, litryn_source_id id,
                                              const litryn_authored_result *authored,
                                              litryn_command_manifest_limits limits,
                                              litryn_command_manifest_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || source == NULL || authored == NULL ||
        out == NULL || !litryn_command_manifest_limits_valid(limits))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    reader r = {.allocator = allocator,
                .source = source,
                .id = id,
                .authored = authored,
                .limits = limits,
                .report = {.outcome = LITRYN_COMMAND_MANIFEST_VALID,
                           .subject = litryn_authored_handle_null(),
                           .schema_outcome = LITRYN_COMMAND_BOUND,
                           .quantity_outcome = LITRYN_QUANTITY_EVALUATED,
                           .work = {.max_visits = limits.schema.visits,
                                    .max_bytes = limits.schema.bytes,
                                    .max_records = limits.schema.fields,
                                    .max_logical = limits.schema.bytes,
                                    .max_depth = limits.schema.depth}}};
    litryn_result s = litryn_allocate(allocator, sizeof(*r.manifest),
                                      _Alignof(litryn_command_manifest), (void **)&r.manifest);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *r.manifest = (litryn_command_manifest){.allocator = allocator};
    s = litryn_vector_init(&r.manifest->entries, allocator, sizeof(stored_entry),
                           _Alignof(stored_entry));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r.manifest->text, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r.fields, allocator, sizeof(litryn_command_field),
                               _Alignof(litryn_command_field));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r.choices, allocator, sizeof(litryn_command_bytes),
                               _Alignof(litryn_command_bytes));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r.text, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r.lists, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = collect(&r);
    }
    litryn_vector_destroy(&r.fields);
    litryn_vector_destroy(&r.choices);
    litryn_vector_destroy(&r.text);
    litryn_vector_destroy(&r.lists);
    if (s == LITRYN_ERROR_LIMIT && r.report.work.exceeded != LITRYN_FLOW_LIMIT_NONE)
    {
        s = refuse(&r, LITRYN_COMMAND_MANIFEST_LIMIT, r.report.subject,
                   "The declarations exceed the schema limits");
    }
    if (s != LITRYN_OK || REFUSED(&r))
    {
        litryn_command_manifest_destroy(r.manifest);
        r.manifest = NULL;
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    r.report.result = r.manifest;
    *out = r.report;
    return LITRYN_OK;
}

size_t litryn_command_manifest_count(const litryn_command_manifest *m)
{
    return m == NULL ? 0 : m->entries.length;
}

bool litryn_command_manifest_has_lua(const litryn_command_manifest *m)
{
    const stored_entry *entries = m == NULL ? NULL : m->entries.data;
    for (size_t i = 0; m != NULL && i < m->entries.length; ++i)
    {
        if (entries[i].view.has_body)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_command_manifest_entry_at(const litryn_command_manifest *m, size_t index,
                                               litryn_command_manifest_entry *out)
{
    if (m == NULL || out == NULL || index >= m->entries.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const stored_entry *)m->entries.data)[index].view;
    return LITRYN_OK;
}

/* While collecting, entries are compared by offset because their views are not yet
 * stable; both forms read the same owned text. */
size_t litryn_command_manifest_find(const litryn_command_manifest *m, litryn_command_bytes id)
{
    if (m == NULL)
    {
        return SIZE_MAX;
    }
    const stored_entry *entries = m->entries.data;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        const litryn_command_bytes name = view_text(m, entries[i].id);
        if (name.length == id.length && memcmp(name.data, id.data, id.length) == 0)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

typedef struct json_writer
{
    litryn_vector *out;
    size_t capacity, start;
    litryn_result status;
} json_writer;

static void json_raw(json_writer *w, const void *bytes, size_t length)
{
    if (w->status != LITRYN_OK || length == 0)
    {
        return;
    }
    if (length > w->capacity - (w->out->length - w->start))
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    w->status = litryn_vector_append(w->out, bytes, length);
}

static void json_text(json_writer *w, const char *text)
{
    json_raw(w, text, strlen(text));
}

static void json_string(json_writer *w, litryn_command_bytes bytes)
{
    json_text(w, "\"");
    for (size_t i = 0; i < bytes.length; ++i)
    {
        const unsigned char c = bytes.data[i];
        if (c == '"' || c == '\\')
        {
            const char escaped[2] = {'\\', (char)c};
            json_raw(w, escaped, 2);
        }
        else if (c < 0x20 || c == 0x7f)
        {
            char escaped[8];
            const int n = snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)c);
            json_raw(w, escaped, n > 0 ? (size_t)n : 0);
        }
        else
        {
            json_raw(w, &c, 1);
        }
    }
    json_text(w, "\"");
}

static litryn_command_bytes text_bytes(const char *text)
{
    return (litryn_command_bytes){.data = (const unsigned char *)text, .length = strlen(text)};
}

/* An empty attribute is omitted rather than written as a false fact. */
static void json_attribute(json_writer *w, const char *key, litryn_command_bytes value)
{
    if (value.length != 0)
    {
        json_text(w, ",\"");
        json_text(w, key);
        json_text(w, "\":");
        json_string(w, value);
    }
}

static void json_number(json_writer *w, size_t value)
{
    char text[32];
    const int n = snprintf(text, sizeof(text), "%llu", (unsigned long long)value);
    json_raw(w, text, n > 0 ? (size_t)n : 0);
}

static void json_quantity(json_writer *w, const char *key, litryn_quantity q)
{
    unsigned char text[128];
    const size_t n = litryn_command_quantity_text(q, text, sizeof(text));
    json_attribute(w, key, (litryn_command_bytes){.data = text, .length = n});
}

/* Bytes escaped for inside a JSON string, without its quotes. */
static void json_middle(json_writer *w, litryn_command_bytes bytes)
{
    const size_t mark = w->out->length;
    json_string(w, bytes);
    if (w->status == LITRYN_OK)
    {
        unsigned char *data = w->out->data;
        memmove(data + mark, data + mark + 1, w->out->length - mark - 2);
        w->out->length -= 2;
    }
}

/* A list default as source writes it, `[3pt, "a", left]`, one JSON string. */
static void json_list(json_writer *w, litryn_command_bytes list)
{
    json_text(w, ",\"default\":\"[");
    size_t cursor = 0;
    litryn_command_value item;
    for (bool first = true; litryn_command_list_next(list, &cursor, &item); first = false)
    {
        json_text(w, first ? "" : ", ");
        if (item.type == LITRYN_COMMAND_BOOLEAN)
        {
            json_text(w, item.as.boolean ? "true" : "false");
        }
        else if (item.type == LITRYN_COMMAND_SYMBOL)
        {
            json_middle(w, item.as.string);
        }
        else if (item.type == LITRYN_COMMAND_STRING)
        {
            /* A string as source spells it (LANGUAGE_12 §12), then escaped for JSON. */
            json_text(w, "\\\"");
            for (size_t i = 0; i < item.as.string.length; ++i)
            {
                const unsigned char c = item.as.string.data[i];
                char escaped[16];
                const int n = c == '"' || c == '\\' ? snprintf(escaped, sizeof(escaped), "\\\\%s",
                                                               c == '"' ? "\\\"" : "\\\\")
                              : c < 0x20 || c == 0x7f
                                  ? snprintf(escaped, sizeof(escaped), "\\\\u{%x}", (unsigned)c)
                                  : snprintf(escaped, sizeof(escaped), "%c", (char)c);
                json_raw(w, escaped, n > 0 ? (size_t)n : 0);
            }
            json_text(w, "\\\"");
        }
        else
        {
            unsigned char text[128];
            const size_t n = litryn_command_quantity_text(item.as.quantity, text, sizeof(text));
            json_raw(w, text, n);
        }
    }
    json_text(w, "]\"");
}

static void json_field(json_writer *w, litryn_command_field f)
{
    json_text(w, "{\"name\":");
    json_string(w, f.name);
    json_text(w, ",\"type\":\"");
    json_text(w, f.integer ? "integer" : litryn_command_type_name(f.type));
    json_text(w, "\",\"required\":");
    json_text(w, f.has_default ? "false" : "true");
    if (f.has_default)
    {
        if (f.type == LITRYN_COMMAND_STRING || f.type == LITRYN_COMMAND_SYMBOL)
        {
            json_text(w, ",\"default\":");
            json_string(w, f.default_value.as.string);
        }
        else if (f.type == LITRYN_COMMAND_BOOLEAN)
        {
            json_text(w, f.default_value.as.boolean ? ",\"default\":\"true\""
                                                    : ",\"default\":\"false\"");
        }
        else if (f.type == LITRYN_COMMAND_COLOR)
        {
            char text[48];
            const litryn_u32 rgb = f.default_value.rgb;
            const int n =
                snprintf(text, sizeof(text), "(r: %u, g: %u, b: %u)", (unsigned)(rgb >> 16 & 255u),
                         (unsigned)(rgb >> 8 & 255u), (unsigned)(rgb & 255u));
            json_attribute(w, "default",
                           (litryn_command_bytes){.data = (const unsigned char *)text,
                                                  .length = n > 0 ? (size_t)n : 0});
        }
        else if (f.type == LITRYN_COMMAND_LIST)
        {
            json_list(w, f.default_value.as.string);
        }
        else
        {
            json_quantity(w, "default", f.default_value.as.quantity);
        }
    }
    if (f.choice_count != 0)
    {
        json_text(w, ",\"choices\":[");
        for (size_t i = 0; i < f.choice_count; ++i)
        {
            json_text(w, i == 0 ? "" : ",");
            json_string(w, f.choices[i]);
        }
        json_text(w, "]");
    }
    json_text(w, "}");
}

/* qualifier.name as one JSON string, or the bare name when qualifier is NULL. */
static void json_name(json_writer *w, const char *qualifier, litryn_command_bytes name)
{
    if (!qualifier)
    {
        json_string(w, name);
        return;
    }
    char joined[256];
    const size_t a = strlen(qualifier);
    if (a + 1 + name.length > sizeof(joined))
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    memcpy(joined, qualifier, a);
    joined[a] = '.';
    memcpy(joined + a + 1, name.data, name.length);
    json_string(w, (litryn_command_bytes){.data = (const unsigned char *)joined,
                                          .length = a + 1 + name.length});
}

static void json_entry(json_writer *w, litryn_command_manifest_entry e, const char *qualifier)
{
    static const char *const takes[] = {"none", "inline", "blocks"};
    static const char *const returns[] = {"inline", "blocks", "visual"};
    json_text(w, "{\"name\":");
    json_name(w, qualifier, e.id);
    json_text(w, ",\"takes\":\"");
    json_text(w, takes[e.takes]);
    json_text(w, "\",\"returns\":\"");
    json_text(w, !e.has_body                                 ? "value"
                 : e.returns != LITRYN_COMMAND_RETURNS_VALUE ? returns[e.returns]
                 : e.result_integer                          ? "integer"
                                                             : litryn_command_type_name(e.result));
    json_text(w, "\"");
    const size_t count = litryn_command_signature_count(e.signature);
    litryn_command_field f;
    for (size_t i = 0; i < count; ++i)
    {
        if (litryn_command_signature_field(e.signature, i, &f) != LITRYN_OK)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        if (f.subject)
        {
            json_text(w, ",\"subject\":");
            json_string(w, f.name);
        }
    }
    json_text(w, ",\"inputs\":[");
    bool first = true;
    for (size_t i = 0; i < count; ++i)
    {
        if (litryn_command_signature_field(e.signature, i, &f) != LITRYN_OK)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        if (!f.ordered)
        {
            json_text(w, first ? "" : ",");
            json_field(w, f);
            first = false;
        }
    }
    json_text(w, "]}");
}

litryn_result litryn_command_manifest_json(const litryn_command_manifest_report *report,
                                           size_t capacity, litryn_vector *out)
{
    return litryn_command_manifest_json_libraries(report, NULL, 0, capacity, out);
}

litryn_result litryn_command_manifest_json_libraries(const litryn_command_manifest_report *report,
                                                     const litryn_command_manifest_library *used,
                                                     size_t library_count, size_t capacity,
                                                     litryn_vector *out)
{
    if (report == NULL || out == NULL || (library_count && !used))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    json_writer w = {.out = out, .capacity = capacity, .start = out->length, .status = LITRYN_OK};
    json_text(&w, "{\"commands\":[");
    const size_t count = litryn_command_manifest_count(report->result);
    bool first = true;
    for (size_t i = 0; i < count; ++i)
    {
        json_text(&w, first ? "" : ",");
        first = false;
        json_entry(&w, ((const stored_entry *)report->result->entries.data)[i].view, NULL);
    }
    for (size_t l = 0; l < library_count; ++l)
    {
        const size_t declared = litryn_command_manifest_count(used[l].manifest);
        for (size_t i = 0; i < declared; ++i)
        {
            json_text(&w, first ? "" : ",");
            first = false;
            json_entry(&w, ((const stored_entry *)used[l].manifest->entries.data)[i].view,
                       used[l].qualifier);
        }
    }
    json_text(&w, "]");
    if (report->outcome != LITRYN_COMMAND_MANIFEST_VALID)
    {
        json_text(&w, ",\"problem\":{\"from\":");
        json_number(&w, report->origin.start);
        json_text(&w, ",\"to\":");
        json_number(&w, report->origin.start + report->origin.length);
        json_text(&w, ",\"message\":");
        json_string(&w, text_bytes(report->message != NULL ? report->message : ""));
        json_text(&w, "}");
    }
    json_text(&w, "}");
    return w.status;
}
