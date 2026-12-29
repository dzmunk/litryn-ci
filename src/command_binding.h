#ifndef LITRYN_COMMAND_BINDING_H
#define LITRYN_COMMAND_BINDING_H
#include "content_value.h"
#include "litryn/vector.h"
#include "semantic_flow.h"

typedef struct litryn_command_signature litryn_command_signature;
typedef struct litryn_command_binding litryn_command_binding;

typedef struct litryn_command_bytes
{
    const unsigned char *data;
    size_t length;
} litryn_command_bytes;

bool litryn_command_bytes_equal(litryn_command_bytes a, litryn_command_bytes b);

typedef enum litryn_command_type
{
    LITRYN_COMMAND_STRING,
    LITRYN_COMMAND_BOOLEAN,
    LITRYN_COMMAND_SCALAR,
    LITRYN_COMMAND_LENGTH,
    LITRYN_COMMAND_RATIO,
    LITRYN_COMMAND_ANGLE, /* SCALAR + LITRYN_QUANTITY_ANGLE, as LENGTH and RATIO are. */
    LITRYN_COMMAND_CONTENT,
    LITRYN_COMMAND_SYMBOL, /* A bare name from `enum` or free, never a quoted String. */
    /* A colour, a paint (a colour or a gradient) or an outline (LANGUAGE §12 "Inputs"): the
     * calling document's name for it, as written (`rust`, `house.rust`, a built-in colour), or,
     * for a colour or paint written as an RGB colour, empty bytes and `rgb`. */
    LITRYN_COMMAND_COLOR,
    LITRYN_COMMAND_PAINT,
    LITRYN_COMMAND_GEOMETRY,
    /* A list of plain values, encoded in its bytes; litryn_command_list_next reads its items. */
    LITRYN_COMMAND_LIST
} litryn_command_type;

typedef struct litryn_command_value
{
    litryn_command_type type;

    union
    {
        litryn_command_bytes string;
        bool boolean;
        litryn_quantity quantity;
        litryn_content_reference content;
    } as;

    litryn_u32 rgb; /* COLOR or PAINT written as an RGB colour: its 0xRRGGBB. */
} litryn_command_value;

/* Whether a value of `type` is held in `as.string`'s bytes: strings, symbols, names and lists. */
bool litryn_command_type_bytes(litryn_command_type type);

/* A list's items, any number of them, each a number, length, percentage, angle, string, symbol or
 * boolean; a list holds no list or record. Its bytes are their encoding, which only these functions
 * read or write. */
litryn_result litryn_command_list_append(litryn_vector *bytes, const litryn_command_value *item);
/* The item at `*cursor` of `list`, advancing it; false at the end or on bytes no list holds. A
 * string item's bytes point into the list's. */
bool litryn_command_list_next(litryn_command_bytes list, size_t *cursor, litryn_command_value *out);
size_t litryn_command_list_count(litryn_command_bytes list);

typedef struct litryn_command_field
{
    litryn_command_bytes name;
    litryn_command_type type;
    /* ordered: the body, Content attached after the arguments. subject: the input written
     * first without its name; at most one field is the subject. */
    bool ordered, subject, has_default;
    litryn_command_value default_value;
    /* Admission. Choices: a Symbol input's values in declared order. Integer: a Scalar whose
     * reduced denominator is 1. A default must satisfy them. */
    const litryn_command_bytes *choices;
    size_t choice_count;
    /* Where its default, its type or its `\\choice` is written. */
    litryn_authored_origin written;
    bool integer;
} litryn_command_field;

typedef enum litryn_command_outcome
{
    LITRYN_COMMAND_BOUND,
    LITRYN_COMMAND_INVALID_SCHEMA,
    LITRYN_COMMAND_UNSUPPORTED_DEFAULT,
    LITRYN_COMMAND_INVALID_INVOCATION,
    LITRYN_COMMAND_NAME_MISMATCH,
    LITRYN_COMMAND_INPUT_COUNT,
    LITRYN_COMMAND_UNKNOWN_INPUT,
    LITRYN_COMMAND_DUPLICATE_INPUT,
    LITRYN_COMMAND_MISSING_INPUT,
    LITRYN_COMMAND_POSITIONAL_INPUT,
    LITRYN_COMMAND_TYPE_ERROR,
    LITRYN_COMMAND_UNSUPPORTED_VALUE,
    LITRYN_COMMAND_INVALID_VALUE,
    LITRYN_COMMAND_QUANTITY_ERROR,
    LITRYN_COMMAND_LIMIT,
    LITRYN_COMMAND_NOT_IN_ENUM,
    LITRYN_COMMAND_NOT_INTEGER
} litryn_command_outcome;

typedef struct litryn_command_limits
{
    size_t fields, bytes, visits, depth, storage_bytes;
} litryn_command_limits;

typedef enum litryn_command_presence
{
    LITRYN_COMMAND_SUPPLIED,
    LITRYN_COMMAND_DEFAULTED,
    LITRYN_COMMAND_ABSENT
} litryn_command_presence;

typedef struct litryn_command_input
{
    litryn_command_presence presence;
    litryn_command_value value;
    bool has_supplier;
    litryn_authored_handle supplier, authored_value;
    litryn_authored_origin origin, value_origin;
    size_t source_ordinal; /* Entry ordinal; SIZE_MAX for defaults/absence. */
} litryn_command_input;

typedef struct litryn_command_association
{
    litryn_source_id source_id;
    litryn_u64 revision, identity, version;
    size_t source_length;
    litryn_authored_handle invocation;
} litryn_command_association;

typedef struct litryn_command_bind_request
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    litryn_authored_handle invocation;
    litryn_command_bytes name; /* Resolved definition/alias spelling, checked against source. */
    bool qualified; /* Invocation spelled `\\library.name`; name is its second segment. */
    const litryn_command_signature *signature;
    litryn_u64 identity, version; /* Caller dependency claims; field index is Content ordinal. */
    litryn_command_limits limits;
    /* Names and calls a number, length or percentage argument may use (`\\gutter(cols)`); NULL
     * admits literal arithmetic only. */
    const litryn_quantity_names *names;
    /* The calling document's colours, paints, outlines and lists for those inputs; NULL admits no
     * name and no colour (a binding outside a document). */
    const struct litryn_command_values *values;
} litryn_command_bind_request;

/* What a colour, paint, outline or list argument is in the calling document. */
typedef struct litryn_command_resolved
{
    bool admitted; /* A value of the input's type: a name of one, or one written out. */
    /* Written out as a colour (not a name): whether it is an RGB colour, and its 0xRRGGBB. */
    bool rgb_colour;
    litryn_u32 rgb;
    /* A list by name: the list's expression, in the same authored result, or a library's in the
     * library's (`list_authored`, with its source and the names its items read); null when it is
     * in neither. */
    litryn_authored_handle list;
    const litryn_source *list_source;
    litryn_source_id list_id;
    const litryn_authored_result *list_authored;
    const litryn_quantity_names *list_names;
} litryn_command_resolved;

typedef struct litryn_command_values
{
    void *user;
    litryn_result (*read)(void *user, litryn_authored_handle value, litryn_command_type type,
                          litryn_command_resolved *out);
} litryn_command_values;

typedef struct litryn_command_work
{
    size_t fields, entries, names, source_bytes, decoded_bytes, quantity_nodes;
    size_t allocations, peak_bytes;
    litryn_flow_budget flow;
} litryn_command_work;

typedef struct litryn_command_report
{
    litryn_command_outcome outcome;
    litryn_command_binding *result; /* Only BOUND; no borrowed source/signature pointers. */
    litryn_authored_handle subject;
    size_t field;
    litryn_quantity_outcome quantity_outcome;
    litryn_command_work work;
} litryn_command_report;

/* Own copied, normalized schema/defaults. Ordered fields retain input order;
 * named fields sort by bytes. C descriptors are borrowed during this call only.
 * All limits positive. Semantic refusal changes only outcome; operational failure
 * changes neither output. Default Strings are strict UTF-8, including NUL. */
litryn_result litryn_command_signature_create(litryn_allocator allocator,
                                              const litryn_command_field *fields, size_t count,
                                              litryn_command_limits limits,
                                              litryn_command_outcome *outcome,
                                              litryn_command_signature **out);
void litryn_command_signature_destroy(litryn_command_signature *signature);
/* Visit the locations copied from a declaration. Only an owner with no
 * outstanding borrows may change them. Stop at the first refusal. */
typedef bool (*litryn_command_origin_visit)(void *user, litryn_authored_origin *at,
                                            const litryn_authored_origin *cold);
bool litryn_command_signature_origins(litryn_command_signature *current,
                                      const litryn_command_signature *cold,
                                      litryn_command_origin_visit visit, void *user);

size_t litryn_command_signature_count(const litryn_command_signature *signature);

const char *litryn_command_type_name(litryn_command_type type);
/* Incomplete is aggregate in authored storage. Local issues and recovery entries
 * own envelope errors; descendants remain opaque to channel binding. */
bool litryn_command_outer_valid(litryn_authored_node_info info, bool complete);
litryn_result litryn_command_signature_field(const litryn_command_signature *signature,
                                             size_t index, litryn_command_field *out);
/* Result owns schema and decoded values. Authored handles/origins are copied
 * metadata, not retained snapshots; Content expansion requires explicit live binding. */
litryn_result litryn_command_bind(litryn_allocator allocator,
                                  const litryn_command_bind_request *request,
                                  litryn_command_report *out);
/* Writes one bounded UTF-8 sentence naming the field, the expected kind and any finite
 * constraint for a binding refusal. No terminator is promised; returns the byte count. */
size_t litryn_command_explain(const litryn_command_signature *signature,
                              const litryn_command_report *report, unsigned char *out,
                              size_t capacity);
void litryn_command_binding_destroy(litryn_command_binding *binding);
/* Copied association only; no source/snapshot is retained or reopened. */
litryn_result litryn_command_binding_association(const litryn_command_binding *binding,
                                                 litryn_command_association *out);
size_t litryn_command_binding_count(const litryn_command_binding *binding);
litryn_result litryn_command_binding_input(const litryn_command_binding *binding, size_t index,
                                           litryn_command_field *field,
                                           litryn_command_input *input);
/* Import exactly one actual supplied Content field into its current call builder. */
litryn_result litryn_command_content_input(litryn_content_builder *builder,
                                           const litryn_command_binding *binding, size_t field,
                                           const litryn_source *source,
                                           const litryn_authored_result *authored,
                                           litryn_content_outcome *outcome,
                                           litryn_content_handle *out);
#endif
