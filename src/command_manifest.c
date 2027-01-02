#include "command_manifest.h"
#include "authored_value.h"
#include "color_value.h"
#include "command_names.h"
#include "hash_slot.h"
#include "presentation_value.h"
#include <stdint.h>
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
    /* The entries by name, open addressing: at the place its name's hash leads to, or the next free
     * one, each entry's ordinal and one more. A power of two of places, at most half taken. */
    size_t *places;
    size_t place_count;
};

typedef struct reader
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    litryn_command_manifest_report report;
    litryn_command_manifest *manifest;
    /* Declaration-local staging. `text` never moves after reservation; `lists` holds list
     * defaults' encodings, in field order, placed once the fields are read. */
    litryn_vector fields, choices, text, lists;
} reader;

static litryn_command_bytes view_text(const litryn_command_manifest *m, text_span span)
{
    return span.length == 0
               ? (litryn_command_bytes){0}
               : (litryn_command_bytes){.data = (const unsigned char *)m->text.data + span.offset,
                                        .length = span.length};
}

/* The place of a name: its entry's, or the free one it would take. */
static size_t place_of(const litryn_command_manifest *m, litryn_command_bytes id)
{
    const stored_entry *entries = m->entries.data;
    litryn_u64 key = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < id.length; ++i)
    {
        key = (key ^ id.data[i]) * UINT64_C(0x100000001b3);
    }
    size_t at = litryn_hash_slot(key, m->place_count - 1);
    while (m->places[at] &&
           !litryn_command_bytes_equal(view_text(m, entries[m->places[at] - 1].id), id))
    {
        at = (at + 1) & (m->place_count - 1);
    }
    return at;
}

/* Places for the entries and one more. */
static litryn_result make_place(litryn_command_manifest *m)
{
    const stored_entry *entries = m->entries.data;
    const size_t before = m->place_count;
    if (m->entries.length < before / 2)
    {
        return LITRYN_OK;
    }
    if (before > SIZE_MAX / 2 / sizeof(*m->places))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t count = before ? 2 * before : 16;
    size_t *places = NULL;
    TRY(litryn_allocate(m->allocator, count * sizeof(*places), _Alignof(size_t), (void **)&places));
    memset(places, 0, count * sizeof(*places));
    if (m->places)
    {
        litryn_deallocate(m->allocator, m->places, before * sizeof(*places), _Alignof(size_t));
    }
    m->places = places;
    m->place_count = count;
    for (size_t i = 0; i < m->entries.length; ++i)
    {
        places[place_of(m, view_text(m, entries[i].id))] = i + 1;
    }
    return LITRYN_OK;
}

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
    return litryn_authored_result_node(r->authored, h, out);
}

static bool bytes_is(litryn_command_bytes b, const char *text)
{
    return b.length == strlen(text) && (b.length == 0 || memcmp(b.data, text, b.length) == 0);
}

/* Copies an unqualified name; a qualified or absent name yields empty bytes. */
static litryn_result read_name(reader *r, litryn_authored_handle h, litryn_command_bytes *out)
{
    *out = (litryn_command_bytes){0};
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
    TRY(litryn_authored_decode_string(r->source, r->id, r->authored, h, NULL, &r->text, &read,
                                      &valid));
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

/* The closed set of LANGUAGE §12 "Inputs". */
static const type_name type_names[] = {
    {"length", LITRYN_COMMAND_LENGTH, false},     {"percentage", LITRYN_COMMAND_RATIO, false},
    {"angle", LITRYN_COMMAND_ANGLE, false},       {"number", LITRYN_COMMAND_SCALAR, false},
    {"integer", LITRYN_COMMAND_SCALAR, true},     {"string", LITRYN_COMMAND_STRING, false},
    {"boolean", LITRYN_COMMAND_BOOLEAN, false},   {"symbol", LITRYN_COMMAND_SYMBOL, false},
    {"color", LITRYN_COMMAND_COLOR, false},       {"paint", LITRYN_COMMAND_PAINT, false},
    {"geometry", LITRYN_COMMAND_GEOMETRY, false}, {"list", LITRYN_COMMAND_LIST, false},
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
    const litryn_authored_handle values = e.target;
    for (size_t i = 0; i < list.entry_count; ++i)
    {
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
 * out (LANGUAGE §12: a default is literal data). */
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
    const size_t start = r->lists.length;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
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
                                         NULL, &q));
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
        TRY(litryn_quantity_evaluate(r->allocator, r->source, r->id, r->authored, value, NULL, &q));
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
    else if (n.kind == LITRYN_AUTHORED_RECORD || n.kind == LITRYN_AUTHORED_COLOR_LITERAL)
    {
        /* A colour default is written out: a name means nothing before the document. */
        litryn_color_evaluation colour;
        TRY(litryn_color_evaluate(r->allocator, r->source, r->id, r->authored, value, NULL, NULL,
                                  NULL, &colour));
        if (colour.outcome != LITRYN_COLOR_EVALUATED || !colour.literal)
        {
            return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value,
                          "A colour default is an RGB colour written out, as in #1e3c5a");
        }
        f.type = LITRYN_COMMAND_COLOR;
        f.has_default = true;
        f.default_value = (litryn_command_value){.type = f.type, .rgb = colour.rgb & 0xffffffu};
    }
    else
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_VALUE, value, input_message);
    }
    if (REFUSED(r))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_whole(r->authored, value, &f.written));
    return litryn_vector_append(&r->fields, &f, 1);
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

/* One of `names`; `none` is written as the literal. */
static litryn_result read_keyword(reader *r, litryn_authored_handle value, const char *const *names,
                                  size_t count, const char *message, size_t *out)
{
    litryn_authored_node_info n;
    TRY(node_at(r, value, &n));
    litryn_command_bytes spelled = {.data = (const unsigned char *)"none", .length = 4};
    if (n.kind != LITRYN_AUTHORED_SENTINEL_LITERAL || n.flags != 0)
    {
        TRY(read_symbol(r, value, &spelled, message));
    }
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
    if (depth == LITRYN_COMMAND_MANIFEST_MAX_LEVELS)
    {
        return refuse(r, LITRYN_COMMAND_MANIFEST_LIMIT, h,
                      "value: nests at most 127 operations, a sum's among them");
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
            if (litryn_command_bytes_equal(fields[i].name, name))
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
    if (litryn_command_reserved(id.data, id.length))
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
            at = litryn_command_bytes_equal(fields[i].name, named) ? i : at;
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
        /* inline, blocks, visual, or a value's type name. */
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
            if (bytes_is(spelled, type_names[i].name))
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
    size_t choice = 0;
    size_t listed = 0;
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
    TRY(litryn_command_signature_create(r->allocator, fields, r->fields.length, &outcome,
                                        &signature));
    if (outcome != LITRYN_COMMAND_BOUND)
    {
        r->report.schema_outcome = outcome;
        return refuse(r, LITRYN_COMMAND_MANIFEST_SCHEMA, h,
                      "The signature is inconsistent: check duplicate input names and repeated "
                      "choices");
    }
    stored.view.signature = signature;
    litryn_command_manifest *m = r->manifest;
    litryn_result s = store_text(r, id, &stored.id);
    s = s == LITRYN_OK ? make_place(m) : s;
    const size_t place = s == LITRYN_OK ? place_of(m, id) : 0;
    s = s == LITRYN_OK ? litryn_vector_append(&m->entries, &stored, 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_command_signature_destroy(signature);
        return s;
    }
    m->places[place] = m->entries.length;
    return LITRYN_OK;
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

/* Each declaration on its own: one that cannot be read leaves the others as they are. */
static litryn_result collect(reader *r, litryn_vector *refused)
{
    const litryn_command_manifest_report valid = r->report;
    litryn_command_manifest_report first = valid;
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(r->authored, &root));
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->authored, root, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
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
        TRY(litryn_authored_result_whole(r->authored, child, &whole));
        r->report = valid;
        r->report.origin = whole;
        TRY(read_declaration(r, child, n, whole));
        if (!REFUSED(r))
        {
            continue;
        }
        const litryn_command_refusal found = {.outcome = r->report.outcome,
                                              .declaration = child,
                                              .subject = r->report.subject,
                                              .origin = whole};
        TRY(refused ? litryn_vector_append(refused, &found, 1) : LITRYN_OK);
        first = first.outcome == LITRYN_COMMAND_MANIFEST_VALID ? r->report : first;
    }
    r->report = first;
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
    if (m->places)
    {
        litryn_deallocate(m->allocator, m->places, m->place_count * sizeof(*m->places),
                          _Alignof(size_t));
    }
    litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_command_manifest));
}

litryn_result litryn_command_manifest_collect(litryn_allocator allocator,
                                              const litryn_source *source, litryn_source_id id,
                                              const litryn_authored_result *authored,
                                              litryn_vector *refused,
                                              litryn_command_manifest_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || source == NULL || authored == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    reader r = {.allocator = allocator,
                .source = source,
                .id = id,
                .authored = authored,
                .report = {.outcome = LITRYN_COMMAND_MANIFEST_VALID,
                           .subject = litryn_authored_handle_null(),
                           .schema_outcome = LITRYN_COMMAND_BOUND,
                           .quantity_outcome = LITRYN_QUANTITY_EVALUATED}};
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
        s = collect(&r, refused);
    }
    litryn_vector_destroy(&r.fields);
    litryn_vector_destroy(&r.choices);
    litryn_vector_destroy(&r.text);
    litryn_vector_destroy(&r.lists);
    if (s != LITRYN_OK)
    {
        litryn_command_manifest_destroy(r.manifest);
        return s;
    }
    r.report.result = r.manifest;
    *out = r.report;
    return LITRYN_OK;
}

bool litryn_command_manifest_origins(litryn_command_manifest *current,
                                     const litryn_command_manifest *cold,
                                     litryn_command_origin_visit visit, void *user)
{
    stored_entry *entries = current->entries.data;
    const stored_entry *check = cold ? cold->entries.data : NULL;
    if (cold && current->entries.length != cold->entries.length)
    {
        return false;
    }
    for (size_t i = 0; i < current->entries.length; ++i)
    {
        litryn_command_manifest_entry *e = &entries[i].view;
        const litryn_command_manifest_entry *other = check ? &check[i].view : NULL;
        if (!visit(user, &e->whole, other ? &other->whole : NULL) ||
            !visit(user, &e->body, other ? &other->body : NULL) ||
            !litryn_command_signature_origins((litryn_command_signature *)e->signature,
                                              other ? other->signature : NULL, visit, user))
        {
            return false;
        }
    }
    return true;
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

size_t litryn_command_manifest_find(const litryn_command_manifest *m, litryn_command_bytes id)
{
    return m && m->place_count ? m->places[place_of(m, id)] - 1 : SIZE_MAX; /* 0 - 1 there. */
}
