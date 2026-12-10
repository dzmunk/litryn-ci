#ifndef LITRYN_COMMAND_MANIFEST_H
#define LITRYN_COMMAND_MANIFEST_H
#include "command_binding.h"
#include "litryn/vector.h"

/* Direct-root `\command(name, inputs: (...), ...){Lua}` declarations: the signature is read as
 * data, the Lua body only located. VM-free: collecting, validating and querying never run
 * helpers or bodies, and need no evaluation trust. See docs/COMMANDS.md#declarations. */
#define LITRYN_COMMAND_MANIFEST_DECLARATION "command"
/* Inputs become Lua locals, so their count leaves a body most of Lua's 200. */
#define LITRYN_COMMAND_MANIFEST_MAX_INPUTS 128u

typedef struct litryn_command_manifest litryn_command_manifest;

typedef struct litryn_command_manifest_limits
{
    size_t commands; /* Declarations with the same source declaration name. */
    /* Each signature's fields/bytes/storage; visits and depth bound the whole read. */
    litryn_command_limits schema;
} litryn_command_manifest_limits;

typedef enum litryn_command_manifest_outcome
{
    LITRYN_COMMAND_MANIFEST_VALID,
    LITRYN_COMMAND_MANIFEST_STRUCTURE,
    LITRYN_COMMAND_MANIFEST_UNKNOWN_FIELD,
    LITRYN_COMMAND_MANIFEST_VALUE,
    LITRYN_COMMAND_MANIFEST_NAME,
    LITRYN_COMMAND_MANIFEST_DUPLICATE,
    LITRYN_COMMAND_MANIFEST_SCHEMA,
    LITRYN_COMMAND_MANIFEST_UNSUPPORTED, /* Valid in the language, not implemented yet. */
    LITRYN_COMMAND_MANIFEST_LIMIT
} litryn_command_manifest_outcome;

typedef struct litryn_command_manifest_report
{
    litryn_command_manifest_outcome outcome;
    litryn_command_manifest *result; /* Only VALID, possibly with zero commands. */
    litryn_authored_handle subject;
    litryn_authored_origin origin;
    const char *message; /* Static sentence naming what was expected; NULL when VALID. */
    litryn_command_outcome schema_outcome;
    litryn_quantity_outcome quantity_outcome;
    litryn_flow_budget work;
} litryn_command_manifest_report;

/* What body a call takes (`takes:`); the Lua code sees it as `body`. */
typedef enum litryn_command_takes
{
    LITRYN_COMMAND_TAKES_NONE,
    LITRYN_COMMAND_TAKES_INLINE,
    LITRYN_COMMAND_TAKES_BLOCKS
} litryn_command_takes;

/* What a call produces (`returns:`). */
typedef enum litryn_command_returns
{
    LITRYN_COMMAND_RETURNS_INLINE,
    LITRYN_COMMAND_RETURNS_BLOCKS,
    LITRYN_COMMAND_RETURNS_VISUAL,
    LITRYN_COMMAND_RETURNS_VALUE /* A value of `result`, which stands in option values. */
} litryn_command_returns;

typedef struct litryn_command_manifest_entry
{
    litryn_command_bytes id;
    /* Inputs in declaration order, then `body` (ordered) when the command takes one. */
    const litryn_command_signature *signature;
    litryn_command_takes takes;
    litryn_command_returns returns;
    /* RETURNS_VALUE: the value's type, by its type name (LANGUAGE_12 §9a); `result_integer` for
     * `integer`. */
    litryn_command_type result;
    bool result_integer;
    litryn_authored_origin whole;
    /* A command has a Lua body, the payload between its braces, or is a native value function:
     * `value:` is exact arithmetic of its inputs, a handle into the declaring source's authored
     * result, and needs no Lua. */
    bool has_body;
    litryn_authored_origin body;
    litryn_authored_handle value;
} litryn_command_manifest_entry;

bool litryn_command_manifest_limits_valid(litryn_command_manifest_limits limits);
/* Reads only direct root children. The owned result retains no source or snapshot; its
 * origins are copied metadata. Semantic refusal publishes a located report without a
 * usable manifest; operational failure leaves *out unchanged. */
litryn_result litryn_command_manifest_collect(litryn_allocator allocator,
                                              const litryn_source *source, litryn_source_id id,
                                              const litryn_authored_result *authored,
                                              litryn_command_manifest_limits limits,
                                              litryn_command_manifest_report *out);
void litryn_command_manifest_destroy(litryn_command_manifest *manifest);
size_t litryn_command_manifest_count(const litryn_command_manifest *manifest);
/* Whether any declaration has a Lua body; value: functions need no Lua and no trust. */
bool litryn_command_manifest_has_lua(const litryn_command_manifest *manifest);
litryn_result litryn_command_manifest_entry_at(const litryn_command_manifest *manifest,
                                               size_t index, litryn_command_manifest_entry *out);
size_t litryn_command_manifest_find(const litryn_command_manifest *manifest,
                                    litryn_command_bytes id);
/* Whether a root child is exactly one unqualified declaration of this name. */
litryn_result litryn_command_manifest_is_declaration(const litryn_source *source,
                                                     litryn_source_id id,
                                                     const litryn_authored_result *authored,
                                                     litryn_authored_handle node, bool *out);

/* Appends the canonical schema JSON consumed by completion and contextual controls,
 * including a refusal's origin and message. At most `capacity` bytes; LIMIT otherwise. */
/* One used library's declared commands, spelled `qualifier.name` in the schema. */
typedef struct litryn_command_manifest_library
{
    const char *qualifier;
    const litryn_command_manifest *manifest;
} litryn_command_manifest_library;

/* The same schema with used libraries' commands after the document's. */
litryn_result litryn_command_manifest_json_libraries(const litryn_command_manifest_report *report,
                                                     const litryn_command_manifest_library *,
                                                     size_t library_count, size_t capacity,
                                                     litryn_vector *out);
litryn_result litryn_command_manifest_json(const litryn_command_manifest_report *report,
                                           size_t capacity, litryn_vector *out);
#endif
