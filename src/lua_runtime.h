#ifndef LITRYN_LUAJIT_H
#define LITRYN_LUAJIT_H

#include "command_binding.h"
#include "command_manifest.h"
#include "content_value.h"
#include "litryn/authored.h"

/* Private optional native adapter; no VM type enters this interface. */
#ifdef LITRYN_LUA51
#define LITRYN_LUAJIT_COMMIT \
    "sha256:2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333"
#define LITRYN_LUAJIT_VERSION "Lua 5.1.5"
#else
#define LITRYN_LUAJIT_COMMIT "c6ffc141a8762b41703f9287d63d93622a13dd8f"
#define LITRYN_LUAJIT_VERSION "LuaJIT 2.1.1788856981"
#endif

typedef enum litryn_luajit_mode
{
    LITRYN_LUAJIT_COMPILE,
    LITRYN_LUAJIT_EVALUATE
} litryn_luajit_mode;

typedef enum litryn_luajit_outcome
{
    LITRYN_LUAJIT_COMPILED,
    LITRYN_LUAJIT_EVALUATED,
    LITRYN_LUAJIT_PREPARED,
    LITRYN_LUAJIT_INVALID_SITE,
    LITRYN_LUAJIT_COMPILE_ERROR,
    LITRYN_LUAJIT_RUNTIME_ERROR,
    LITRYN_LUAJIT_PAYLOAD_LIMIT,
    LITRYN_LUAJIT_VM_LIMIT,
    LITRYN_LUAJIT_INSTRUCTION_LIMIT,
    LITRYN_LUAJIT_RESULT_LIMIT,
    LITRYN_LUAJIT_RESULT_ARITY,
    LITRYN_LUAJIT_UNSUPPORTED_RESULT,
    LITRYN_LUAJIT_NONFINITE_NUMBER,
    LITRYN_LUAJIT_INPUT_LIMIT,
    LITRYN_LUAJIT_NATIVE_LIMIT,
    LITRYN_LUAJIT_NATIVE_ERROR,
    LITRYN_LUAJIT_CONTENT_ERROR,
    LITRYN_LUAJIT_COMMAND_ERROR,
    LITRYN_LUAJIT_INITIALIZATION_FAILED
} litryn_luajit_outcome;

typedef enum litryn_luajit_value_kind
{
    LITRYN_LUAJIT_NIL,
    LITRYN_LUAJIT_BOOLEAN,
    LITRYN_LUAJIT_NUMBER,
    LITRYN_LUAJIT_BYTES,
    LITRYN_LUAJIT_QUANTITY,
    LITRYN_LUAJIT_CONTENT
} litryn_luajit_value_kind;

typedef enum litryn_luajit_operation
{
    LITRYN_LUAJIT_OP_NONE,
    LITRYN_LUAJIT_OP_PERCENT,
    LITRYN_LUAJIT_OP_KIND,
    LITRYN_LUAJIT_OP_DEGREES,
    LITRYN_LUAJIT_OP_ADD,
    LITRYN_LUAJIT_OP_SUBTRACT,
    LITRYN_LUAJIT_OP_MULTIPLY,
    LITRYN_LUAJIT_OP_DIVIDE,
    LITRYN_LUAJIT_OP_NEGATE,
    LITRYN_LUAJIT_OP_EQUAL,
    LITRYN_LUAJIT_OP_LESS,
    LITRYN_LUAJIT_OP_LESS_EQUAL,
    LITRYN_LUAJIT_OP_TEXT,
    LITRYN_LUAJIT_OP_CONTENT,
    LITRYN_LUAJIT_OP_STRONG,
    LITRYN_LUAJIT_OP_EMPHASIS,
    LITRYN_LUAJIT_OP_STRIKE,
    LITRYN_LUAJIT_OP_STYLE,
    LITRYN_LUAJIT_OP_FORWARD,
    LITRYN_LUAJIT_OP_HEADING,
    LITRYN_LUAJIT_OP_PAGE_NUMBER,
    LITRYN_LUAJIT_OP_DECIMAL,
    LITRYN_LUAJIT_OP_BLOCK,
    LITRYN_LUAJIT_OP_SHOW,
    LITRYN_LUAJIT_OP_LIST,
    LITRYN_LUAJIT_OP_ITEM,
    LITRYN_LUAJIT_OP_LINK,
    LITRYN_LUAJIT_OP_REF,
    LITRYN_LUAJIT_OP_FIGURE,
    LITRYN_LUAJIT_OP_CAPTION,
    LITRYN_LUAJIT_OP_TABLE,
    LITRYN_LUAJIT_OP_ROW,
    LITRYN_LUAJIT_OP_CELL,
    LITRYN_LUAJIT_OP_FR,
    LITRYN_LUAJIT_OP_VISUAL /* A visual constructor: doc.rectangle{…}, doc.group{…}, … */
} litryn_luajit_operation;

typedef enum litryn_luajit_input_kind
{
    LITRYN_LUAJIT_INPUT_QUANTITY,
    LITRYN_LUAJIT_INPUT_CONTENT
} litryn_luajit_input_kind;

typedef struct litryn_luajit_input
{
    litryn_luajit_input_kind kind;

    union
    {
        litryn_quantity quantity;
        litryn_content_binding content; /* Must match request source and snapshot exactly. */
    } as;

    litryn_u64 identity;
    litryn_u64 version;
} litryn_luajit_input;

typedef struct litryn_luajit_dependency
{
    litryn_luajit_input_kind kind;

    union
    {
        litryn_quantity quantity;
        litryn_content_reference content; /* Copied metadata only, no snapshot pointer. */
    } as;

    litryn_u64 identity;
    litryn_u64 version;
} litryn_luajit_dependency;

typedef struct litryn_luajit_limits
{
    /* All positive and finite. VM charge includes headers and simultaneous old/new
     * realloc blocks. Shrink retains capacity. Instruction hooks bound execution,
     * not compilation time, native stack, wall time or total process memory. */
    size_t payload_bytes;
    size_t vm_bytes;
    litryn_u64 instructions;
    size_t result_bytes;
    size_t diagnostic_bytes;
    size_t input_count;           /* Positive allowance; actual request count may be zero. */
    litryn_u64 native_operations; /* At most N script-invoked native callbacks. */
    litryn_content_limits content;
    size_t table_entries; /* Cumulative raw table visits, including ordered second pass. */
} litryn_luajit_limits;

typedef struct litryn_luajit_request
{
    /* Borrowed immutable associations for this call only. The handle must belong
     * to this snapshot. Caller callbacks must not mutate/reenter these inputs. */
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    litryn_authored_handle site;
    litryn_luajit_mode mode;
    litryn_luajit_limits limits;
    /* Ordered chunk varargs, copied into the owned dependency array even when
     * unused. Identity/version are caller claims, not authored handles. Invalid
     * canonical encodings are operational errors before any VM creation. */
    const litryn_luajit_input *inputs;
    size_t input_count;
    /* Explicit native publishing context: one-based parent instance page, zero
     * unavailable. No ambient layout lookup; included in prepared replay identity. */
    litryn_u32 page_number;
    /* That page's label (LANGUAGE §7), what doc.page_number() writes: its `page_label_length`
     * bytes, however long, borrowed for this call (none: NULL or "" and zero). */
    const char *page_label;
    size_t page_label_length;
    /* A library's setup: its qualifier, so `named = 'body'` in its Lua means its own
     * `house.body`. NULL for a document's setup. Borrowed for this call. */
    const char *style_qualifier;

    /* With it, the library's own value names (its `\\let`s, then their records' fields): the
     * first record's name, each next one `stride` bytes further, each a NUL-terminated string: an
     * option's String naming one is the library's, so `stroke = 'rule'` is `house.rule` (LANGUAGE
     * §12 "Names"). Borrowed for this call. */
    struct
    {
        const char *const *first;
        size_t stride, count;
    } library_values[2];

    /* With it, the library's own artworks (its graph's owners' ids, read as the value names are):
     * `doc.place{'header'}` in its Lua places its `house.header` (LANGUAGE §7). Borrowed for this
     * call. */
    struct
    {
        const char *const *first;
        size_t stride, count;
    } library_artworks;
} litryn_luajit_request;

typedef enum litryn_luajit_command_outcome
{
    LITRYN_LUAJIT_COMMAND_COMPLETE,
    LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME,
    LITRYN_LUAJIT_COMMAND_SETUP_ARITY,
    LITRYN_LUAJIT_COMMAND_BINDING,
    LITRYN_LUAJIT_COMMAND_RETURN_TYPE,
    LITRYN_LUAJIT_COMMAND_LIMIT
} litryn_luajit_command_outcome;

typedef enum litryn_luajit_phase
{
    LITRYN_LUAJIT_VALUE_PHASE,
    LITRYN_LUAJIT_SETUP_PHASE,
    LITRYN_LUAJIT_BIND_PHASE,
    LITRYN_LUAJIT_CALLBACK_PHASE
} litryn_luajit_phase;

typedef struct litryn_luajit_call_source
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    /* The call names its library, `\\house.note`; false for `\\note` written in that library's
     * artwork (LANGUAGE §7), whose one segment names the command. */
    bool qualified;
} litryn_luajit_call_source;

typedef struct litryn_luajit_command_request
{
    /* setup uses EVALUATE and zero chunk inputs: the source's root \\lua helpers, or a null
     * site when it has none. Both selected handles belong to this one immutable association. */
    litryn_luajit_request setup;
    litryn_authored_handle invocation;
    litryn_u64 identity;
    litryn_command_limits binding; /* What binding the call may take. */
    /* Required declarations of the setup's source, borrowed for this call: each command's
     * signature and the origin of its Lua body, which runs after the helpers. */
    const litryn_command_manifest *declared;
    /* Where the invocation lives when it is not the setup's own source: a document calling a
     * library's command as `\\house.note{...}`. Each file keeps its own source identity: setup
     * reads the library, while binding and Content inputs read the document. A NULL source means
     * the setup's source, and only then is a qualified invocation an invalid site. */
    litryn_luajit_call_source call;
    /* The document's shared values and value functions, which a call's length, percentage and
     * number arguments may read (`\\x(w: gutter)`); NULL admits literal arguments only. Borrowed
     * for this call, and resolved against the call's own source. */
    const litryn_quantity_names *names;
    /* Its colours, paints, outlines and lists, which those inputs' arguments name; NULL admits no
     * name and no colour. */
    const litryn_command_values *values;
    /* The call already bound by its caller (a Lua-valued call in an option, bound by the graph
     * build: LANGUAGE §9), used instead of binding the invocation; it takes no Content. NULL
     * binds here. Borrowed for this call. */
    const litryn_command_binding *bound;
    /* A recording needs the bound inputs even when the callback fails. */
    bool keep_binding;
} litryn_luajit_command_request;

typedef struct litryn_luajit_setup_request
{
    litryn_luajit_request setup;
    litryn_u64 identity;
} litryn_luajit_setup_request;

typedef struct litryn_luajit_command_info
{
    litryn_luajit_command_outcome outcome;
    litryn_luajit_phase phase;
    litryn_u64 identity;
    litryn_authored_handle invocation;
    litryn_authored_origin whole, name, header;
    size_t selected;               /* The called declaration. */
    litryn_command_report binding; /* Owns bound inputs on success, also on failure if asked. */
} litryn_luajit_command_info;

typedef struct litryn_luajit_work
{
    size_t source_bytes;
    size_t diagnostic_source_bytes;
    size_t vm_allocations;
    size_t vm_peak_bytes;
    size_t vm_live_bytes;
    size_t adapter_allocations;
    size_t adapter_bytes;
    litryn_u64 hook_polls;
    size_t result_bytes;
    size_t diagnostic_bytes;
    size_t inputs_validated;
    size_t inputs_marshaled;
    size_t namespace_lookups;
    size_t native_bindings; /* Installed quantity/Content callbacks; excludes access guards. */
    litryn_u64 native_operations;
    size_t table_entries;
    size_t setup_executions, callback_executions;
    litryn_content_work content;
    bool jit_disabled;
} litryn_luajit_work;

typedef struct litryn_luajit_result litryn_luajit_result;

typedef struct litryn_luajit_view
{
    const litryn_content_value *content;          /* Owned by this result. */
    const litryn_luajit_dependency *dependencies; /* Owned copies of all declared inputs. */
    size_t dependency_count;
    double number;              /* Lua binary64, not an exact native quantity. */
    const unsigned char *bytes; /* Owned by result, no terminator promised. */
    size_t byte_length;
    const unsigned char *diagnostic;
    size_t diagnostic_length;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    size_t chunk_line;           /* Zero means unavailable, never an invented column. */
    const char *runtime_version; /* Static pinned build identity. */
    const char *runtime_commit;
    litryn_authored_origin whole;
    litryn_authored_origin payload;
    litryn_authored_origin line_range; /* Payload portion of reported physical line. */
    litryn_quantity quantity;
    litryn_luajit_work work;
    litryn_luajit_command_info invocation;
    litryn_luajit_outcome outcome;
    litryn_luajit_value_kind kind;            /* Only EVALUATED has a value. */
    litryn_content_outcome content_outcome;   /* CONTENT_ERROR only. */
    litryn_quantity_outcome quantity_outcome; /* Only NATIVE_ERROR. */
    litryn_luajit_operation operation;        /* Failed or refused native operation. */
    litryn_authored_handle site;              /* Snapshot-local metadata, not a retained handle. */
    bool command;
    bool boolean;
    bool page_label; /* doc.page_number() was asked for the label the request gives. */
    bool page_field; /* doc.page_number() made a field in running text. */
    bool diagnostic_truncated;
    bool has_payload;
    bool has_line_range;
} litryn_luajit_view;

bool litryn_luajit_limits_valid(litryn_luajit_limits limits);
/* Test hook: one value evaluated alone, the entry the runtime's semantics, quota and failure tests
 * drive; no product path calls it (SCRIPTING). Fresh VM per request, no libraries; only the doc
 * quantity/Content services. Both semantic successes and refusals publish one owned result;
 * operational errors leave *out unchanged. Result bytes/metadata survive source, authored snapshot
 * and VM destruction. The allocator must remain alive until destroy. This is not process
 * isolation. */
litryn_result litryn_luajit_run(litryn_allocator allocator, const litryn_luajit_request *request,
                                litryn_luajit_result **out);
litryn_result litryn_luajit_invoke(litryn_allocator allocator,
                                   const litryn_luajit_command_request *request,
                                   litryn_luajit_result **out);
/* Prepare runs the helpers alone, with zero returns and no caller inputs. Replay requires the live
 * PREPARED result from this exact checked setup association, and runs the helpers again before the
 * call in a fresh environment. */
litryn_result litryn_luajit_prepare(litryn_allocator allocator,
                                    const litryn_luajit_setup_request *request,
                                    litryn_luajit_result **out);
litryn_result litryn_luajit_replay(litryn_allocator allocator,
                                   const litryn_luajit_command_request *request,
                                   const litryn_luajit_result *prepared,
                                   litryn_luajit_result **out);
/* Bind natively and ask for an already evaluated Content result. Neither helpers nor the
 * command run. A missing result returns OK with *out NULL. A binding error has its usual
 * diagnostic and the current source location. */
typedef litryn_result litryn_luajit_reader(void *, const litryn_luajit_view *,
                                           const litryn_content_value **, bool *page_label);
litryn_result litryn_luajit_read(litryn_allocator, const litryn_luajit_command_request *,
                                 litryn_luajit_reader *, void *, litryn_luajit_result **out);
litryn_result litryn_luajit_get(const litryn_luajit_result *result, litryn_luajit_view *out);
/* Whether a run was stopped at a limit of one call (SCRIPTING "Limits of one call"): its steps, its
 * memory, its native operations, or what it makes. */
bool litryn_luajit_limited(const litryn_luajit_view *view);
void litryn_luajit_destroy(litryn_luajit_result *result);

#endif
