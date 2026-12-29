#ifndef LITRYN_COMMAND_VALUE_H
#define LITRYN_COMMAND_VALUE_H
#include "command_manifest.h"

/* Native value functions: a call to `\command(name, ..., value: expr)` evaluated exactly, with no
 * Lua and no trust. The call binds against the declaration's signature in the calling source; the
 * value then evaluates in the declaring source, with the bound inputs as its only names. VM-free;
 * see docs/SCRIPTING.md#declarations. */
typedef struct litryn_command_value_request
{
    /* The call. */
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
    litryn_authored_handle invocation;
    bool qualified; /* `\house.gutter(2)`: the name's second segment names the command. */
    /* The declarations and the source that holds them: the calling source unless qualified. */
    const litryn_command_manifest *manifest;
    const litryn_source *declaring_source;
    litryn_source_id declaring_id;
    const litryn_authored_result *declaring_authored;
    litryn_command_limits limits; /* For binding the call. */
    /* What a number, length or percentage argument may read at the call: the caller's shared values
     * and value functions, `\\gutter(cols)`, `\\gutter(\\gutter(2))`. NULL: literals only. */
    const litryn_quantity_names *names;
    /* The call stands among visuals (LANGUAGE §9): a command with a Lua body declaring
     * `returns: visual` binds as one declaring a value does, LUA with `visual` set. */
    bool visual;
} litryn_command_value_request;

typedef enum litryn_command_value_outcome
{
    LITRYN_COMMAND_VALUE_EVALUATED,
    LITRYN_COMMAND_VALUE_UNKNOWN,  /* No declaration of that name. */
    LITRYN_COMMAND_VALUE_KIND,     /* A command with a Lua body whose result is not a value. */
    LITRYN_COMMAND_VALUE_BINDING,  /* The call does not match the signature; see binding. */
    LITRYN_COMMAND_VALUE_QUANTITY, /* The value did not evaluate; see quantity. */
    /* A command with a Lua body declaring `returns:` a value (LANGUAGE §9): the call is bound,
     * and its value is Lua's to give, never computed here; see bound. */
    LITRYN_COMMAND_VALUE_LUA,
    /* Such a command takes an input no call in an option passes to Lua: Content, a colour, a
     * paint, an outline or a list. */
    LITRYN_COMMAND_VALUE_LUA_INPUT
} litryn_command_value_outcome;

typedef struct litryn_command_value_report
{
    litryn_command_value_outcome outcome;
    size_t declaration; /* The declaration's ordinal in the manifest; SIZE_MAX when unknown. */
    litryn_command_outcome binding;
    litryn_authored_handle subject; /* BINDING: the argument it is at (litryn_command_report). */
    litryn_quantity_outcome quantity;
    litryn_quantity value;
    bool contextual; /* The value holds em or percent: the use's basis resolves it. */
    /* LUA: the bound call, owned by the caller, and the value type its declaration returns. */
    litryn_command_binding *bound;
    litryn_command_type result;
    bool result_integer;
    bool visual; /* LUA for a `returns: visual` command, asked for by the request. */
} litryn_command_value_report;

/* Semantic refusal is the report's outcome with OK; operational failure leaves *out unchanged.
 * The budget charges the binding's visits and the value's evaluation. */
litryn_result litryn_command_value_evaluate(litryn_allocator allocator,
                                            const litryn_command_value_request *request,
                                            litryn_flow_budget *budget,
                                            litryn_command_value_report *out);
#endif
