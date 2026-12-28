#include "command_names.h"
#include "litryn/vector.h"
#include "lua_language.h"
#include "lua_runtime.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#ifndef LITRYN_LUA51
#include <lj_arch.h>
#include <luajit.h>

#if !LJ_GC64 || LJ_HASFFI || LJ_52 || !LJ_HASJIT || !LJ_NO_UNWIND
#error "Litryn requires pinned GC64/internal-unwind LuaJIT, FFI/Lua52 off, JIT compiled in"
#endif
#endif
_Static_assert(sizeof(lua_Number) == sizeof(double) && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024 &&
                   DBL_MIN_EXP == -1021 && FLT_RADIX == 2,
               "Lua number export requires binary64");

struct litryn_luajit_result
{
    litryn_allocator allocator;
    litryn_luajit_view view;
    size_t registration_bytes;
    litryn_u32 page_number;
    /* The request's page label, held here whole however long, after the record. */
    size_t page_label_length;
    char page_label[];
};

typedef union vm_block
{
    max_align_t alignment;
    size_t capacity;
} vm_block;

/* One declared command; its signature is borrowed from the declaration. */
typedef struct registration
{
    size_t name, length;
    const litryn_command_signature *signature;
} registration;

typedef struct evaluation
{
    const litryn_luajit_request *request;
    litryn_luajit_result *result;
    unsigned char *payload;
    size_t payload_length;
    bool read;
    bool quota;
    bool native_failure;
    litryn_content_builder *builder;
    litryn_result status;
    const litryn_luajit_command_request *command;
    litryn_vector registrations, names, manifest;
    /* The called command's body, for locating a diagnostic on one of its lines; the helpers
     * are `payload`. Each chunk has its own name, so a line maps into the right one. */
    const unsigned char *chunk;
    size_t chunk_length;
    litryn_authored_origin chunk_origin;
    unsigned char *body; /* Owned: preamble, "return ", then the body's payload. */
    size_t body_length;
    bool prepare;
    const litryn_luajit_result *prepared;
    size_t registry_live;
    bool registry_limit, sealed;
    litryn_command_bytes call_name;
    int anchors; /* The slots of `litryn.anchored` taken. */
} evaluation;

/* The invocation's own source: a library call binds against its document. */
static const litryn_source *call_source(const evaluation *e)
{
    return e->command->call.source ? e->command->call.source : e->request->source;
}

static const litryn_authored_result *call_authored(const evaluation *e)
{
    return e->command->call.source ? e->command->call.authored : e->request->authored;
}

static litryn_result allocate_output(evaluation *e, size_t size, void **out)
{
    if (e->status != LITRYN_OK)
    {
        return e->status;
    }
    litryn_luajit_work *w = &e->result->view.work;
    if (size > SIZE_MAX - w->adapter_bytes || w->adapter_allocations == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result status = litryn_allocate(e->result->allocator, size, _Alignof(max_align_t), out);
    if (status == LITRYN_OK)
    {
        ++w->adapter_allocations;
        w->adapter_bytes += size;
    }
    return status;
}

/* Lua's NULL osize may be a type tag. Live capacity, not osize, owns release
 * metadata. Failed growth leaves the old allocation untouched. */
static void *vm_allocate(void *user, void *memory, size_t old_size, size_t size)
{
    evaluation *e = user;
    litryn_luajit_work *w = &e->result->view.work;
    vm_block *old = memory == NULL ? NULL : (vm_block *)memory - 1;
    if (size == 0)
    {
        if (old != NULL)
        {
            const size_t charge = sizeof(*old) + old->capacity;
            w->vm_live_bytes -= charge;
            litryn_deallocate(e->result->allocator, old, charge, _Alignof(max_align_t));
        }
        return NULL;
    }
    if (old != NULL && size <= old->capacity)
    {
        return memory;
    }
    if (e->status != LITRYN_OK || e->quota)
    {
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(vm_block) || w->vm_allocations == SIZE_MAX)
    {
        e->status = LITRYN_ERROR_OVERFLOW;
        return NULL;
    }
    const size_t charge = size + sizeof(vm_block);
    if (charge > e->request->limits.vm_bytes - w->vm_live_bytes)
    {
        e->quota = true;
        return NULL;
    }
    vm_block *block = NULL;
    e->status =
        litryn_allocate(e->result->allocator, charge, _Alignof(max_align_t), (void **)&block);
    if (e->status != LITRYN_OK)
    {
        return NULL;
    }

#ifndef LITRYN_LUA51
    /* The pinned GC64 representation retains 47 address bits. Check the whole
     * allocation before Lua can store any interior GC pointer. */
    const uintptr_t limit = UINT64_C(1) << 47;
    const uintptr_t address = (uintptr_t)block;
    if (address >= limit || charge > limit - address)
    {
        litryn_deallocate(e->result->allocator, block, charge, _Alignof(max_align_t));
        e->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
#endif
    block->capacity = size;
    ++w->vm_allocations;
    w->vm_live_bytes += charge;
    if (w->vm_live_bytes > w->vm_peak_bytes)
    {
        w->vm_peak_bytes = w->vm_live_bytes;
    }
    if (old != NULL)
    {
        /* Lua supplies the live logical size, which may be below capacity after
         * a shrink. No uninitialized retained capacity is read. */
        memcpy(block + 1, memory, old_size < size ? old_size : size);
        (void)vm_allocate(user, memory, old_size, 0);
    }
    return block + 1;
}

/* Lua names a chunk's line as `name:line:`: the helpers are litryn-island, a body
 * litryn-command. */
static void diagnostic_line(evaluation *e, const char *bytes, size_t length)
{
    static const char helpers[] = "litryn-island:";
    static const char body[] = "litryn-command:";
    const unsigned char *text = NULL;
    size_t text_length = 0;
    litryn_authored_origin origin = {0};
    size_t index = 0;
    if (length > sizeof(helpers) - 1 && memcmp(bytes, helpers, sizeof(helpers) - 1) == 0)
    {
        index = sizeof(helpers) - 1;
        text = e->payload;
        text_length = e->payload_length;
        origin = e->result->view.payload;
    }
    else if (length > sizeof(body) - 1 && memcmp(bytes, body, sizeof(body) - 1) == 0 &&
             e->chunk != NULL)
    {
        index = sizeof(body) - 1;
        text = e->chunk;
        text_length = e->chunk_length;
        origin = e->chunk_origin;
    }
    else
    {
        return;
    }
    size_t line = 0;
    while (index < length && bytes[index] >= '0' && bytes[index] <= '9')
    {
        const size_t digit = (size_t)(bytes[index++] - '0');
        if (line > (SIZE_MAX - digit) / 10)
        {
            return;
        }
        line = line * 10 + digit;
    }
    if (line == 0 || index == length || bytes[index] != ':')
    {
        return;
    }
    litryn_luajit_view *v = &e->result->view;
    v->chunk_line = line;
    size_t current = 1;
    size_t start = 0;
    size_t at = 0;
    while (at < text_length && current < line)
    {
        const unsigned char ch = text[at++];
        if (ch == '\r' || ch == '\n')
        {
            if (at < text_length && (text[at] == '\r' || text[at] == '\n') && text[at] != ch)
            {
                ++at;
            }
            ++current;
            start = at;
        }
    }
    if (current == line)
    {
        while (at < text_length && text[at] != '\r' && text[at] != '\n')
        {
            ++at;
        }
        v->has_line_range = true;
        v->line_range = origin;
        v->line_range.start += start;
        v->line_range.length = at - start;
    }
    v->work.diagnostic_source_bytes = at;
}

static void diagnose(evaluation *e, const char *bytes, size_t length)
{
    if (e->status != LITRYN_OK)
    {
        return;
    }
    litryn_luajit_view *v = &e->result->view;
    diagnostic_line(e, bytes, length);
    const size_t count =
        length < e->request->limits.diagnostic_bytes ? length : e->request->limits.diagnostic_bytes;
    v->diagnostic_truncated = count != length;
    if (count != 0)
    {
        void *copy = NULL;
        e->status = allocate_output(e, count, &copy);
        if (e->status != LITRYN_OK)
        {
            return;
        }
        memcpy(copy, bytes, count);
        v->diagnostic = copy;
        v->diagnostic_length = count;
        v->work.diagnostic_bytes = count;
    }
}

static void lua_diagnostic(evaluation *e, lua_State *state)
{
    if (e->quota)
    {
        return; /* Lua's words for it name no limit (refusal_words). */
    }
    /* Only exact String access: no number coercion or user __tostring call. */
    if (lua_type(state, -1) == LUA_TSTRING)
    {
        size_t size = 0;
        const char *bytes = lua_tolstring(state, -1, &size);
        diagnose(e, bytes, size);
    }
    else
    {
        static const char message[] = "Lua error without a string diagnostic";
        diagnose(e, message, sizeof(message) - 1);
    }
}

static const char *read_payload(lua_State *state, void *user, size_t *size)
{
    evaluation *e = user;
    (void)state;
    *size = e->read ? 0 : e->payload_length;
    e->read = true;
    /* One bounded payload copy gives lj_lex_setup a deterministic first buffer,
     * including a BOM even when its bytes came from separate source pieces. */
    return (const char *)e->payload;
}

static void instruction_hook(lua_State *state, lua_Debug *debug)
{
    void *user = NULL;
    (void)debug;
    (void)lua_getallocf(state, &user);
    evaluation *e = user;
    if (++e->result->view.work.hook_polls >= e->request->limits.instructions)
    {
        e->result->view.outcome = LITRYN_LUAJIT_INSTRUCTION_LIMIT;
        lua_pushnil(state);
        (void)lua_error(state);
    }
}

/* GC64 GCudata ends on an eight-byte boundary (pinned lj_obj.h). Copying the
 * inline value also avoids relying on a typed alias into VM-managed storage. */
_Static_assert(_Alignof(litryn_quantity) <= 8, "quantity userdata alignment");
_Static_assert(_Alignof(litryn_content_handle) <= 8, "Content userdata alignment");

/* Name `i` of a library's names: the string `i` strides after the first record's. */
static const char *library_name(const char *const *first, size_t stride, size_t i)
{
    const char *name;
    memcpy(&name, (const unsigned char *)first + i * stride, sizeof(name));
    return name;
}

static evaluation *environment(lua_State *state)
{
    void *user = NULL;
    (void)lua_getallocf(state, &user);
    return user;
}

/* Says of the doc function that runs, by its name there, what it `refused`, after the line that
 * calls it as Lua's own errors do; nothing where something is said already or no function of doc's
 * runs. It allocates nothing in Lua's own memory, whose limit could take the cause's place. */
static void diagnose_call(evaluation *e, lua_State *state, const char *refused)
{
    lua_Debug at;
    if (e->result->view.diagnostic_length || !lua_checkstack(state, 4) ||
        !lua_getstack(state, 0, &at) || !lua_getinfo(state, "f", &at))
    {
        return;
    }
    const int running = lua_gettop(state);
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.doc");
    lua_pushnil(state);
    while (lua_next(state, running + 1) != 0)
    {
        if (lua_rawequal(state, -1, running))
        {
            char text[256];
            const char *const name = lua_tostring(state, -2);
            const bool line =
                lua_getstack(state, 1, &at) && lua_getinfo(state, "Sl", &at) && at.currentline > 0;
            const int n = line ? snprintf(text, sizeof(text), "%s:%d: doc.%s %s", at.short_src,
                                          at.currentline, name, refused)
                               : snprintf(text, sizeof(text), "doc.%s %s", name, refused);
            diagnose(e, text, n < 0 ? 0 : (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1);
            break;
        }
        lua_pop(state, 1);
    }
    lua_settop(state, running - 1);
}

static int native_error(lua_State *state, litryn_quantity_outcome outcome)
{
    evaluation *e = environment(state);
    e->native_failure = true;
    e->result->view.outcome = LITRYN_LUAJIT_NATIVE_ERROR;
    e->result->view.quantity_outcome = outcome;
    diagnose_call(e, state, "was given something it does not take");
    lua_pushnil(state); /* No diagnostic allocation can replace the native cause. */
    return lua_error(state);
}

static bool quantity_at(lua_State *state, int index, litryn_quantity *out)
{
    if (lua_type(state, index) != LUA_TUSERDATA || lua_objlen(state, index) != sizeof(*out) ||
        !lua_getmetatable(state, index))
    {
        return false;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.quantity");
    const bool match = lua_rawequal(state, -1, -2) != 0;
    lua_pop(state, 2);
    if (match)
    {
        memcpy(out, lua_touserdata(state, index), sizeof(*out));
    }
    return match;
}

static void push_quantity(lua_State *state, litryn_quantity value)
{
    if (value.kind == LITRYN_QUANTITY_SCALAR)
    {
        /* Dimensionless results are Lua numbers: `a / b == 0.5` compares as Lua
         * does, where an exact object would silently never equal a number. */
        const litryn_quantity_rational r = value.as.scalar;
        const double magnitude = (double)r.numerator / (double)r.denominator;
        lua_pushnumber(state, r.negative ? -magnitude : magnitude);
        return;
    }
    void *storage = lua_newuserdata(state, sizeof(value));
    memcpy(storage, &value, sizeof(value));
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.quantity");
    (void)lua_setmetatable(state, -2);
}

/* A colour, paint or outline input (LANGUAGE §12 "Inputs"): the calling document's name for it,
 * as written, so a library's Lua that passes it on never qualifies it as its own; or an RGB
 * colour, written out. */
typedef struct named_value
{
    litryn_command_type type;
    litryn_u32 rgb;
    size_t length; /* 0: the RGB colour `rgb`. */
    char name[];   /* Its `length` bytes, however many. */
} named_value;

/* The input at `index`, alive while it is reachable; NULL for any other value. */
static const named_value *named_at(lua_State *state, int index)
{
    if (lua_type(state, index) != LUA_TUSERDATA || lua_objlen(state, index) < sizeof(named_value) ||
        !lua_getmetatable(state, index))
    {
        return NULL;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.named");
    const bool match = lua_rawequal(state, -1, -2) != 0;
    lua_pop(state, 2);
    return match ? lua_touserdata(state, index) : NULL;
}

/* frexp/ldexp inspect the actual binary64 value without endian assumptions,
 * rounding to decimal, out-of-range casts or shifting by the word width. */
/* A plain Lua number meeting a quantity is first the nearest decimal with nine fractional digits,
 * so `(180 - 10) / 3 * mm` is the same length wherever binary64 arithmetic produced it. Exact
 * integer arithmetic on the binary64 mantissa and exponent, independent of locale and rounding
 * mode; a tie goes to the even last digit (2^-10 = 0.0009765625 becomes 0.000976562). */
static void multiply_wide(litryn_u64 a, litryn_u64 b, litryn_u64 *high, litryn_u64 *low)
{
    const litryn_u64 a0 = a & 0xffffffffu, a1 = a >> 32, b0 = b & 0xffffffffu, b1 = b >> 32;
    const litryn_u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const litryn_u64 middle = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    *low = (p00 & 0xffffffffu) | (middle << 32);
    *high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
}

/* round(high:low / 2^shift), ties to even; the quotient fits 64 bits by the caller's bounds. */
static litryn_u64 shift_rounded(litryn_u64 high, litryn_u64 low, unsigned shift)
{
    if (shift >= 128)
    {
        return 0; /* Below one half: high:low < 2^84 here. */
    }
    litryn_u64 quotient, remainder_high, remainder_low, half_high, half_low;
    if (shift == 0)
    {
        return low;
    }
    if (shift < 64)
    {
        quotient = (low >> shift) | (high << (64 - shift));
        remainder_high = 0;
        remainder_low = low & ((UINT64_C(1) << shift) - 1);
        half_high = 0;
        half_low = UINT64_C(1) << (shift - 1);
    }
    else
    {
        quotient = shift == 64 ? high : high >> (shift - 64);
        remainder_high = shift == 64 ? 0 : high & ((UINT64_C(1) << (shift - 64)) - 1);
        remainder_low = low;
        half_high = shift == 64 ? 0 : UINT64_C(1) << (shift - 65);
        half_low = shift == 64 ? UINT64_C(1) << 63 : 0;
    }
    const int order = remainder_high != half_high ? (remainder_high > half_high ? 1 : -1)
                      : remainder_low != half_low ? (remainder_low > half_low ? 1 : -1)
                                                  : 0;
    return quotient + (order > 0 || (order == 0 && (quotient & 1)) ? 1u : 0u);
}

static litryn_quantity_outcome number_decimal(double number, litryn_quantity *out)
{
    if (!isfinite(number))
    {
        return LITRYN_QUANTITY_INVALID_VALUE;
    }
    int exponent = 0;
    const litryn_u64 mantissa = (litryn_u64)ldexp(frexp(fabs(number), &exponent), 53);
    exponent -= 53; /* |number| = mantissa * 2^exponent, mantissa < 2^53. */
    litryn_u64 whole = 0, fraction = 0;
    if (mantissa == 0)
    {
        /* Zero of either sign. */
    }
    else if (exponent >= 0)
    {
        if (exponent > 11 || mantissa > (UINT64_MAX >> exponent))
        {
            return LITRYN_QUANTITY_OVERFLOW;
        }
        whole = mantissa << exponent;
    }
    else
    {
        const unsigned shift = (unsigned)-exponent;
        whole = shift < 64 ? mantissa >> shift : 0;
        const litryn_u64 rest = shift < 64 ? mantissa & ((UINT64_C(1) << shift) - 1) : mantissa;
        litryn_u64 high, low;
        multiply_wide(rest, 1000000000u, &high, &low);
        fraction = shift_rounded(high, low, shift);
        if (fraction == 1000000000u)
        {
            fraction = 0;
            ++whole; /* Below 2^53, so no overflow. */
        }
    }
    litryn_quantity_outcome outcome;
    litryn_quantity left, right;
    (void)litryn_quantity_scalar(whole, 1, false, &outcome, &left);
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        (void)litryn_quantity_scalar(fraction, 1000000000u, false, &outcome, &right);
    }
    if (outcome == LITRYN_QUANTITY_EVALUATED &&
        litryn_quantity_binary(left, right, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, out) !=
            LITRYN_OK)
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    if (outcome == LITRYN_QUANTITY_EVALUATED && signbit(number) && (whole != 0 || fraction != 0) &&
        litryn_quantity_negate(*out, out) != LITRYN_OK)
    {
        return LITRYN_QUANTITY_OVERFLOW;
    }
    return outcome;
}

static litryn_quantity operand(lua_State *state, int index)
{
    litryn_quantity value = {0};
    if (quantity_at(state, index, &value))
    {
        return value;
    }
    if (lua_type(state, index) != LUA_TNUMBER)
    {
        (void)native_error(state, LITRYN_QUANTITY_TYPE_ERROR);
        return value;
    }
    const litryn_quantity_outcome outcome = number_decimal(lua_tonumber(state, index), &value);
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        (void)native_error(state, outcome);
    }
    return value;
}

static int content_error(lua_State *state, litryn_content_outcome outcome)
{
    evaluation *e = environment(state);
    e->native_failure = true;
    e->result->view.outcome = LITRYN_LUAJIT_CONTENT_ERROR;
    e->result->view.content_outcome = outcome;
    if (outcome == LITRYN_CONTENT_INVALID_INPUT || outcome == LITRYN_CONTENT_UNSUPPORTED_PROPERTY)
    {
        diagnose_call(e, state, "was given something it does not take");
    }
    else if (outcome == LITRYN_CONTENT_INVALID_TEXT)
    {
        diagnose_call(e, state, "was given text that is not UTF-8");
    }
    lua_pushnil(state);
    return lua_error(state);
}

static void content_status(lua_State *state, litryn_result status, litryn_content_outcome outcome)
{
    evaluation *e = environment(state);
    if (status != LITRYN_OK)
    {
        e->status = status;
        lua_pushnil(state);
        (void)lua_error(state);
    }
    if (outcome != LITRYN_CONTENT_BUILT)
    {
        (void)content_error(state, outcome);
    }
}

static void begin_native(lua_State *state, litryn_luajit_operation op)
{
    evaluation *e = environment(state);
    litryn_luajit_view *v = &e->result->view;
    if (e->status != LITRYN_OK)
    {
        lua_pushnil(state);
        (void)lua_error(state);
    }
    v->operation = op;
    if (v->work.native_operations == e->request->limits.native_operations)
    {
        e->native_failure = true;
        v->outcome = LITRYN_LUAJIT_NATIVE_LIMIT;
        lua_pushnil(state);
        (void)lua_error(state);
    }
    ++v->work.native_operations;
}

static void ensure_builder(lua_State *state)
{
    evaluation *e = environment(state);
    if (e->builder == NULL)
    {
        const litryn_luajit_view *v = &e->result->view;
        litryn_content_generator generator = {.lua = true,
                                              .source_id = v->source_id,
                                              .revision = v->revision,
                                              .source_length = v->source_length,
                                              .site = v->site,
                                              .whole = v->whole,
                                              .payload = v->payload};
        if (e->command && e->command->call.source)
        {
            generator.library_call = true;
            generator.call_source_id = e->command->call.source_id;
            generator.call_revision = e->command->call.revision;
            generator.call_source_length = e->command->call.source_length;
        }
        litryn_result status = litryn_content_builder_create(
            e->result->allocator, e->request->limits.content, generator, &e->builder);
        if (status == LITRYN_ERROR_LIMIT)
        {
            (void)content_error(state, LITRYN_CONTENT_STORAGE_LIMIT);
        }
        content_status(state, status, LITRYN_CONTENT_BUILT);
    }
}

static bool visual_content(lua_State *state, int index, bool build, litryn_content_handle *out);

/* Content at `index`: a Content value, or a string, which is plain text exactly as doc.text makes
 * it (LANGUAGE §9: `doc.heading{level = 2, body = "Method"}`), or a visual, which stands in its
 * text as the same visual written there does (§5). */
static bool content_at(lua_State *state, int index, litryn_content_handle *out)
{
    if (visual_content(state, index, true, out))
    {
        return true;
    }
    if (lua_type(state, index) == LUA_TSTRING)
    {
        ensure_builder(state);
        size_t length = 0;
        const char *bytes = lua_tolstring(state, index, &length);
        litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
        const litryn_result status = litryn_content_text(
            environment(state)->builder, (const unsigned char *)bytes, length, &outcome, out);
        content_status(state, status, outcome);
        return true;
    }
    if (lua_type(state, index) != LUA_TUSERDATA || lua_objlen(state, index) != sizeof(*out) ||
        !lua_getmetatable(state, index))
    {
        return false;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.content");
    const bool match = lua_rawequal(state, -1, -2) != 0;
    lua_pop(state, 2);
    if (!match)
    {
        return false;
    }
    litryn_content_handle handle;
    memcpy(&handle, lua_touserdata(state, index), sizeof(handle));
    if (!litryn_content_builder_has(environment(state)->builder, handle))
    {
        return false;
    }
    *out = handle;
    return true;
}

static void push_content(lua_State *state, litryn_content_handle handle)
{
    void *storage = lua_newuserdata(state, sizeof(handle));
    memcpy(storage, &handle, sizeof(handle));
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.content");
    (void)lua_setmetatable(state, -2);
}

static void table_visit(lua_State *state)
{
    evaluation *e = environment(state);
    if (e->result->view.work.table_entries == e->request->limits.table_entries)
    {
        (void)content_error(state, LITRYN_CONTENT_TABLE_LIMIT);
    }
    ++e->result->view.work.table_entries;
}

static bool plain_table_at(lua_State *state, int index)
{
    if (lua_type(state, index) != LUA_TTABLE)
    {
        return false;
    }
    if (lua_getmetatable(state, index))
    {
        lua_pop(state, 1);
        return false;
    }
    return true;
}

static bool plain_table(lua_State *state)
{
    return plain_table_at(state, 1);
}

/* A dense ordinary sequence of native Content at index, in VM-owned scratch that survives GC and
 * longjmp; never an unowned callback allocation. Leaves the scratch on the stack. */
static litryn_content_handle *dense_content(lua_State *state, int index, size_t *out_count)
{
    evaluation *e = environment(state);
    size_t count = 0;
    size_t maximum = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        table_visit(state);
        if (lua_type(state, -2) != LUA_TNUMBER)
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        const double key = lua_tonumber(state, -2);
        if (!isfinite(key) || key < 1 || key > INT_MAX || trunc(key) != key)
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        /* Validates only: a string or a visual becomes its node once, in the pass below. */
        litryn_content_handle child;
        if (lua_type(state, -1) != LUA_TSTRING && !visual_content(state, -1, false, &child) &&
            !content_at(state, -1, &child))
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        if (count == e->request->limits.content.edges)
        {
            (void)content_error(state, LITRYN_CONTENT_EDGE_LIMIT);
        }
        ++count;
        if ((size_t)key > maximum)
        {
            maximum = (size_t)key;
        }
        lua_pop(state, 1);
    }
    if (maximum != count)
    {
        (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    if (count > SIZE_MAX / sizeof(litryn_content_handle))
    {
        (void)content_error(state, LITRYN_CONTENT_EDGE_LIMIT);
    }
    litryn_content_handle *children = lua_newuserdata(state, count * sizeof(*children) + 1);
    for (size_t i = 0; i < count; ++i)
    {
        table_visit(state);
        lua_rawgeti(state, index, (int)(i + 1));
        if (!content_at(state, -1, &children[i]))
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        lua_pop(state, 1);
    }
    *out_count = count;
    return children;
}

/* Lua has no Symbol type, so a String names one here, by the same rules. A library's Lua names
 * its own labels and artworks; the qualifier its document chose applies so it never spells it. */
static bool key_is(const char *key, size_t length, const char *name)
{
    return length == strlen(name) && !memcmp(key, name, length);
}

/* An option name at a constructor, read from the key at -2: hyphens are written as underscores
 * (LANGUAGE §9), so `font_size` is the `font-size` option and `font-size` is refused. */
static const char *option_key(lua_State *state, char out[LITRYN_CONTENT_SETTING_KEY_BYTES],
                              size_t *length)
{
    const char *key = lua_tolstring(state, -2, length);
    if (*length >= LITRYN_CONTENT_SETTING_KEY_BYTES)
    {
        (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
    }
    for (size_t i = 0; i < *length; ++i)
    {
        if (key[i] == '-')
        {
            static const char message[] = "write an option name with underscores, as font_size";
            diagnose(environment(state), message, sizeof(message) - 1);
            (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        out[i] = key[i] == '_' ? '-' : key[i];
    }
    out[*length] = '\0';
    return out;
}

/* The value on top, popped and kept reachable for the rest of the evaluation in the registry's
 * `litryn.anchored` at `slot`, or at a new slot when `slot` is 0: that slot. */
static int anchor(lua_State *state, int slot)
{
    evaluation *e = environment(state);
    if (!slot)
    {
        if (e->anchors == INT_MAX)
        {
            (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        slot = ++e->anchors;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.anchored");
    lua_insert(state, -2);
    lua_rawseti(state, -2, slot);
    lua_pop(state, 1);
    return slot;
}

/* A library's own name as its document reads it, `qualifier.name`, however long, its bytes kept
 * for the rest of the evaluation, once for every use of the same name: *length becomes its
 * length. */
static const unsigned char *qualified_name(lua_State *state, const unsigned char *name,
                                           size_t *length)
{
    lua_pushstring(state, environment(state)->request->style_qualifier);
    lua_pushliteral(state, ".");
    lua_pushlstring(state, (const char *)name, *length);
    lua_concat(state, 3);
    const unsigned char *bytes = (const unsigned char *)lua_tolstring(state, -1, length);
    /* Kept as a key of the anchors: a name used again is the same string and takes no slot. */
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.anchored");
    lua_insert(state, -2);
    lua_pushboolean(state, 1);
    lua_rawset(state, -3);
    lua_pop(state, 1);
    return bytes;
}

/* A constructor's settings, however many: up to 8 in place, as most calls have, and past them in
 * VM-owned scratch that survives GC and longjmp, one userdata, anchored, replaced by one twice its
 * size when full. Zero-initialized, it is empty; it stays where it was made, which `settings` may
 * point into. */
typedef struct setting_list
{
    litryn_content_setting *settings;
    size_t count, capacity;
    int slot; /* 0 until it takes its scratch. */
    litryn_content_setting small[8];
} setting_list;

/* Lets its scratch go. */
static void settings_close(lua_State *state, const setting_list *list)
{
    if (list->slot)
    {
        lua_pushnil(state);
        (void)anchor(state, list->slot);
    }
}

/* A new setting at its end, zeroed, its key the `length` bytes at `key`. */
static litryn_content_setting *settings_add(lua_State *state, setting_list *list, const char *key,
                                            size_t length)
{
    if (length >= LITRYN_CONTENT_SETTING_KEY_BYTES)
    {
        (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
    }
    if (!list->capacity)
    {
        list->settings = list->small;
        list->capacity = sizeof(list->small) / sizeof(*list->small);
    }
    if (list->count == list->capacity)
    {
        if (list->capacity > SIZE_MAX / 2 / sizeof(*list->settings))
        {
            (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        const size_t capacity = 2 * list->capacity;
        litryn_content_setting *grown = lua_newuserdata(state, capacity * sizeof(*grown));
        if (list->count)
        {
            memcpy(grown, list->settings, list->count * sizeof(*grown));
        }
        list->slot = anchor(state, list->slot);
        list->settings = grown;
        list->capacity = capacity;
    }
    litryn_content_setting *s = &list->settings[list->count++];
    *s = (litryn_content_setting){0};
    memcpy(s->key, key, length);
    return s;
}

/* Whether a String at option `key` names a value of the library whose Lua this is: a paint's or a
 * line's option (`stroke`, `stroke.top`, `fill`, ...) reads its own names (LANGUAGE §12
 * "Names"), and no other option's word is one, so `vertical_align = 'top'` stays a word. */
static bool library_value(const evaluation *e, const char *key, const unsigned char *text,
                          size_t length)
{
    static const char *const paints[] = {"fill",      "stroke",   "color", "paint",
                                         "underline", "overline", "strike"};
    const size_t head = strcspn(key, ".");
    bool paint = false;
    for (size_t k = 0; k < sizeof(paints) / sizeof(*paints); ++k)
    {
        paint |= strlen(paints[k]) == head && !memcmp(paints[k], key, head);
    }
    for (size_t t = 0; paint && e->request->style_qualifier && t < 2; ++t)
    {
        for (size_t i = 0; i < e->request->library_values[t].count; ++i)
        {
            const char *id = library_name(e->request->library_values[t].first,
                                          e->request->library_values[t].stride, i);
            if (strlen(id) == length && !memcmp(id, text, length))
            {
                return true;
            }
        }
    }
    return false;
}

/* A colour, paint or outline input given as an option: its name as the document wrote it, never
 * qualified, or its RGB colour. */
static bool named_setting(lua_State *state, int index, litryn_content_setting *out)
{
    const named_value *v = named_at(state, index);
    if (!v)
    {
        return false;
    }
    if (v->length == 0)
    {
        out->kind = LITRYN_CONTENT_SETTING_COLOR;
        out->color = v->rgb;
        return true;
    }
    out->kind = LITRYN_CONTENT_SETTING_SYMBOL;
    out->text = (const unsigned char *)v->name;
    out->text_length = v->length;
    return true;
}

static void setting_value(lua_State *state, int index, const char *key, litryn_content_setting *out,
                          bool qualified)
{
    evaluation *e = environment(state);
    const int type = lua_type(state, index);
    if (type == LUA_TBOOLEAN)
    {
        out->kind = LITRYN_CONTENT_SETTING_BOOLEAN;
        out->boolean = lua_toboolean(state, index) != 0;
    }
    else if (type == LUA_TSTRING)
    {
        /* Lua has no Symbol: a link's `target` with a colon is an address (every address has a
         * scheme, and an id holds no colon), otherwise an id; a `numbering` with a brace is a
         * format, otherwise a style's name. */
        const char *bytes = lua_tostring(state, index);
        const bool text = (!strcmp(key, "target") && strchr(bytes, ':')) ||
                          (!strcmp(key, "numbering") && strchr(bytes, '{'));
        out->kind = text ? LITRYN_CONTENT_SETTING_STRING : LITRYN_CONTENT_SETTING_SYMBOL;
        out->text = (const unsigned char *)lua_tolstring(state, index, &out->text_length);
        const char *qualifier = e->request->style_qualifier;
        if (qualifier && !text && qualified &&
            (!strcmp(key, "id") || !strcmp(key, "target") || !strcmp(key, "style") ||
             library_value(e, key, out->text, out->text_length)))
        {
            out->text = qualified_name(state, out->text, &out->text_length);
        }
    }
    else if (quantity_at(state, index, &out->quantity))
    {
        out->kind = LITRYN_CONTENT_SETTING_QUANTITY;
    }
    else if (named_setting(state, index, out))
    {
    }
    else if (type == LUA_TNUMBER)
    {
        /* A Lua number is the nearest nine-digit decimal, as where it meets a quantity. */
        if (number_decimal(lua_tonumber(state, index), &out->quantity) != LITRYN_QUANTITY_EVALUATED)
        {
            (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        out->kind = LITRYN_CONTENT_SETTING_QUANTITY;
    }
    else
    {
        (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
    }
}

/* doc.heading/list/item/link/ref/caption: one table with the fields the source form has. Content
 * is `body`, a list's its items. */
static int native_call(lua_State *state, litryn_luajit_operation op)
{
    evaluation *e = environment(state);
    static const litryn_content_kind kinds[] = {
        LITRYN_CONTENT_HEADING, LITRYN_CONTENT_LIST,   LITRYN_CONTENT_ITEM,   LITRYN_CONTENT_LINK,
        LITRYN_CONTENT_REF,     LITRYN_CONTENT_FIGURE, LITRYN_CONTENT_CAPTION};
    const litryn_content_kind kind =
        kinds[op == LITRYN_LUAJIT_OP_HEADING ? 0 : (int)op - (int)LITRYN_LUAJIT_OP_LIST + 1];
    setting_list settings = {0};
    litryn_content_handle single = {0};
    const litryn_content_handle *children = &single;
    size_t child_count = 0;
    if (!plain_table(state))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    lua_pushnil(state);
    while (lua_next(state, 1))
    {
        table_visit(state);
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t length = 0;
        char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
        const char *key = option_key(state, spelled, &length);
        const bool body = kind != LITRYN_CONTENT_LIST && kind != LITRYN_CONTENT_REF &&
                          key_is(key, length, "body");
        /* A list's body is its items, a dense sequence of `doc.item` values (LANGUAGE §9). */
        if (body)
        {
            if (child_count || !content_at(state, -1, &single))
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            child_count = 1;
        }
        else if (kind == LITRYN_CONTENT_LIST && key_is(key, length, "body"))
        {
            if (!plain_table_at(state, -1))
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            children = dense_content(state, lua_gettop(state), &child_count);
            /* Anchors the scratch for the rest of this call, below the iteration's key. */
            lua_insert(state, 2);
        }
        else
        {
            litryn_content_setting *s = settings_add(state, &settings, key, length);
            setting_value(state, lua_gettop(state), s->key, s, true);
        }
        lua_pop(state, 1);
    }
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_content_handle result = {0};
    const litryn_result status =
        litryn_content_native(e->builder, kind, children, child_count, settings.settings,
                              settings.count, &outcome, &result);
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* A table column's `fr` share, `doc.fr(n)` (LANGUAGE §9): its own type, never a quantity,
 * so it joins no arithmetic; a positive scalar, the nearest nine-digit decimal of n. */
static bool fr_at(lua_State *state, int index, litryn_quantity_rational *out)
{
    if (lua_type(state, index) != LUA_TUSERDATA || lua_objlen(state, index) != sizeof(*out) ||
        !lua_getmetatable(state, index))
    {
        return false;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.fr");
    const bool match = lua_rawequal(state, -1, -2) != 0;
    lua_pop(state, 2);
    if (match)
    {
        memcpy(out, lua_touserdata(state, index), sizeof(*out));
    }
    return match;
}

static int fr_call(lua_State *state)
{
    begin_native(state, LITRYN_LUAJIT_OP_FR);
    litryn_quantity q;
    if (lua_gettop(state) != 1 || lua_type(state, 1) != LUA_TNUMBER)
    {
        return native_error(state, LITRYN_QUANTITY_TYPE_ERROR);
    }
    if (number_decimal(lua_tonumber(state, 1), &q) != LITRYN_QUANTITY_EVALUATED ||
        q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative || !q.as.scalar.numerator)
    {
        return native_error(state, LITRYN_QUANTITY_INVALID_VALUE);
    }
    void *storage = lua_newuserdata(state, sizeof(q.as.scalar));
    memcpy(storage, &q.as.scalar, sizeof(q.as.scalar));
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.fr");
    (void)lua_setmetatable(state, -2);
    environment(state)->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* A colour as source's `(r:, g:, b:)` record writes it: `{r = , g = , b = }` at `index`, each
 * channel a whole number from 0 to 255; its 0xRRGGBB, or false. doc.format's `color` and a
 * table's paints read it alike. */
static bool rgb_record(lua_State *state, int index, litryn_u32 *out)
{
    if (lua_type(state, index) != LUA_TTABLE)
    {
        return false;
    }
    static const char *const channels[] = {"r", "g", "b"};
    litryn_u32 rgb = 0;
    for (int channel = 0; channel < 3; ++channel)
    {
        lua_getfield(state, index, channels[channel]);
        const lua_Number n = lua_tonumber(state, -1);
        const bool whole = lua_type(state, -1) == LUA_TNUMBER && n >= 0 && n <= 255 &&
                           n == (lua_Number)(litryn_u32)n;
        lua_pop(state, 1);
        if (!whole)
        {
            return false;
        }
        rgb |= (litryn_u32)n << (16 - channel * 8);
    }
    *out = rgb;
    return true;
}

/* Whether the plain table at `index` is a colour record: exactly the keys r, g and b. */
static bool rgb_keys(lua_State *state, int index)
{
    size_t entries = 0;
    bool channels = true;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        table_visit(state);
        ++entries;
        size_t length = 0;
        const char *key =
            lua_type(state, -2) == LUA_TSTRING ? lua_tolstring(state, -2, &length) : NULL;
        channels &= key && length == 1 && (*key == 'r' || *key == 'g' || *key == 'b');
        lua_pop(state, 1);
    }
    return channels && entries == 3;
}

/* One option of doc.table/row/cell at `index`, flat (LANGUAGE §8, §9): a Lua table is a
 * record, string keys with underscores for hyphens (`stroke = {top = 'ink', bottom = {paint =
 * 'ink', width = 0.5 * pt}}`), or a list, 1 to n (`column_widths = {16 * mm, doc.fr(1)}`), each
 * of its values its own dotted key. A string names something, except a `numbering` with a brace,
 * a format; a Lua number is the nearest nine-digit decimal; `doc.fr(n)` a share. */
static void table_setting(lua_State *state, int index, const char *path, setting_list *settings)
{
    evaluation *e = environment(state);
    if (lua_type(state, index) == LUA_TTABLE)
    {
        if (!plain_table_at(state, index))
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        if (rgb_keys(state, index))
        {
            /* A colour (LANGUAGE §9): one value, wherever a paint stands. */
            litryn_content_setting *s = settings_add(state, settings, path, strlen(path));
            s->kind = LITRYN_CONTENT_SETTING_COLOR;
            if (!rgb_record(state, index, &s->color))
            {
                (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
            return;
        }
        size_t entries = 0, numbered = 0, maximum = 0;
        lua_pushnil(state);
        while (lua_next(state, index))
        {
            table_visit(state);
            ++entries;
            if (lua_type(state, -2) == LUA_TNUMBER)
            {
                const double key = lua_tonumber(state, -2);
                if (!isfinite(key) || key < 1 || key > INT_MAX || trunc(key) != key)
                {
                    (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                ++numbered;
                maximum = (size_t)key > maximum ? (size_t)key : maximum;
            }
            else if (lua_type(state, -2) != LUA_TSTRING)
            {
                (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            lua_pop(state, 1);
        }
        /* A list is dense and a record names its parts; an empty table is neither. */
        if (!entries || (numbered && (numbered != entries || maximum != entries)))
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        lua_pushnil(state);
        while (lua_next(state, index))
        {
            char part[LITRYN_CONTENT_SETTING_KEY_BYTES];
            size_t length = 0;
            if (numbered)
            {
                length = (size_t)snprintf(part, sizeof(part), "%d", (int)lua_tonumber(state, -2));
            }
            else
            {
                (void)option_key(state, part, &length);
            }
            char nested[LITRYN_CONTENT_SETTING_KEY_BYTES];
            const size_t used = strlen(path);
            if (used + 1 + length >= sizeof(nested))
            {
                (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
            }
            memcpy(nested, path, used);
            nested[used] = '.';
            memcpy(nested + used + 1, part, length + 1);
            table_setting(state, lua_gettop(state), nested, settings);
            lua_pop(state, 1);
        }
        return;
    }
    litryn_content_setting *s = settings_add(state, settings, path, strlen(path));
    litryn_quantity_rational share;
    if (fr_at(state, index, &share))
    {
        s->kind = LITRYN_CONTENT_SETTING_FR;
        s->quantity = (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = share};
    }
    else if (named_setting(state, index, s))
    {
    }
    else if (lua_type(state, index) == LUA_TSTRING)
    {
        s->text = (const unsigned char *)lua_tolstring(state, index, &s->text_length);
        s->kind = !strcmp(path, "numbering") && memchr(s->text, '{', s->text_length)
                      ? LITRYN_CONTENT_SETTING_STRING
                      : LITRYN_CONTENT_SETTING_SYMBOL;
        /* A library's Lua names its own table, styles and ids; its document's qualifier
         * applies, as for `id` elsewhere. */
        const char *qualifier = e->request->style_qualifier;
        if (qualifier &&
            (!strcmp(path, "id") || !strcmp(path, "style") || !strcmp(path, "header-style") ||
             library_value(e, path, s->text, s->text_length)))
        {
            s->text = qualified_name(state, s->text, &s->text_length);
        }
    }
    else
    {
        setting_value(state, index, s->key, s, false);
    }
}

/* doc.table{rows…}, doc.row{cells…}, doc.cell{…} (LANGUAGE §8, §9): the options their source
 * forms take, by name, and `body`: a table's rows and at most one caption, first or last, in a
 * list; a row's cells in a list, each a doc.cell or a bare cell's text; a cell's Content. */
static int table_call(lua_State *state, litryn_luajit_operation op)
{
    evaluation *e = environment(state);
    const litryn_content_kind kind = op == LITRYN_LUAJIT_OP_TABLE ? LITRYN_CONTENT_TABLE
                                     : op == LITRYN_LUAJIT_OP_ROW ? LITRYN_CONTENT_ROW
                                                                  : LITRYN_CONTENT_CELL;
    if (!plain_table(state))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    setting_list settings = {0};
    litryn_content_handle single = {0};
    const litryn_content_handle *children = &single;
    size_t child_count = 0;
    bool body = false;
    lua_pushnil(state);
    while (lua_next(state, 1))
    {
        table_visit(state);
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t length = 0;
        char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
        const char *key = option_key(state, spelled, &length);
        if (key_is(key, length, "body"))
        {
            body = true;
            if (kind == LITRYN_CONTENT_CELL)
            {
                if (!content_at(state, -1, &single))
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                child_count = 1;
            }
            else
            {
                if (!plain_table_at(state, -1))
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                children = dense_content(state, lua_gettop(state), &child_count);
                lua_insert(state, 2); /* Anchored below the iteration's key for this call. */
            }
        }
        else
        {
            table_setting(state, lua_gettop(state), key, &settings);
        }
        lua_pop(state, 1);
    }
    if (!body)
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_content_handle result = {0};
    const litryn_result status =
        litryn_content_native(e->builder, kind, children, child_count, settings.settings,
                              settings.count, &outcome, &result);
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* `composition = {composer = 'line', glyph_scaling = {max = doc.percent(102)}}`, flattened
 * to dotted keys for the same schema as a source record, which refuses an unknown field. */
static void composition_settings(lua_State *state, int index, const char *prefix,
                                 setting_list *settings)
{
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        table_visit(state);
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t length = 0;
        char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
        const char *key = option_key(state, spelled, &length);
        if (strlen(prefix) + 1 + length >= LITRYN_CONTENT_SETTING_KEY_BYTES)
        {
            (void)content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
        }
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES];
        (void)snprintf(path, sizeof(path), "%s.%.*s", prefix, (int)length, key);
        if (lua_type(state, -1) == LUA_TTABLE)
        {
            if (!plain_table_at(state, -1))
            {
                (void)content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            /* A range's parts, each its own path: `word-spacing.max`. */
            composition_settings(state, lua_gettop(state), path, settings);
        }
        else
        {
            litryn_content_setting *s = settings_add(state, settings, path, strlen(path));
            setting_value(state, lua_gettop(state), s->key, s, false);
        }
        lua_pop(state, 1);
    }
}

/* An OpenType property, `tracking`, `math_font` or `strike` of doc.format (LANGUAGE §6) at
 * `index`, as source spells each: a word (`caps = 'small'`, `kerning = 'none'`), a Boolean, a
 * list of set numbers 1 to 20 (`stylistic_sets = {1, 3}`, `{}` none), an em length from -0.1em to
 * 1em (`tracking = 0.05 * em`), a family name, `overprint`'s word (`overprint = 'fill'`), a
 * character transform's quantity. `strike` is a Boolean (text_stroke_at reads
 * `text_stroke`). */
static bool more_property(lua_State *state, int index, litryn_content_property *p)
{
    switch (p->kind)
    {
        case LITRYN_PRESENTATION_CAPS:
        case LITRYN_PRESENTATION_FIGURES:
        case LITRYN_PRESENTATION_FIGURE_SPACING:
        case LITRYN_PRESENTATION_KERNING:
        {
            size_t length = 0;
            const char *word =
                lua_type(state, index) == LUA_TSTRING ? lua_tolstring(state, index, &length) : NULL;
            return word && litryn_presentation_choice(p->kind, (const unsigned char *)word, length,
                                                      &p->as.choice);
        }
        case LITRYN_PRESENTATION_STYLISTIC_SETS:
        {
            if (!plain_table_at(state, index))
            {
                return false;
            }
            p->as.choice = 0;
            size_t entries = 0;
            lua_pushnil(state);
            while (lua_next(state, index))
            {
                table_visit(state);
                ++entries;
                const lua_Number n = lua_tonumber(state, -1);
                const bool set = lua_type(state, -1) == LUA_TNUMBER && n >= 1 && n <= 20 &&
                                 n == (lua_Number)(unsigned)n;
                lua_pop(state, 1);
                if (!set)
                {
                    lua_pop(state, 1);
                    return false;
                }
                p->as.choice |= 1u << ((unsigned)n - 1);
            }
            /* A list, 1 to n: its length is its entry count. */
            return lua_objlen(state, index) == entries;
        }
        case LITRYN_PRESENTATION_TRACKING:
        {
            if (!quantity_at(state, index, &p->as.size))
            {
                return false;
            }
            const litryn_quantity_rational em = p->as.size.as.length.em;
            return p->as.size.kind == LITRYN_QUANTITY_LENGTH &&
                   p->as.size.as.length.absolute.numerator == 0 &&
                   (em.numerator == 0 || (em.negative ? em.numerator <= UINT64_MAX / 10 &&
                                                            em.numerator * 10 <= em.denominator
                                                      : em.numerator <= em.denominator));
        }
        case LITRYN_PRESENTATION_MATH_FONT:
            if (lua_type(state, index) != LUA_TSTRING)
            {
                return false;
            }
            p->as.text.data =
                (const unsigned char *)lua_tolstring(state, index, &p->as.text.length);
            return true;
        case LITRYN_PRESENTATION_OVERPRINT:
        {
            /* Source's words (LANGUAGE §5), choice 0 to 3 as a library's style reads them. */
            static const char *const words[] = {"none", "fill", "stroke", "both"};
            size_t length = 0;
            const char *word =
                lua_type(state, index) == LUA_TSTRING ? lua_tolstring(state, index, &length) : NULL;
            for (unsigned k = 0; word && k < 4; ++k)
            {
                if (strlen(words[k]) == length && !memcmp(words[k], word, length))
                {
                    p->as.choice = k;
                    return true;
                }
            }
            return false;
        }
        case LITRYN_PRESENTATION_BASELINE_SHIFT:
        case LITRYN_PRESENTATION_HORIZONTAL_SCALE:
        case LITRYN_PRESENTATION_VERTICAL_SCALE:
        case LITRYN_PRESENTATION_SLANT:
        case LITRYN_PRESENTATION_FONT_WIDTH:
            /* A character transform or font width's quantity, as source's
             * (litryn_content_transform_valid). */
            return quantity_at(state, index, &p->as.size) &&
                   litryn_content_transform_valid(p->kind, p->as.size);
        default:
            /* ligatures, discretionary-ligatures, fractions, ordinals, swash, strike. */
            if (lua_type(state, index) != LUA_TBOOLEAN)
            {
                return false;
            }
            p->as.boolean = lua_toboolean(state, index) != 0;
            return true;
    }
}

/* `features = {'zero', '-calt'}` of doc.format at `index`, the stack's top (LANGUAGE §6): a list
 * of tags as source writes them, kept as their canonical list (litryn_presentation_features_sort)
 * in a userdata the VM owns, which stays on the stack below the iteration's key until the call
 * returns, so the bytes live until the content builder copies them. `{}` is none. */
static bool features_at(lua_State *state, int index, litryn_content_property *p)
{
    if (!plain_table_at(state, index))
    {
        return false;
    }
    const size_t entries = lua_objlen(state, index);
    if (entries > SIZE_MAX / LITRYN_PRESENTATION_FEATURE_BYTES)
    {
        return false;
    }
    unsigned char *list =
        lua_newuserdata(state, entries ? entries * LITRYN_PRESENTATION_FEATURE_BYTES : 1);
    lua_insert(state, index - 1); /* Below the key: the key is at index now, the list above it. */
    size_t read = 0;
    lua_pushnil(state);
    while (lua_next(state, index + 1))
    {
        table_visit(state);
        size_t length = 0;
        const char *tag =
            lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &length) : NULL;
        const bool valid =
            tag && read < entries &&
            litryn_presentation_feature((const unsigned char *)tag, length,
                                        list + read * LITRYN_PRESENTATION_FEATURE_BYTES) ==
                LITRYN_PRESENTATION_FEATURE_VALID;
        lua_pop(state, 1);
        if (!valid)
        {
            lua_pop(state, 1);
            return false;
        }
        ++read;
    }
    p->as.text.data = list;
    p->as.text.length = read * LITRYN_PRESENTATION_FEATURE_BYTES;
    /* A list, 1 to n, each tag once. */
    return read == entries && litryn_presentation_features_sort(list, read);
}

/* A `font-family` list as Lua gives it, `{'Source Serif 4', 'Noto Sans Thai'}`: kept as
 * typography keeps one (LITRYN_FONT_FAMILY_SEPARATOR), in the list's order. */
static bool families_at(lua_State *state, int index, litryn_content_property *p)
{
    if (!plain_table_at(state, index))
    {
        return false;
    }
    const size_t entries = lua_objlen(state, index);
    size_t bytes = entries;
    size_t keys = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        table_visit(state);
        size_t length = 0;
        if (lua_type(state, -1) != LUA_TSTRING)
        {
            lua_pop(state, 2);
            return false;
        }
        (void)lua_tolstring(state, -1, &length);
        bytes += length;
        ++keys;
        lua_pop(state, 1);
    }
    if (!entries || keys != entries)
    {
        return false;
    }
    unsigned char *list = lua_newuserdata(state, bytes);
    lua_insert(state, index - 1); /* Below the key: the key is at index now, the list above it. */
    size_t at = 0;
    for (size_t i = 1; i <= entries; ++i)
    {
        lua_rawgeti(state, index + 1, (int)i);
        size_t length = 0;
        const char *name = lua_tolstring(state, -1, &length);
        if (i > 1)
        {
            list[at++] = LITRYN_FONT_FAMILY_SEPARATOR;
        }
        memcpy(list + at, name, length);
        at += length;
        lua_pop(state, 1);
    }
    p->as.text.data = list;
    p->as.text.length = at;
    return litryn_presentation_family_list(list, at, NULL);
}

/* A name for a text stroke's paint or line (text_stroke_at): a library's own value qualified as its
 * ids are; the bytes borrowed from the VM otherwise. */
static bool stroke_name(lua_State *state, const unsigned char *text, size_t length,
                        litryn_content_property *p)
{
    p->named = true;
    p->as.text.data = text;
    p->as.text.length = length;
    if (library_value(environment(state), "paint", text, length))
    {
        p->as.text.data = qualified_name(state, text, &p->as.text.length);
    }
    return true;
}

/* A text stroke's paint at `index`: a colour's name, a colour input or an RGB record. */
static bool stroke_paint(lua_State *state, int index, litryn_content_property *p)
{
    const named_value *named = named_at(state, index);
    if (lua_type(state, index) == LUA_TSTRING)
    {
        size_t length = 0;
        const char *text = lua_tolstring(state, index, &length);
        return stroke_name(state, (const unsigned char *)text, length, p);
    }
    if (named)
    {
        /* The document's own name, never qualified, or its RGB colour; an outline is no paint. */
        if (named->type == LITRYN_COMMAND_GEOMETRY)
        {
            return false;
        }
        p->named = named->length != 0;
        p->as.text.data = (const unsigned char *)named->name;
        p->as.text.length = named->length;
        p->stroke.color = UINT32_C(0x1000000) | named->rgb;
        return true;
    }
    litryn_u32 rgb = 0;
    if (!plain_table_at(state, index) || !rgb_keys(state, index) || !rgb_record(state, index, &rgb))
    {
        return false;
    }
    p->stroke.color = UINT32_C(0x1000000) | rgb;
    return true;
}

/* `text_stroke` of doc.format (LANGUAGE §5, §9), what source's `text-stroke:` takes: 'none';
 * a colour's or a `\\let` line's name (a library's own qualified); a colour input or an RGB
 * record, its paint; or a line record of `paint` (one of those), `width` (a positive absolute
 * length) and `join` ('miter', 'round' or 'bevel'), each part merging as source's does. */
static bool text_stroke_at(lua_State *state, int index, litryn_content_property *p)
{
    if (lua_type(state, index) == LUA_TSTRING)
    {
        size_t length = 0;
        const char *text = lua_tolstring(state, index, &length);
        if (length == 4 && !memcmp(text, "none", 4))
        {
            return true; /* No part and no name: none, over any stroke the text inherits. */
        }
        return stroke_name(state, (const unsigned char *)text, length, p);
    }
    if (lua_type(state, index) != LUA_TTABLE ||
        (plain_table_at(state, index) && rgb_keys(state, index)))
    {
        if (!stroke_paint(state, index, p))
        {
            return false;
        }
        p->stroke.written = p->named ? 0 : LITRYN_CONTENT_STROKE_PAINT;
        return true;
    }
    if (!plain_table_at(state, index))
    {
        return false;
    }
    static const char *const parts[] = {"paint", "width", "join"};
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        table_visit(state);
        size_t length = 0;
        const char *key =
            lua_type(state, -2) == LUA_TSTRING ? lua_tolstring(state, -2, &length) : NULL;
        unsigned part = 3;
        for (unsigned k = 0; key && k < 3; ++k)
        {
            part = strlen(parts[k]) == length && !memcmp(parts[k], key, length) ? k : part;
        }
        bool read = part < 3;
        if (part == 0)
        {
            read = stroke_paint(state, lua_gettop(state), p);
        }
        else if (part == 1)
        {
            litryn_quantity width;
            read = quantity_at(state, -1, &width) && width.kind == LITRYN_QUANTITY_LENGTH &&
                   !width.as.length.em.numerator && width.as.length.absolute.numerator &&
                   !width.as.length.absolute.negative;
            p->stroke.width = read ? width.as.length : p->stroke.width;
        }
        else if (part == 2)
        {
            static const char *const joins[] = {"miter", "round", "bevel"};
            size_t word_length = 0;
            const char *word =
                lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &word_length) : NULL;
            read = false;
            for (unsigned k = 0; word && k < 3; ++k)
            {
                if (strlen(joins[k]) == word_length && !memcmp(joins[k], word, word_length))
                {
                    p->stroke.join = (unsigned char)k;
                    read = true;
                }
            }
        }
        lua_pop(state, 1);
        if (!read)
        {
            lua_pop(state, 1);
            return false;
        }
        p->stroke.written |= 1u << part;
    }
    return p->stroke.written != 0;
}

static int figure_call(lua_State *state);

static int content_call(lua_State *state)
{
    evaluation *e = environment(state);
    const litryn_luajit_operation op =
        (litryn_luajit_operation)lua_tointeger(state, lua_upvalueindex(1));
    begin_native(state, op);
    if (lua_gettop(state) != (op == LITRYN_LUAJIT_OP_PAGE_NUMBER ? 0 : 1))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    if (op >= LITRYN_LUAJIT_OP_TABLE)
    {
        return table_call(state, op);
    }
    if (op == LITRYN_LUAJIT_OP_FIGURE)
    {
        return figure_call(state);
    }
    if (op == LITRYN_LUAJIT_OP_HEADING || op >= LITRYN_LUAJIT_OP_LIST)
    {
        return native_call(state, op);
    }
    litryn_content_handle result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status;
    if (op == LITRYN_LUAJIT_OP_PAGE_NUMBER && !e->request->page_number)
    {
        /* In a text owner's own text: a field, settled where its line is set, as `\\page-number`
         * there is (LANGUAGE §12). */
        status = litryn_content_native(e->builder, LITRYN_CONTENT_PAGE_NUMBER, NULL, 0, NULL, 0,
                                       &outcome, &result);
    }
    else if (op == LITRYN_LUAJIT_OP_PAGE_NUMBER)
    {
        /* The page's label: its number in the page's numbering. */
        e->result->view.page_label = true;
        status = litryn_content_text(e->builder, (const unsigned char *)e->result->page_label,
                                     e->result->page_label_length, &outcome, &result);
    }
    else if (op == LITRYN_LUAJIT_OP_FORWARD)
    {
        litryn_content_handle input;
        if (e->command == NULL || !e->sealed || lua_type(state, 1) != LUA_TUSERDATA ||
            !content_at(state, 1, &input))
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        status = litryn_content_forward(e->builder, input, &outcome, &result);
    }
    else if (op == LITRYN_LUAJIT_OP_TEXT)
    {
        if (lua_type(state, 1) != LUA_TSTRING)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t length = 0;
        const char *bytes = lua_tolstring(state, 1, &length);
        status = litryn_content_text(e->builder, (const unsigned char *)bytes, length, &outcome,
                                     &result);
    }
    else
    {
        if (!plain_table(state))
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        /* `\\underline{…}` and `\\color(value){…}` are `\\format(underline: true)` and
         * `\\format(color: value)` (LANGUAGE "\format"): doc.underline and doc.color. */
        const lua_Integer short_form = lua_tointeger(state, lua_upvalueindex(2));
        lua_rawgeti(state, 1, 1);
        const bool positional = !lua_isnil(state, -1);
        lua_pop(state, 1);
        if (op == LITRYN_LUAJIT_OP_CONTENT)
        {
            size_t count = 0;
            const litryn_content_handle *children = dense_content(state, 1, &count);
            status = litryn_content_sequence(e->builder, children, count, &outcome, &result);
        }
        else if (positional && (op <= LITRYN_LUAJIT_OP_STRIKE || short_form == 1))
        {
            /* doc.strong{ a, b } (LANGUAGE §9): its list is its body, with no options. */
            size_t count = 0;
            const litryn_content_handle *children = dense_content(state, 1, &count);
            litryn_content_handle body = {0};
            status = litryn_content_sequence(e->builder, children, count, &outcome, &body);
            if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
            {
                static const litryn_content_kind kinds[] = {
                    LITRYN_CONTENT_STRONG, LITRYN_CONTENT_EMPHASIS, LITRYN_CONTENT_STRIKE};
                const litryn_content_property underline = {.kind = LITRYN_PRESENTATION_UNDERLINE,
                                                           .as.boolean = true};
                status = short_form == 1
                             ? litryn_content_presentation(e->builder, LITRYN_CONTENT_STYLE, body,
                                                           &underline, 1, &outcome, &result)
                             : litryn_content_presentation(e->builder,
                                                           kinds[op - LITRYN_LUAJIT_OP_STRONG],
                                                           body, NULL, 0, &outcome, &result);
            }
        }
        else
        {
            litryn_content_handle body = {0};
            setting_list composition = {0};
            const unsigned char *style_name = NULL;
            size_t style_length = 0;
            litryn_content_property properties[LITRYN_PRESENTATION_PROPERTY_COUNT];
            const named_value *named;
            size_t count = 0;
            lua_pushnil(state);
            while (lua_next(state, 1))
            {
                table_visit(state);
                if (lua_type(state, -2) != LUA_TSTRING)
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                size_t length = 0;
                char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
                const char *key = option_key(state, spelled, &length);
                if (length == 4 && memcmp(key, "body", 4) == 0)
                {
                    if (!content_at(state, -1, &body))
                    {
                        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                    }
                }
                else if ((op == LITRYN_LUAJIT_OP_STYLE || op == LITRYN_LUAJIT_OP_BLOCK) &&
                         length == 5 && !memcmp(key, "style", 5))
                {
                    if (style_name || lua_type(state, -1) != LUA_TSTRING)
                    {
                        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                    }
                    style_name = (const unsigned char *)lua_tolstring(state, -1, &style_length);
                }
                else if (op == LITRYN_LUAJIT_OP_BLOCK &&
                         litryn_property_class_of((const unsigned char *)key, length) ==
                             LITRYN_PROPERTY_COMPOSITION)
                {
                    /* A block's composition properties are its own flat keys:
                     * `doc.block{hyphenate = false, word_spacing = {max = doc.percent(120)}}`. */
                    char path[LITRYN_CONTENT_SETTING_KEY_BYTES];
                    if (sizeof("composition.") + length > sizeof(path))
                    {
                        return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                    }
                    (void)snprintf(path, sizeof(path), "composition.%.*s", (int)length, key);
                    if (lua_type(state, -1) == LUA_TTABLE)
                    {
                        if (!plain_table_at(state, -1))
                        {
                            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                        }
                        composition_settings(state, lua_gettop(state), path, &composition);
                    }
                    else
                    {
                        litryn_content_setting *setting =
                            settings_add(state, &composition, path, strlen(path));
                        setting_value(state, lua_gettop(state), setting->key, setting, false);
                    }
                }
                else
                {
                    const litryn_presentation_property id =
                        litryn_presentation_property_name((const unsigned char *)key, length);
                    if (op != LITRYN_LUAJIT_OP_STYLE || id == LITRYN_PRESENTATION_PROPERTY_COUNT ||
                        count == LITRYN_PRESENTATION_PROPERTY_COUNT)
                    {
                        return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                    }
                    litryn_content_property p = {.kind = id};
                    if (id == LITRYN_PRESENTATION_TEXT_STROKE)
                    {
                        if (!text_stroke_at(state, lua_gettop(state), &p))
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_FEATURES)
                    {
                        if (!features_at(state, lua_gettop(state), &p))
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                    }
                    else if (id >= LITRYN_PRESENTATION_CAPS)
                    {
                        if (!more_property(state, lua_gettop(state), &p))
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_FAMILY && lua_type(state, -1) == LUA_TTABLE)
                    {
                        if (!families_at(state, lua_gettop(state), &p))
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_FAMILY || id == LITRYN_PRESENTATION_LANGUAGE)
                    {
                        if (lua_type(state, -1) != LUA_TSTRING)
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                        p.as.text.data =
                            (const unsigned char *)lua_tolstring(state, -1, &p.as.text.length);
                    }
                    else if (id == LITRYN_PRESENTATION_SIZE)
                    {
                        if (!quantity_at(state, -1, &p.as.size) ||
                            p.as.size.kind != LITRYN_QUANTITY_LENGTH)
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_COLOR && lua_type(state, -1) == LUA_TSTRING)
                    {
                        /* A colour by name, as a paint's: a built-in or a `\\let`
                         * colour of any space, a library's own qualified as its ids are. */
                        p.named = true;
                        p.as.text.data =
                            (const unsigned char *)lua_tolstring(state, -1, &p.as.text.length);
                        if (library_value(e, "color", p.as.text.data, p.as.text.length))
                        {
                            p.as.text.data =
                                qualified_name(state, p.as.text.data, &p.as.text.length);
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_COLOR &&
                             (named = named_at(state, lua_gettop(state))) != NULL)
                    {
                        /* A colour or paint input: the document's own name, never qualified, or
                         * its RGB colour; an outline is no colour. */
                        if (named->type == LITRYN_COMMAND_GEOMETRY)
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                        p.named = named->length != 0;
                        p.as.text.data = (const unsigned char *)named->name;
                        p.as.text.length = named->length;
                        if (!p.named)
                        {
                            p.as.color = UINT32_C(0x1000000) | named->rgb;
                        }
                    }
                    else if (id == LITRYN_PRESENTATION_COLOR)
                    {
                        litryn_u32 rgb = 0;
                        if (!rgb_record(state, lua_gettop(state), &rgb))
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                        p.as.color = UINT32_C(0x1000000) | rgb;
                    }
                    else
                    {
                        if (id == LITRYN_PRESENTATION_STRONG)
                        {
                            /* `font_weight`: a whole number from 1 to 1000, as in source. */
                            const lua_Number w = lua_tonumber(state, -1);
                            if (lua_type(state, -1) != LUA_TNUMBER || !(w >= 1 && w <= 1000) ||
                                w != (lua_Number)(unsigned)w)
                            {
                                return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                            }
                            p.as.choice = (unsigned)w;
                        }
                        else if (id == LITRYN_PRESENTATION_EMPHASIS)
                        {
                            /* `italic`: true, false or 'toggle', as in source. */
                            size_t italic_length = 0;
                            const char *word = lua_type(state, -1) == LUA_TSTRING
                                                   ? lua_tolstring(state, -1, &italic_length)
                                                   : NULL;
                            if (word && italic_length == 6 && !memcmp(word, "toggle", 6))
                            {
                                p.as.choice = LITRYN_CONTENT_ITALIC_TOGGLE;
                            }
                            else if (lua_type(state, -1) == LUA_TBOOLEAN)
                            {
                                p.as.choice = lua_toboolean(state, -1) ? LITRYN_CONTENT_ITALIC
                                                                       : LITRYN_CONTENT_UPRIGHT;
                            }
                            else
                            {
                                return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                            }
                        }
                        else if (lua_type(state, -1) != LUA_TBOOLEAN)
                        {
                            return content_error(state, LITRYN_CONTENT_UNSUPPORTED_PROPERTY);
                        }
                        else
                        {
                            p.as.boolean = lua_toboolean(state, -1) != 0;
                        }
                    }
                    properties[count++] = p;
                }
                lua_pop(state, 1);
            }
            if (body.owner == NULL)
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            if (short_form)
            {
                /* doc.underline{body = …} takes its body alone; doc.color{color = …, body = …}
                 * its colour and its body. */
                const bool colored = count == 1 && properties[0].kind == LITRYN_PRESENTATION_COLOR;
                if (style_name || composition.count || (short_form == 1 ? count != 0 : !colored))
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                if (short_form == 1)
                {
                    properties[count++] = (litryn_content_property){
                        .kind = LITRYN_PRESENTATION_UNDERLINE, .as.boolean = true};
                }
            }
            static const litryn_content_kind kinds[] = {
                LITRYN_CONTENT_STRONG, LITRYN_CONTENT_EMPHASIS, LITRYN_CONTENT_STRIKE,
                LITRYN_CONTENT_STYLE};
            /* A block with no option is a paragraph scope that changes nothing, as `\\block{…}`
             * is (LANGUAGE §3). */
            if (op == LITRYN_LUAJIT_OP_BLOCK && !style_name)
            {
                status = litryn_content_block(e->builder, NULL, 0, composition.settings,
                                              composition.count, body, &outcome, &result);
            }
            else if (style_name)
            {
                if (count)
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                /* A library's Lua names its own styles; the qualifier its document chose
                 * applies here so the library never spells it. */
                if (e->request->style_qualifier)
                {
                    style_name = qualified_name(state, style_name, &style_length);
                }
                status = op == LITRYN_LUAJIT_OP_BLOCK
                             ? litryn_content_block(e->builder, style_name, style_length,
                                                    composition.settings, composition.count, body,
                                                    &outcome, &result)
                             : litryn_content_named_style(e->builder, style_name, style_length,
                                                          false, body, &outcome, &result);
            }
            else
            {
                status =
                    litryn_content_presentation(e->builder, kinds[op - LITRYN_LUAJIT_OP_STRONG],
                                                body, properties, count, &outcome, &result);
            }
            settings_close(state, &composition);
        }
    }
    content_status(state, status, outcome);
    push_content(state, result);
    if (op == LITRYN_LUAJIT_OP_TEXT)
    {
        lua_getfield(state, LUA_REGISTRYINDEX, "litryn.text");
        lua_pushvalue(state, -2);
        lua_pushvalue(state, 1);
        lua_rawset(state, -3);
        lua_pop(state, 1);
    }
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

static int quantity_call(lua_State *state)
{
    evaluation *e = environment(state);
    litryn_luajit_view *v = &e->result->view;
    const litryn_luajit_operation op =
        (litryn_luajit_operation)lua_tointeger(state, lua_upvalueindex(1));
    begin_native(state, op);
    litryn_quantity value = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
    if (op <= LITRYN_LUAJIT_OP_DEGREES)
    {
        if (lua_gettop(state) != 1)
        {
            return native_error(state, LITRYN_QUANTITY_INVALID_VALUE);
        }
        if (op == LITRYN_LUAJIT_OP_KIND)
        {
            static const char *const names[] = {"number", "length", "percentage", "angle"};
            litryn_content_handle content;
            if (lua_type(state, 1) == LUA_TUSERDATA && content_at(state, 1, &content))
            {
                lua_pushliteral(state, "content");
            }
            else if (quantity_at(state, 1, &value))
            {
                lua_pushstring(state, names[value.kind]);
            }
            else if (fr_at(state, 1, &value.as.scalar))
            {
                lua_pushliteral(state, "fr"); /* A column's share (LANGUAGE §9). */
            }
            else
            {
                return native_error(state, LITRYN_QUANTITY_TYPE_ERROR);
            }
            v->operation = LITRYN_LUAJIT_OP_NONE;
            return 1;
        }
        /* doc.percent(n) and doc.deg(n), `n%` and `ndeg`: n is a Lua number, the nearest
         * nine-digit decimal. */
        if (lua_type(state, 1) != LUA_TNUMBER)
        {
            return native_error(state, LITRYN_QUANTITY_TYPE_ERROR);
        }
        value = operand(state, 1);
        if (op == LITRYN_LUAJIT_OP_DEGREES)
        {
            value = (litryn_quantity){.kind = LITRYN_QUANTITY_ANGLE, .as.angle = value.as.scalar};
        }
        else
        {
            e->status = litryn_quantity_from_unit(value, LITRYN_QUANTITY_PERCENT, &outcome, &value);
        }
    }
    else
    {
        const litryn_quantity left = operand(state, 1);
        if (op == LITRYN_LUAJIT_OP_NEGATE)
        {
            e->status = litryn_quantity_negate(left, &value);
        }
        else
        {
            const litryn_quantity right = operand(state, 2);
            if (op >= LITRYN_LUAJIT_OP_EQUAL)
            {
                bool answer = false;
                if (op == LITRYN_LUAJIT_OP_EQUAL)
                {
                    e->status = litryn_quantity_equal(left, right, &answer);
                }
                else
                {
                    litryn_quantity_order order;
                    e->status = litryn_quantity_compare(left, right, &order);
                    if (e->status == LITRYN_OK)
                    {
                        outcome = order.outcome;
                        if (outcome == LITRYN_QUANTITY_EVALUATED)
                        {
                            answer =
                                op == LITRYN_LUAJIT_OP_LESS ? order.order < 0 : order.order <= 0;
                        }
                    }
                }
                if (e->status != LITRYN_OK)
                {
                    lua_pushnil(state);
                    return lua_error(state);
                }
                if (outcome != LITRYN_QUANTITY_EVALUATED)
                {
                    return native_error(state, outcome);
                }
                lua_pushboolean(state, answer);
                v->operation = LITRYN_LUAJIT_OP_NONE;
                return 1;
            }
            static const litryn_authored_operator operations[] = {
                LITRYN_AUTHORED_OPERATOR_ADD, LITRYN_AUTHORED_OPERATOR_SUBTRACT,
                LITRYN_AUTHORED_OPERATOR_MULTIPLY, LITRYN_AUTHORED_OPERATOR_DIVIDE};
            e->status = litryn_quantity_binary(left, right, operations[op - LITRYN_LUAJIT_OP_ADD],
                                               &outcome, &value);
        }
    }
    if (e->status != LITRYN_OK)
    {
        lua_pushnil(state);
        return lua_error(state);
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return native_error(state, outcome);
    }
    push_quantity(state, value);
    v->operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

static int readonly(lua_State *state)
{
    lua_pushliteral(state, "native value services are read-only");
    return lua_error(state);
}

static int namespace_index(lua_State *state)
{
    evaluation *e = environment(state);
    ++e->result->view.work.namespace_lookups;
    lua_pushvalue(state, 2);
    lua_rawget(state, lua_upvalueindex(1));
    return 1;
}

static void push_namespace(lua_State *state, int backing)
{
    (void)lua_newuserdata(state, 1);
    lua_newtable(state);
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_pushvalue(state, backing);
    lua_pushcclosure(state, namespace_index, 1);
    lua_setfield(state, -2, "__index");
    (void)lua_setmetatable(state, -2);
}

static int command_error(lua_State *state, litryn_luajit_command_outcome outcome)
{
    evaluation *e = environment(state);
    e->native_failure = true;
    e->result->view.outcome = LITRYN_LUAJIT_COMMAND_ERROR;
    e->result->view.invocation.outcome = outcome;
    lua_pushnil(state);
    return lua_error(state);
}

/* Names the expected spelling; the structured outcome remains the native cause. */
static int decimal_error(lua_State *state, litryn_quantity_outcome outcome, const char *message)
{
    diagnose(environment(state), message, strlen(message));
    return native_error(state, outcome);
}

/* Text helpers: the admitted subset has no string library. Both are pure functions of
 * their arguments on every VM, with output bounded before anything is copied. */
#define TEXT_HELPER_BYTES ((size_t)65536)

static int helper_error(lua_State *state, litryn_luajit_outcome outcome, const char *message)
{
    diagnose(environment(state), message, strlen(message));
    litryn_luajit_view *v = &environment(state)->result->view;
    v->outcome = outcome;
    environment(state)->native_failure = true;
    lua_pushnil(state);
    return lua_error(state);
}

/* doc.show(value[, unit]): a value as a string, plain text wherever Content goes (LANGUAGE §9),
 * so `'Width: ' .. doc.show(w, 'mm')` reads as written. A string,
 * Lua number or boolean shows as Lua writes it; a length as the Lua number of its value in `unit`
 * (pt, mm, cm, in or pc; pt when absent) followed by the unit; a percentage with `%`. A value that
 * needs a font size (em) has no text and refuses. */
/* A script error naming the misuse, as Lua's own are reported. */
static int script_error(lua_State *state, const char *message)
{
    lua_pushstring(state, message);
    return lua_error(state);
}

/* Whether key `a` sorts before key `b` (stack indices): numbers ascending, then strings by their
 * bytes, the shorter first where one begins the other. */
static bool key_before(lua_State *state, int a, int b)
{
    const int ta = lua_type(state, a), tb = lua_type(state, b);
    if (ta != tb)
    {
        return ta == LUA_TNUMBER;
    }
    if (ta == LUA_TNUMBER)
    {
        return lua_tonumber(state, a) < lua_tonumber(state, b);
    }
    size_t la = 0, lb = 0;
    const char *sa = lua_tolstring(state, a, &la), *sb = lua_tolstring(state, b, &lb);
    const int c = memcmp(sa, sb, la < lb ? la : lb);
    return c < 0 || (c == 0 && la < lb);
}

/* Sifts keys[at] down a heap of `count` keys in the table at `keys` (one-based). */
static void sift_keys(lua_State *state, int keys, size_t at, size_t count)
{
    for (;;)
    {
        size_t largest = at;
        for (size_t child = 2 * at; child <= 2 * at + 1 && child <= count; ++child)
        {
            lua_rawgeti(state, keys, (int)largest);
            lua_rawgeti(state, keys, (int)child);
            if (key_before(state, -2, -1))
            {
                largest = child;
            }
            lua_pop(state, 2);
        }
        if (largest == at)
        {
            return;
        }
        lua_rawgeti(state, keys, (int)at);
        lua_rawgeti(state, keys, (int)largest);
        lua_rawseti(state, keys, (int)at);
        lua_rawseti(state, keys, (int)largest);
        at = largest;
    }
}

static int sorted_next(lua_State *state)
{
    const lua_Integer at = lua_tointeger(state, lua_upvalueindex(3)) + 1;
    lua_rawgeti(state, lua_upvalueindex(2), (int)at);
    if (lua_isnil(state, -1))
    {
        return 0;
    }
    lua_pushinteger(state, at);
    lua_replace(state, lua_upvalueindex(3));
    lua_pushvalue(state, -1);
    lua_rawget(state, lua_upvalueindex(1));
    return 2;
}

/* pairs(t) (LANGUAGE §9): every key of a plain table and its value, in sorted key order, so a
 * loop over a record runs the same way every time. Keys are numbers and strings. */
static int pairs_call(lua_State *state)
{
    if (lua_gettop(state) != 1 || !plain_table_at(state, 1))
    {
        return script_error(state, "pairs takes one table, with no metatable");
    }
    lua_newtable(state);
    const int keys = lua_gettop(state);
    size_t count = 0;
    lua_pushnil(state);
    while (lua_next(state, 1))
    {
        table_visit(state);
        lua_pop(state, 1);
        const int type = lua_type(state, -1);
        if ((type != LUA_TNUMBER && type != LUA_TSTRING) || count == INT_MAX - 1)
        {
            return script_error(state, "pairs orders keys that are numbers or strings");
        }
        lua_pushvalue(state, -1);
        lua_rawseti(state, keys, (int)++count);
    }
    for (size_t at = count / 2; at >= 1; --at)
    {
        sift_keys(state, keys, at, count);
    }
    for (size_t end = count; end > 1; --end)
    {
        table_visit(state);
        lua_rawgeti(state, keys, 1);
        lua_rawgeti(state, keys, (int)end);
        lua_rawseti(state, keys, 1);
        lua_rawseti(state, keys, (int)end);
        sift_keys(state, keys, 1, end - 1);
    }
    lua_pushvalue(state, 1);
    lua_pushvalue(state, keys);
    lua_pushinteger(state, 0);
    lua_pushcclosure(state, sorted_next, 3);
    return 1;
}

static int ipairs_next(lua_State *state)
{
    const lua_Integer at = lua_tointeger(state, 2) + 1;
    lua_rawgeti(state, 1, (int)at);
    if (lua_isnil(state, -1) || at >= INT_MAX)
    {
        return 0;
    }
    lua_pushinteger(state, at);
    lua_insert(state, -2);
    return 2;
}

/* ipairs(t): t[1], t[2], ... up to the first missing one, as Lua's own. */
static int ipairs_call(lua_State *state)
{
    if (lua_gettop(state) != 1 || !plain_table_at(state, 1))
    {
        return script_error(state, "ipairs takes one table, with no metatable");
    }
    lua_pushcfunction(state, ipairs_next);
    lua_pushvalue(state, 1);
    lua_pushinteger(state, 0);
    return 3;
}

/* math (LANGUAGE §9, pinned): only what IEEE arithmetic gives exactly, the same in every
 * engine: floor, ceil, abs, sqrt (correctly rounded), fmod (exact), min and max; `huge` and `pi`.
 */
static int math_call(lua_State *state)
{
    const lua_Integer op = lua_tointeger(state, lua_upvalueindex(1));
    const int arguments = lua_gettop(state);
    if (arguments < 1 || (op < 5 && arguments != (op == 4 ? 2 : 1)))
    {
        return script_error(state, "a math function takes numbers: math.floor(x), math.fmod(x, "
                                   "y), math.min(x, ...)");
    }
    for (int i = 1; i <= arguments; ++i)
    {
        if (lua_type(state, i) != LUA_TNUMBER)
        {
            return script_error(state, "a math function takes numbers, not lengths: divide a "
                                       "length by its unit first, as w / mm");
        }
    }
    const lua_Number x = lua_tonumber(state, 1);
    lua_Number r = x;
    switch (op)
    {
        case 0:
            r = floor(x);
            break;
        case 1:
            r = ceil(x);
            break;
        case 2:
            r = fabs(x);
            break;
        case 3:
            r = sqrt(x);
            break;
        case 4:
            r = fmod(x, lua_tonumber(state, 2));
            break;
        default:
            for (int i = 2; i <= arguments; ++i)
            {
                const lua_Number y = lua_tonumber(state, i);
                r = (op == 5 ? y < r : y > r) ? y : r;
            }
            break;
    }
    lua_pushnumber(state, r);
    return 1;
}

/* doc.nobreak{…} (LANGUAGE §8): `\\nobreak{…}`, its body as doc.strong's, a list or `body`. */
static int nobreak_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    if (lua_gettop(state) != 1 || !plain_table(state))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    litryn_content_handle body = {0}, result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status = LITRYN_OK;
    lua_rawgeti(state, 1, 1);
    const bool positional = !lua_isnil(state, -1);
    lua_pop(state, 1);
    if (positional)
    {
        size_t count = 0;
        const litryn_content_handle *children = dense_content(state, 1, &count);
        status = litryn_content_sequence(e->builder, children, count, &outcome, &body);
    }
    else
    {
        lua_pushnil(state);
        while (lua_next(state, 1))
        {
            table_visit(state);
            size_t length = 0;
            if (lua_type(state, -2) != LUA_TSTRING ||
                strcmp(lua_tolstring(state, -2, &length), "body") || !content_at(state, -1, &body))
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            lua_pop(state, 1);
        }
        if (body.owner == NULL)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
    }
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, LITRYN_CONTENT_NOBREAK, &body, 1, NULL, 0,
                                       &outcome, &result);
    }
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* doc.quote, doc.footnote and doc.endnote (LANGUAGE §3, §9): `\\quote(style){…}` and
 * `\\footnote(style, numbering, start, mark-style){…}`. Its body is a string, Content, a list
 * given alone (`doc.quote{a, b}`, as doc.strong's) or `body`, beside its named options; upvalue 1
 * is the kind. */
static int scope_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    const litryn_content_kind kind = (litryn_content_kind)lua_tointeger(state, lua_upvalueindex(1));
    if (lua_gettop(state) != 1)
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    setting_list settings = {0};
    litryn_content_handle body = {0}, result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status = LITRYN_OK;
    if (content_at(state, 1, &body))
    {
    }
    else if (!plain_table(state))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    else
    {
        lua_rawgeti(state, 1, 1);
        const bool positional = !lua_isnil(state, -1);
        lua_pop(state, 1);
        if (positional)
        {
            size_t children = 0;
            const litryn_content_handle *items = dense_content(state, 1, &children);
            status = litryn_content_sequence(e->builder, items, children, &outcome, &body);
        }
        else
        {
            lua_pushnil(state);
            while (lua_next(state, 1))
            {
                table_visit(state);
                if (lua_type(state, -2) != LUA_TSTRING)
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                size_t length = 0;
                char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
                const char *key = option_key(state, spelled, &length);
                if (key_is(key, length, "body"))
                {
                    if (!content_at(state, -1, &body))
                    {
                        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                    }
                }
                else
                {
                    litryn_content_setting *s = settings_add(state, &settings, key, length);
                    setting_value(state, lua_gettop(state), s->key, s, true);
                }
                lua_pop(state, 1);
            }
            if (body.owner == NULL)
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
        }
    }
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, kind, &body, 1, settings.settings,
                                       settings.count, &outcome, &result);
    }
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* doc.contents{of = 'heading', depth = 2, page_numbers = true, style = 'toc'} (LANGUAGE §8):
 * `\\contents(\\heading, depth: 2, page-numbers: true, style: toc)`. `of` names the command
 * source writes as the selector, `'heading'` (the default), `'table'` or `'figure'`, or a table
 * of it and its kind, `{'figure', kind = 'plate'}` for `\\contents(\\figure(kind: plate))`. */
static int contents_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    const int given = lua_gettop(state);
    if (given > 1 || (given == 1 && !plain_table(state)))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    setting_list settings = {0};
    if (given)
    {
        lua_pushnil(state);
        while (lua_next(state, 1))
        {
            table_visit(state);
            if (lua_type(state, -2) != LUA_TSTRING)
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            size_t length = 0;
            char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
            const char *key = option_key(state, spelled, &length);
            litryn_content_setting *s = settings_add(state, &settings, key, length);
            if (key_is(key, length, "of") && lua_type(state, -1) == LUA_TTABLE)
            {
                /* `{'figure', kind = 'plate'}`: the selector and its one identifying option. */
                const int selector = lua_gettop(state);
                size_t entries = 0;
                lua_pushnil(state);
                while (lua_next(state, selector))
                {
                    table_visit(state);
                    ++entries;
                    lua_pop(state, 1);
                }
                lua_rawgeti(state, selector, 1);
                lua_getfield(state, selector, "kind");
                if (lua_type(state, -2) != LUA_TSTRING || lua_type(state, -1) != LUA_TSTRING ||
                    entries != 2)
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                s->kind = LITRYN_CONTENT_SETTING_SYMBOL;
                s->text = (const unsigned char *)lua_tolstring(state, -2, &s->text_length);
                const size_t of = (size_t)(s - settings.settings);
                litryn_content_setting *k = settings_add(state, &settings, "kind", 4);
                s = &settings.settings[of]; /* The list may have moved. */
                k->kind = LITRYN_CONTENT_SETTING_SYMBOL;
                k->text = (const unsigned char *)lua_tolstring(state, -1, &k->text_length);
                /* Both strings stay reachable through the table, anchored below the key. */
                lua_pop(state, 2);
                lua_pushvalue(state, selector);
                lua_insert(state, 2);
            }
            else
            {
                setting_value(state, lua_gettop(state), s->key, s, true);
            }
            lua_pop(state, 1);
        }
    }
    litryn_content_handle result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    const litryn_result status =
        litryn_content_native(e->builder, LITRYN_CONTENT_CONTENTS, NULL, 0, settings.settings,
                              settings.count, &outcome, &result);
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* doc.verb and doc.verbatim (LANGUAGE §8): `\\verb[[…]]` and `\\verbatim[[…]]`, their text a
 * string, given alone (`doc.verb('x')`), first (`doc.verb{'x'}`) or as `body`; never Content, as
 * a literal group holds none. Upvalue 1 is the kind. */
static int literal_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    const litryn_content_kind kind = (litryn_content_kind)lua_tointeger(state, lua_upvalueindex(1));
    if (lua_gettop(state) != 1)
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    if (lua_type(state, 1) != LUA_TSTRING)
    {
        if (!plain_table(state))
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t entries = 0;
        lua_pushnil(state);
        while (lua_next(state, 1))
        {
            table_visit(state);
            ++entries;
            lua_pop(state, 1);
        }
        lua_rawgeti(state, 1, 1);
        if (lua_isnil(state, -1))
        {
            lua_pop(state, 1);
            lua_getfield(state, 1, "body");
        }
        if (entries != 1 || lua_type(state, -1) != LUA_TSTRING)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        lua_replace(state, 1);
    }
    ensure_builder(state);
    size_t length = 0;
    const char *bytes = lua_tolstring(state, 1, &length);
    litryn_content_handle text = {0}, result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status =
        litryn_content_text(e->builder, (const unsigned char *)bytes, length, &outcome, &text);
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, kind, &text, 1, NULL, 0, &outcome, &result);
    }
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* doc.equation('…') or doc.equation{'…', id = 'mean', numbering = 'arabic'} (LANGUAGE §3,
 * §12): `\\equation(id, style, numbering, start){…}`, its notation a string, first or as `body`,
 * never Content; its options as source's, a library's `id` and `style` qualified. */
static int equation_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    if (lua_gettop(state) != 1 || (lua_type(state, 1) != LUA_TSTRING && !plain_table(state)))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    setting_list settings = {0};
    int notation = lua_type(state, 1) == LUA_TSTRING ? 1 : 0;
    if (!notation)
    {
        lua_pushnil(state);
        while (lua_next(state, 1))
        {
            table_visit(state);
            size_t length = 0;
            char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
            const bool first = lua_type(state, -2) == LUA_TNUMBER && lua_tonumber(state, -2) == 1;
            const char *key =
                lua_type(state, -2) == LUA_TSTRING ? option_key(state, spelled, &length) : NULL;
            if (first || (key && key_is(key, length, "body")))
            {
                if (notation || lua_type(state, -1) != LUA_TSTRING)
                {
                    return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
                }
                /* Anchors the string below the iteration's key. */
                lua_pushvalue(state, -1);
                lua_insert(state, 2);
                notation = 2;
            }
            else if (!key)
            {
                return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
            }
            else
            {
                litryn_content_setting *s = settings_add(state, &settings, key, length);
                setting_value(state, lua_gettop(state), s->key, s, true);
            }
            lua_pop(state, 1);
        }
        if (!notation)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
    }
    size_t length = 0;
    const char *bytes = lua_tolstring(state, notation, &length);
    litryn_content_handle text = {0}, result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status =
        litryn_content_text(e->builder, (const unsigned char *)bytes, length, &outcome, &text);
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, LITRYN_CONTENT_EQUATION, &text, 1,
                                       settings.settings, settings.count, &outcome, &result);
    }
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* doc.space(), doc.space('thin') and doc.newline() (LANGUAGE §4): `\\space`, `\\space(kind)`
 * and `\\newline`. Upvalue 1 is the kind; a space's own kind is a name, as in source. */
static int space_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_CONTENT);
    const litryn_content_kind kind = (litryn_content_kind)lua_tointeger(state, lua_upvalueindex(1));
    const int given = lua_gettop(state);
    if (given > (kind == LITRYN_CONTENT_SPACE || kind == LITRYN_CONTENT_TODAY) ||
        (given == 1 && lua_type(state, 1) != LUA_TSTRING))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    ensure_builder(state);
    /* A space's kind, or a date's format (doc.today, LANGUAGE "\\today"). */
    litryn_content_setting setting = {.kind = LITRYN_CONTENT_SETTING_SYMBOL, .key = "kind"};
    if (kind == LITRYN_CONTENT_TODAY)
    {
        setting = (litryn_content_setting){.kind = LITRYN_CONTENT_SETTING_STRING, .key = "format"};
    }
    if (given == 1)
    {
        setting.text = (const unsigned char *)lua_tolstring(state, 1, &setting.text_length);
    }
    litryn_content_handle result = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    const litryn_result status = litryn_content_native(e->builder, kind, NULL, 0, &setting,
                                                       (size_t)given, &outcome, &result);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* tostring of a colour, paint or outline input: its name, or its RGB record as source writes it. */
static int named_text(lua_State *state)
{
    const named_value *v = named_at(state, 1);
    if (!v)
    {
        return 0;
    }
    if (v->length)
    {
        lua_pushlstring(state, v->name, v->length);
    }
    else
    {
        char text[48];
        const int n =
            snprintf(text, sizeof(text), "(r: %u, g: %u, b: %u)", (unsigned)(v->rgb >> 16 & 255u),
                     (unsigned)(v->rgb >> 8 & 255u), (unsigned)(v->rgb & 255u));
        lua_pushlstring(state, text, n > 0 ? (size_t)n : 0);
    }
    return 1;
}

/* Two inputs are equal when they are of one kind and spelled alike, or the same RGB colour. */
static int named_equal(lua_State *state)
{
    const named_value *a = named_at(state, 1), *b = named_at(state, 2);
    const bool same = a && b && a->type == b->type && a->length == b->length && a->rgb == b->rgb &&
                      !memcmp(a->name, b->name, a->length);
    lua_pushboolean(state, same);
    return 1;
}

static int show_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_SHOW);
    const int count = lua_gettop(state);
    if (count < 1 || count > 2 || (count == 2 && lua_type(state, 2) != LUA_TSTRING))
    {
        return helper_error(state, LITRYN_LUAJIT_RUNTIME_ERROR,
                            "doc.show takes a value and, for a length, a unit String");
    }
    litryn_quantity value;
    const bool quantity = quantity_at(state, 1, &value);
    if (count == 2 && (!quantity || value.kind != LITRYN_QUANTITY_LENGTH))
    {
        return helper_error(state, LITRYN_LUAJIT_RUNTIME_ERROR,
                            "doc.show shows a length in pt, mm, cm, in or pc");
    }
    if (lua_type(state, 1) == LUA_TBOOLEAN)
    {
        lua_pushstring(state, lua_toboolean(state, 1) ? "true" : "false");
    }
    else if (named_at(state, 1))
    {
        /* A colour, paint or outline input: its name, or its RGB record as source writes it. */
        lua_settop(state, 1);
        (void)named_text(state);
    }
    else if (lua_type(state, 1) == LUA_TNUMBER || lua_type(state, 1) == LUA_TSTRING)
    {
        lua_pushvalue(state, 1);
        (void)lua_tolstring(state, -1, NULL); /* Lua's own number text, on every engine. */
    }
    else if (quantity)
    {
        static const struct
        {
            const char *name;
            litryn_quantity_unit unit;
        } units[] = {{"pt", LITRYN_QUANTITY_PT},
                     {"mm", LITRYN_QUANTITY_MM},
                     {"cm", LITRYN_QUANTITY_CM},
                     {"in", LITRYN_QUANTITY_INCH},
                     {"pc", LITRYN_QUANTITY_PC}};

        const char *unit = count == 2 ? lua_tostring(state, 2) : "pt";
        size_t which = 0;
        while (which < sizeof(units) / sizeof(units[0]) && strcmp(units[which].name, unit) != 0)
        {
            ++which;
        }
        if (which == sizeof(units) / sizeof(units[0]))
        {
            return helper_error(state, LITRYN_LUAJIT_RUNTIME_ERROR,
                                "doc.show shows a length in pt, mm, cm, in or pc");
        }
        litryn_quantity_rational r = value.as.scalar;
        const char *suffix = "";
        if (value.kind == LITRYN_QUANTITY_LENGTH)
        {
            if (value.as.length.em.numerator != 0)
            {
                return helper_error(state, LITRYN_LUAJIT_RUNTIME_ERROR,
                                    "doc.show cannot show a length in em: it needs a font size");
            }
            litryn_quantity one, per;
            litryn_quantity_outcome outcome;
            (void)litryn_quantity_scalar(1, 1, false, &outcome, &one);
            if (litryn_quantity_from_unit(one, units[which].unit, &outcome, &per) != LITRYN_OK ||
                outcome != LITRYN_QUANTITY_EVALUATED ||
                litryn_quantity_binary(value, per, LITRYN_AUTHORED_OPERATOR_DIVIDE, &outcome,
                                       &value) != LITRYN_OK ||
                outcome != LITRYN_QUANTITY_EVALUATED)
            {
                return native_error(state, LITRYN_QUANTITY_OVERFLOW);
            }
            r = value.as.scalar;
            suffix = units[which].name;
        }
        else if (value.kind == LITRYN_QUANTITY_RATIO)
        {
            r = value.as.ratio;
            suffix = "%";
        }
        else if (value.kind == LITRYN_QUANTITY_ANGLE)
        {
            r = value.as.angle;
            suffix = "deg";
        }
        double number = (double)r.numerator / (double)r.denominator;
        number = (r.negative ? -number : number) * (suffix[0] == '%' ? 100.0 : 1.0);
        lua_pushnumber(state, number);
        lua_pushstring(state, suffix);
        lua_concat(state, 2);
    }
    else
    {
        return helper_error(state, LITRYN_LUAJIT_RUNTIME_ERROR,
                            "doc.show shows a string, number, boolean, quantity or a colour, paint "
                            "or outline input");
    }
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

static int decimal_call(lua_State *state)
{
    evaluation *e = environment(state);
    begin_native(state, LITRYN_LUAJIT_OP_DECIMAL);
    const int count = lua_gettop(state);
    if (count != 2)
    {
        return decimal_error(state, LITRYN_QUANTITY_INVALID_VALUE,
                             "doc.decimal takes a decimal String and a unit String, as in "
                             "doc.decimal(\"0.1\", \"in\"); a number is a Lua number");
    }
    if (lua_type(state, 1) != LUA_TSTRING || lua_type(state, 2) != LUA_TSTRING)
    {
        return decimal_error(state, LITRYN_QUANTITY_TYPE_ERROR,
                             "doc.decimal takes Strings, as in doc.decimal(\"0.1\", \"in\")");
    }
    size_t length = 0;
    size_t unit_length = 0;
    const char *bytes = lua_tolstring(state, 1, &length);
    const char *unit = lua_tolstring(state, 2, &unit_length);
    litryn_quantity value = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
    e->status = litryn_quantity_decimal((const unsigned char *)bytes, length,
                                        (const unsigned char *)unit, unit_length, &outcome, &value);
    if (e->status != LITRYN_OK)
    {
        lua_pushnil(state);
        return lua_error(state);
    }
    switch (outcome)
    {
        case LITRYN_QUANTITY_EVALUATED:
            break;
        case LITRYN_QUANTITY_INVALID_VALUE:
            return decimal_error(state, outcome,
                                 "doc.decimal: malformed decimal; write digits with an optional "
                                 "sign and fraction, such as \"-0.0015\", and give any unit as "
                                 "the second argument");
        case LITRYN_QUANTITY_UNKNOWN_UNIT:
            return decimal_error(state, outcome,
                                 "doc.decimal: unknown unit; use pt, pc, in, cm, mm, em or %");
        case LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED:
            return decimal_error(state, outcome,
                                 "doc.decimal: this contextual unit has no supported basis; use "
                                 "pt, pc, in, cm, mm, em or %");
        case LITRYN_QUANTITY_OVERFLOW:
            return decimal_error(state, outcome,
                                 "doc.decimal: value does not fit the exact 64-bit coefficients");
        default:
            return native_error(state, outcome);
    }
    push_quantity(state, value);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

static void *registry_allocate(void *user, size_t size, size_t alignment)
{
    evaluation *e = user;
    if (e->status != LITRYN_OK || e->registry_limit)
    {
        return NULL;
    }
    if (size > e->command->registry.storage_bytes - e->registry_live)
    {
        e->registry_limit = true;
        return NULL;
    }
    void *memory = NULL;
    e->status = litryn_allocate(e->result->allocator, size, alignment, &memory);
    if (e->status != LITRYN_OK)
    {
        return NULL;
    }
    e->registry_live += size;
    if (e->registry_live > e->result->view.invocation.registry_peak_bytes)
    {
        e->result->view.invocation.registry_peak_bytes = e->registry_live;
    }
    return memory;
}

static void registry_release(void *user, void *memory, size_t size, size_t alignment)
{
    evaluation *e = user;
    litryn_deallocate(e->result->allocator, memory, size, alignment);
    if (memory != NULL)
    {
        e->registry_live -= size;
    }
}

static void registry_status(lua_State *state, litryn_result status)
{
    evaluation *e = environment(state);
    if (e->registry_limit)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    if (status != LITRYN_OK)
    {
        if (e->status == LITRYN_OK)
        {
            e->status = status;
        }
        lua_pushnil(state);
        (void)lua_error(state);
    }
}

static void registry_visit(lua_State *state)
{
    evaluation *e = environment(state);
    if (e->result->view.invocation.registry_visits == e->command->registry.visits)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    ++e->result->view.invocation.registry_visits;
}

static void registry_bytes(lua_State *state, size_t bytes)
{
    evaluation *e = environment(state);
    size_t *used = &e->result->view.invocation.registry_bytes;
    if (bytes > e->command->registry.bytes - *used)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    *used += bytes;
}

static size_t registration_find(lua_State *state, litryn_command_bytes name)
{
    evaluation *e = environment(state);
    const registration *records = e->registrations.data;
    for (size_t i = 0; i < e->registrations.length; ++i)
    {
        registry_visit(state);
        if (records[i].length == name.length &&
            memcmp((const unsigned char *)e->names.data + records[i].name, name.data,
                   name.length) == 0)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

static void register_record(lua_State *state, litryn_command_bytes name, registration record)
{
    evaluation *e = environment(state);
    if (e->registrations.length == e->command->registrations)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    record.name = e->names.length;
    record.length = name.length;
    registry_status(state, litryn_vector_append(&e->names, name.data, name.length));
    registry_status(state, litryn_vector_append(&e->registrations, &record, 1));
}

/* The registry is the declarations, one record each in source order. */
static void seed_registry(lua_State *state)
{
    evaluation *e = environment(state);
    const litryn_command_manifest *m = e->command->declared;
    const size_t count = litryn_command_manifest_count(m);
    for (size_t i = 0; i < count; ++i)
    {
        registry_visit(state);
        litryn_command_manifest_entry entry;
        registry_status(state, litryn_command_manifest_entry_at(m, i, &entry));
        registry_bytes(state, entry.id.length);
        register_record(state, entry.id, (registration){.signature = entry.signature});
    }
}

static void push_named(lua_State *state, litryn_command_type type, litryn_command_value value)
{
    const size_t length = value.as.string.length;
    if (length > SIZE_MAX - sizeof(named_value))
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    named_value *v = lua_newuserdata(state, sizeof(named_value) + length);
    *v = (named_value){.type = type, .rgb = value.rgb, .length = length};
    if (length)
    {
        memcpy(v->name, value.as.string.data, length);
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.named");
    (void)lua_setmetatable(state, -2);
}

/* A list input is a sequence: its numbers Lua numbers, its quantities exact objects, its strings
 * and names strings. */
static void push_list(lua_State *state, litryn_command_bytes list)
{
    const size_t count = litryn_command_list_count(list);
    lua_createtable(state, count > INT_MAX ? 0 : (int)count, 0);
    size_t cursor = 0;
    litryn_command_value item;
    for (int k = 1; litryn_command_list_next(list, &cursor, &item); ++k)
    {
        table_visit(state);
        if (item.type == LITRYN_COMMAND_STRING || item.type == LITRYN_COMMAND_SYMBOL)
        {
            lua_pushlstring(state, (const char *)item.as.string.data, item.as.string.length);
        }
        else if (item.type == LITRYN_COMMAND_BOOLEAN)
        {
            lua_pushboolean(state, item.as.boolean);
        }
        else
        {
            push_quantity(state, item.as.quantity);
        }
        lua_rawseti(state, -2, k);
    }
}

/* Visual results (LANGUAGE §9 "Results"): doc.rectangle{…}, doc.group{…} and the other visual
 * constructors build one visual value, held as the source spelling of the command it is, which a
 * `returns: visual` command's call is drawn as, read by the same readers as written source. Its
 * spelling holds built-in visual commands and values only: a Lua string is a quoted String where
 * the option takes text (`file`, `sha256`, `alt`) and otherwise a name, checked as one, so no Lua
 * string ever becomes markup, a declaration or a call. Lengths and numbers are spelled exactly. */
enum
{
    VISUAL_LEAF,    /* \\rectangle, \\ellipse, \\line, \\image: options only. */
    VISUAL_GROUP,   /* \\group, \\union, \\intersect, \\subtract: a body of visuals. */
    VISUAL_PATH,    /* \\path: a body of segments. */
    VISUAL_SEGMENT, /* \\move, \\to, \\close: only in a \\path's body. */
    VISUAL_USE,     /* doc.place{'name', …}: a use of a declared artwork, `\\name(…)`. */
    VISUAL_KINDS
};

typedef struct visual_spelling
{
    int pieces; /* Absolute index of a table of the spelling's pieces, in order. */
    int count;
} visual_spelling;

static int visual_error(lua_State *state, const char *message)
{
    evaluation *e = environment(state);
    diagnose(e, message, strlen(message));
    e->native_failure = true;
    e->result->view.outcome = LITRYN_LUAJIT_RUNTIME_ERROR;
    lua_pushnil(state);
    return lua_error(state);
}

static void visual_put(lua_State *state, visual_spelling *s, const char *bytes, size_t length)
{
    if (s->count == INT_MAX)
    {
        (void)visual_error(state, "This visual is too large to build");
    }
    lua_pushlstring(state, bytes, length);
    lua_rawseti(state, s->pieces, ++s->count);
}

static void visual_text(lua_State *state, visual_spelling *s, const char *text)
{
    visual_put(state, s, text, strlen(text));
}

/* The visual at `index`: its kind and spelling, alive while it is reachable. */
static bool visual_at(lua_State *state, int index, int *kind, const char **bytes, size_t *length)
{
    if (lua_type(state, index) != LUA_TUSERDATA || !lua_getmetatable(state, index))
    {
        return false;
    }
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.visual");
    const bool match = lua_rawequal(state, -1, -2) != 0;
    lua_pop(state, 2);
    if (match)
    {
        const unsigned char *payload = lua_touserdata(state, index);
        *kind = payload[0];
        *bytes = (const char *)payload + 1;
        *length = lua_objlen(state, index) - 1;
    }
    return match;
}

/* A visual standing in text (LANGUAGE §5): a leaf holding its spelling, which typography reads
 * as the same visual written in that text. A path's segment stands only in its path. Built only
 * when `build`; either way true for a visual that may stand there. */
static bool visual_content(lua_State *state, int index, bool build, litryn_content_handle *out)
{
    int kind;
    const char *bytes;
    size_t length;
    if (!visual_at(state, index, &kind, &bytes, &length))
    {
        return false;
    }
    if (kind == VISUAL_SEGMENT)
    {
        return false;
    }
    if (!build)
    {
        return true;
    }
    ensure_builder(state);
    evaluation *e = environment(state);
    litryn_content_handle text = {0};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status =
        litryn_content_text(e->builder, (const unsigned char *)bytes, length, &outcome, &text);
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, LITRYN_CONTENT_VISUAL, &text, 1, NULL, 0,
                                       &outcome, out);
    }
    content_status(state, status, outcome);
    return true;
}

static litryn_u64 visual_gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        const litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* r * n / d, reduced; false when a reduced part overflows. */
static bool visual_scale(litryn_quantity_rational r, litryn_u64 n, litryn_u64 d,
                         litryn_quantity_rational *out)
{
    litryn_u64 g = visual_gcd(r.numerator, d);
    litryn_u64 num = r.numerator / (g ? g : 1), den = d / (g ? g : 1);
    g = visual_gcd(n, r.denominator);
    const litryn_u64 m = n / g, rd = r.denominator / g;
    if ((m && num > UINT64_MAX / m) || (rd && den > UINT64_MAX / rd))
    {
        return false;
    }
    *out = (litryn_quantity_rational){num * m, den * rd, r.negative && num != 0};
    return true;
}

/* A finite decimal's digits, `-12.5`, or false when the denominator has a prime other than 2 or 5
 * or its long division would overflow. */
static bool visual_decimal(litryn_quantity_rational r, char *out, size_t capacity)
{
    litryn_u64 d = r.denominator;
    while (d % 2 == 0)
    {
        d /= 2;
    }
    while (d % 5 == 0)
    {
        d /= 5;
    }
    if (d != 1 || r.denominator > UINT64_MAX / 10 || capacity < 48)
    {
        return false;
    }
    size_t used = (size_t)snprintf(out, capacity, "%s%llu", r.negative ? "-" : "",
                                   (unsigned long long)(r.numerator / r.denominator));
    litryn_u64 rest = r.numerator % r.denominator;
    if (rest)
    {
        out[used++] = '.';
    }
    while (rest && used + 2 < capacity)
    {
        rest *= 10;
        out[used++] = (char)('0' + rest / r.denominator);
        rest %= r.denominator;
    }
    out[used] = 0;
    return !rest;
}

/* One rational in `unit`: a decimal when one is exact, otherwise the exact quotient,
 * `(5in / 127)`. */
static void visual_rational(lua_State *state, visual_spelling *s, litryn_quantity_rational r,
                            const char *unit)
{
    char digits[64];
    char text[128];
    if (visual_decimal(r, digits, sizeof(digits)))
    {
        (void)snprintf(text, sizeof(text), "%s%s", digits, unit);
    }
    else
    {
        (void)snprintf(text, sizeof(text), "(%s%llu%s / %llu)", r.negative ? "-" : "",
                       (unsigned long long)r.numerator, unit, (unsigned long long)r.denominator);
    }
    visual_text(state, s, text);
}

/* A length as source writes it: in millimetres, points or inches, the first that is a decimal. */
static void visual_absolute(lua_State *state, visual_spelling *s, litryn_quantity_rational inches)
{
    static const struct
    {
        litryn_u64 n, d;
        const char *unit;
    } units[] = {{127, 5, "mm"}, {72, 1, "pt"}, {1, 1, "in"}};

    char digits[64];
    for (size_t i = 0; i < sizeof(units) / sizeof(*units); ++i)
    {
        litryn_quantity_rational in;
        if (visual_scale(inches, units[i].n, units[i].d, &in) &&
            visual_decimal(in, digits, sizeof(digits)))
        {
            visual_rational(state, s, in, units[i].unit);
            return;
        }
    }
    visual_rational(state, s, inches, "in");
}

static void visual_quantity(lua_State *state, visual_spelling *s, litryn_quantity q)
{
    litryn_quantity_rational percent = {0, 1, false};
    switch (q.kind)
    {
        case LITRYN_QUANTITY_LENGTH:
        {
            const bool absolute = q.as.length.absolute.numerator != 0;
            const bool em = q.as.length.em.numerator != 0;
            if (absolute && em)
            {
                visual_text(state, s, "(");
            }
            if (absolute || !em)
            {
                visual_absolute(state, s, q.as.length.absolute);
            }
            if (absolute && em)
            {
                visual_text(state, s, " + ");
            }
            if (em)
            {
                visual_rational(state, s, q.as.length.em, "em");
            }
            if (absolute && em)
            {
                visual_text(state, s, ")");
            }
            return;
        }
        case LITRYN_QUANTITY_RATIO:
            if (!visual_scale(q.as.ratio, 100, 1, &percent))
            {
                (void)visual_error(state, "This percentage is too large to write");
            }
            visual_rational(state, s, percent, "%");
            return;
        case LITRYN_QUANTITY_ANGLE:
            visual_rational(state, s, q.as.angle, "deg");
            return;
        default:
            visual_rational(state, s, q.as.scalar, "");
            return;
    }
}

/* A name as source writes one: letters, digits, `-` and `.` between parts, never a keyword. */
static bool visual_name(const char *bytes, size_t length)
{
    if (!length || !strcmp(bytes, "true") || !strcmp(bytes, "false"))
    {
        return false;
    }
    bool start = true;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = (unsigned char)bytes[i];
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        const bool digit = c >= '0' && c <= '9';
        if (start ? !letter : !(letter || digit || c == '-' || c == '.'))
        {
            return false;
        }
        start = c == '.';
    }
    return !start && bytes[length - 1] != '-';
}

/* The table at `index`'s keys, however many, but its first entry when `named` (a use's name) and
 * `body` when `body` is given (*body then says whether it is there): pointers to the table's own
 * strings, alive while it is, in a userdata pushed on the stack. A key that is no string is
 * `refusal`. */
static const char **visual_keys(lua_State *state, int index, bool named, bool *body,
                                const char *refusal, size_t *count)
{
    size_t n = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        lua_pop(state, 1);
        ++n;
    }
    if (n > SIZE_MAX / sizeof(const char *))
    {
        (void)visual_error(state, refusal);
    }
    const char **keys = lua_newuserdata(state, n ? n * sizeof(*keys) : 1);
    *count = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        lua_pop(state, 1);
        if (named && lua_type(state, -1) == LUA_TNUMBER && lua_tonumber(state, -1) == 1)
        {
            continue;
        }
        if (lua_type(state, -1) != LUA_TSTRING)
        {
            (void)visual_error(state, refusal);
        }
        const char *key = lua_tostring(state, -1);
        if (body && !strcmp(key, "body"))
        {
            *body = true;
            continue;
        }
        keys[(*count)++] = key;
    }
    return keys;
}

static int key_order(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* An option's: `file`, an image's subject, first; the rest by name. */
static int option_order(const void *a, const void *b)
{
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;
    const bool file_x = !strcmp(x, "file"), file_y = !strcmp(y, "file");
    return file_x || file_y ? (int)file_y - (int)file_x : strcmp(x, y);
}

/* A Lua key as source spells its option, underscores written as hyphens, pushed on the stack. */
static const char *hyphenated(lua_State *state, const char *key, size_t length)
{
    lua_pushlstring(state, key, length);
    char *bytes = lua_newuserdata(state, length + 1);
    for (size_t k = 0; k <= length; ++k)
    {
        bytes[k] = key[k] == '_' ? '-' : key[k];
    }
    lua_pushlstring(state, bytes, length);
    lua_replace(state, -3);
    lua_pop(state, 1);
    return lua_tostring(state, -1);
}

static void visual_string(lua_State *state, visual_spelling *s, const char *bytes, size_t length)
{
    char escaped[16];
    visual_text(state, s, "\"");
    size_t run = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = (unsigned char)bytes[i];
        if (c >= 0x20 && c != '"' && c != '\\' && c != 0x7f)
        {
            continue;
        }
        visual_put(state, s, bytes + run, i - run);
        run = i + 1;
        (void)snprintf(escaped, sizeof(escaped),
                       c == '"'    ? "\\\""
                       : c == '\\' ? "\\\\"
                                   : "\\u{%x}",
                       c);
        visual_text(state, s, escaped);
    }
    visual_put(state, s, bytes + run, length - run);
    visual_text(state, s, "\"");
}

static void visual_value(lua_State *state, visual_spelling *s, int index, const char *key,
                         unsigned depth);

/* A Lua table as a value: a list (its 1..n), or a record (string keys, in sorted order). */
static void visual_table(lua_State *state, visual_spelling *s, int index, const char *key,
                         unsigned depth)
{
    const size_t n = lua_objlen(state, index);
    size_t entries = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        lua_pop(state, 1);
        ++entries;
    }
    if (n == entries)
    {
        visual_text(state, s, "[");
        for (size_t i = 1; i <= n; ++i)
        {
            lua_rawgeti(state, index, (int)i);
            visual_text(state, s, i == 1 ? (lua_type(state, -1) == LUA_TTABLE ? " " : "") : ", ");
            visual_value(state, s, lua_gettop(state), key, depth + 1);
            lua_pop(state, 1);
        }
        visual_text(state, s, "]");
        return;
    }
    size_t count = 0;
    const char **keys =
        visual_keys(state, index, false, NULL, "A record's fields are named", &count);
    if (count > 1)
    {
        qsort(keys, count, sizeof(*keys), key_order);
    }
    visual_text(state, s, "(");
    for (size_t i = 0; i < count; ++i)
    {
        const size_t length = strlen(keys[i]);
        if (!visual_name(keys[i], length) || strchr(keys[i], '.'))
        {
            (void)visual_error(state, "A record's field is named as an option is");
        }
        const char *field = hyphenated(state, keys[i], length);
        visual_text(state, s, i ? ", " : "");
        visual_text(state, s, field);
        visual_text(state, s, ": ");
        lua_getfield(state, index, keys[i]);
        visual_value(state, s, lua_gettop(state), field, depth + 1);
        lua_pop(state, 2);
    }
    lua_pop(state, 1);
    visual_text(state, s, ")");
}

/* A value is spelled at most 16 levels deep, each level a frame of a few hundred bytes
 * (docs/VALIDATION.md "Stack"). */
static void visual_value(lua_State *state, visual_spelling *s, int index, const char *key,
                         unsigned depth)
{
    if (depth > 16 || !lua_checkstack(state, 8))
    {
        (void)visual_error(state, "This value nests too deeply");
    }
    litryn_quantity q;
    const named_value *named;
    int kind;
    const char *bytes;
    size_t length;
    switch (lua_type(state, index))
    {
        case LUA_TBOOLEAN:
            visual_text(state, s, lua_toboolean(state, index) ? "true" : "false");
            return;
        case LUA_TNUMBER:
            if (number_decimal(lua_tonumber(state, index), &q) != LITRYN_QUANTITY_EVALUATED)
            {
                (void)visual_error(state, "This number has no decimal value");
            }
            visual_quantity(state, s, q);
            return;
        case LUA_TSTRING:
            bytes = lua_tolstring(state, index, &length);
            if (!strcmp(key, "file") || !strcmp(key, "sha256") || !strcmp(key, "alt"))
            {
                visual_string(state, s, bytes, length);
                return;
            }
            if (!visual_name(bytes, length))
            {
                (void)visual_error(state, "This option takes a name, and this string is none");
            }
            /* A library's own colour named as its document reads it, as its ids are. */
            if (library_value(environment(state), key, (const unsigned char *)bytes, length))
            {
                visual_text(state, s, environment(state)->request->style_qualifier);
                visual_text(state, s, ".");
            }
            visual_put(state, s, bytes, length);
            return;
        case LUA_TTABLE:
            visual_table(state, s, index, key, depth);
            return;
        case LUA_TUSERDATA:
            if (quantity_at(state, index, &q))
            {
                visual_quantity(state, s, q);
                return;
            }
            if ((named = named_at(state, index)) != NULL)
            {
                char rgb[64];
                if (named->length)
                {
                    visual_put(state, s, named->name, named->length);
                    return;
                }
                (void)snprintf(rgb, sizeof(rgb), "(r: %u, g: %u, b: %u)",
                               (unsigned)(named->rgb >> 16 & 0xff),
                               (unsigned)(named->rgb >> 8 & 0xff), (unsigned)(named->rgb & 0xff));
                visual_text(state, s, rgb);
                return;
            }
            if (visual_at(state, index, &kind, &bytes, &length))
            {
                (void)visual_error(state, "A visual stands in a body, not in an option");
            }
            /* doc.text("Methods") is that literal text, `"Methods"`: a string input's value
             * (LANGUAGE §3), where a Lua string is a name. */
            lua_getfield(state, LUA_REGISTRYINDEX, "litryn.text");
            lua_pushvalue(state, index);
            lua_rawget(state, -2);
            if (lua_type(state, -1) == LUA_TSTRING)
            {
                bytes = lua_tolstring(state, -1, &length);
                visual_string(state, s, bytes, length);
                lua_pop(state, 2);
                return;
            }
            lua_pop(state, 2);
            break;
        default:
            break;
    }
    (void)visual_error(state, "This option's value is no value a visual takes");
}

/* The spelling's pieces as one string, on the stack. */
static void visual_join(lua_State *state, const visual_spelling *s)
{
    lua_pushliteral(state, "");
    for (int i = 1; i <= s->count;)
    {
        int batch = 0;
        while (batch < 32 && i <= s->count)
        {
            lua_rawgeti(state, s->pieces, i++);
            ++batch;
        }
        lua_concat(state, batch + 1);
    }
}

/* doc.<command>{options…, body = …}: upvalue 1 the command's name, upvalue 2 its kind. */
static int visual_call(lua_State *state)
{
    begin_native(state, LITRYN_LUAJIT_OP_VISUAL);
    const char *command = lua_tostring(state, lua_upvalueindex(1));
    const int kind = (int)lua_tointeger(state, lua_upvalueindex(2));
    const bool close = !strcmp(command, "close");
    if (lua_gettop(state) > 1 || (lua_gettop(state) == 1 && lua_type(state, 1) != LUA_TTABLE) ||
        (!close && lua_gettop(state) == 0))
    {
        return visual_error(state, close ? "doc.close() takes nothing"
                                         : "A visual constructor takes one table of options");
    }
    if (lua_gettop(state) == 0)
    {
        lua_newtable(state);
    }
    lua_newtable(state);
    visual_spelling s = {.pieces = lua_gettop(state)};
    if (kind == VISUAL_USE)
    {
        /* doc.place{'name', …}: the artwork's name first, checked as a name; in a library's
         * Lua the library's own artwork when it declares one by that name, as its colours are,
         * else the document's. */
        lua_rawgeti(state, 1, 1);
        size_t length = 0;
        const char *name =
            lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &length) : NULL;
        if (!name || !visual_name(name, length))
        {
            return visual_error(state, "doc.place names an artwork first: doc.place{'name', …}");
        }
        command = name; /* Alive while its table is. */
        lua_pop(state, 1);
    }
    visual_text(state, &s, "\\");
    const evaluation *own = environment(state);
    for (size_t i = 0; kind == VISUAL_USE && own->request->style_qualifier &&
                       i < own->request->library_artworks.count;
         ++i)
    {
        if (!strcmp(command, library_name(own->request->library_artworks.first,
                                          own->request->library_artworks.stride, i)))
        {
            visual_text(state, &s, own->request->style_qualifier);
            visual_text(state, &s, ".");
            break;
        }
    }
    visual_text(state, &s, command);
    /* Its options, sorted, then its body; `file`, an image's subject, first. */
    size_t count = 0;
    bool has_body = false;
    const char **keys = visual_keys(state, 1, kind == VISUAL_USE, &has_body,
                                    "A visual's options are named", &count);
    if (close && (count || has_body))
    {
        return visual_error(state, "doc.close() takes nothing");
    }
    if (count > 1)
    {
        qsort(keys, count, sizeof(*keys), option_order);
    }
    for (size_t i = 0; i < count; ++i)
    {
        const size_t length = strlen(keys[i]);
        if (!visual_name(keys[i], length) || strchr(keys[i], '.'))
        {
            return visual_error(state, "A visual's option is named as source names it");
        }
        const char *option = hyphenated(state, keys[i], length);
        visual_text(state, &s, i ? ", " : "(");
        if (strcmp(option, "file") || strcmp(command, "image"))
        {
            visual_text(state, &s, option);
            visual_text(state, &s, ": ");
        }
        lua_getfield(state, 1, keys[i]);
        /* A use's input (LANGUAGE §12 "Inputs": any option but a use's own) is read as its
         * artwork reads it, a colour or paint among them: a name of the library's own is spelled
         * qualified, as a fill's is. */
        static const char *const use_options[] = {"x",        "y",        "anchor",   "layer",
                                                  "style",    "alt",      "rotation", "wrap",
                                                  "wrap-gap", "wrap-side"};
        bool input = kind == VISUAL_USE;
        for (size_t k = 0; input && k < sizeof(use_options) / sizeof(*use_options); ++k)
        {
            input = strcmp(option, use_options[k]) != 0;
        }
        visual_value(state, &s, lua_gettop(state), input ? "paint" : option, 0);
        lua_pop(state, 2);
    }
    if (count)
    {
        visual_text(state, &s, ")");
    }
    const bool bodied = kind == VISUAL_GROUP || kind == VISUAL_PATH;
    if (has_body != bodied)
    {
        return visual_error(state, bodied ? "This visual's body is its children: body = {…}"
                                          : "This visual takes no body");
    }
    if (bodied)
    {
        /* One visual, or a list of them; a \\path's are its segments, which stand nowhere else. */
        lua_getfield(state, 1, "body");
        const int body = lua_gettop(state);
        int child_kind;
        const char *bytes;
        size_t length;
        const bool single = visual_at(state, body, &child_kind, &bytes, &length);
        if (!single && lua_type(state, body) != LUA_TTABLE)
        {
            return visual_error(state, "A visual's body is a visual or a list of them");
        }
        const size_t n = single ? 1 : lua_objlen(state, body);
        visual_text(state, &s, "{");
        for (size_t i = 1; i <= n; ++i)
        {
            if (!single)
            {
                lua_rawgeti(state, body, (int)i);
            }
            if (!visual_at(state, single ? body : lua_gettop(state), &child_kind, &bytes,
                           &length) ||
                (child_kind == VISUAL_SEGMENT) != (kind == VISUAL_PATH))
            {
                return visual_error(state,
                                    kind == VISUAL_PATH
                                        ? "A path's body holds doc.move, doc.to and doc.close"
                                        : "This body holds visuals: shapes, images and groups");
            }
            visual_text(state, &s, i == 1 ? "" : " ");
            visual_put(state, &s, bytes, length);
            if (!single)
            {
                lua_pop(state, 1);
            }
        }
        visual_text(state, &s, "}");
        lua_pop(state, 1);
    }
    else if (!count)
    {
        /* `()` ends a command without options (LANGUAGE §12 "Tokens"), whatever a script puts
         * after its spelling. */
        visual_text(state, &s, "()");
    }
    visual_join(state, &s);
    size_t length = 0;
    const char *spelled = lua_tolstring(state, -1, &length);
    if (length > environment(state)->request->limits.result_bytes)
    {
        return visual_error(state, "This visual is larger than a result may be");
    }
    unsigned char *payload = lua_newuserdata(state, length + 1);
    payload[0] = (unsigned char)kind;
    memcpy(payload + 1, spelled, length);
    lua_getfield(state, LUA_REGISTRYINDEX, "litryn.visual");
    (void)lua_setmetatable(state, -2);
    environment(state)->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* A `returns: visual` command's result: one visual, left on the stack as its spelling. */
static bool visual_result(lua_State *state)
{
    int kind;
    const char *bytes;
    size_t length;
    if (lua_gettop(state) != 1 || !visual_at(state, 1, &kind, &bytes, &length) ||
        kind == VISUAL_SEGMENT)
    {
        static const char message[] =
            "This command returns a visual: a shape, an image or a group from a doc constructor";
        diagnose(environment(state), message, sizeof(message) - 1);
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_RETURN_TYPE);
        return false;
    }
    lua_pushlstring(state, bytes, length);
    lua_replace(state, 1);
    return true;
}

/* doc.figure{…} (LANGUAGE §8, §9): `\\figure(id, kind, numbering, start, anchor, align, span,
 * style){picture \\caption{…}}`. Its body, `body = {…}` beside its options or the table's own
 * list, holds at most one visual (doc.image, doc.group or doc.place) and one doc.caption, in the
 * order written, so a caption written first is set above the picture. The picture is held as its
 * source spelling, which typography reads with the source readers. */
static int figure_call(lua_State *state)
{
    evaluation *e = environment(state);
    if (!plain_table(state))
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    setting_list settings = {0};
    size_t numbered = 0;
    bool has_body = false;
    lua_pushnil(state);
    while (lua_next(state, 1))
    {
        table_visit(state);
        if (lua_type(state, -2) == LUA_TNUMBER)
        {
            ++numbered;
            lua_pop(state, 1);
            continue;
        }
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        size_t length = 0;
        char spelled[LITRYN_CONTENT_SETTING_KEY_BYTES];
        const char *key = option_key(state, spelled, &length);
        if (key_is(key, length, "body"))
        {
            has_body = true;
        }
        else
        {
            litryn_content_setting *s = settings_add(state, &settings, key, length);
            setting_value(state, lua_gettop(state), s->key, s, true);
        }
        lua_pop(state, 1);
    }
    /* Its parts: `body`, one part or a list of them, or the table's own dense list. */
    int list = 1;
    size_t parts = numbered;
    int kind;
    const char *bytes;
    size_t length;
    if (has_body)
    {
        lua_getfield(state, 1, "body");
        list = lua_gettop(state);
        litryn_content_handle single;
        const bool one =
            visual_at(state, list, &kind, &bytes, &length) || content_at(state, list, &single);
        if (!one && !plain_table_at(state, list))
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        parts = one ? 1 : lua_objlen(state, list);
        if (one)
        {
            lua_newtable(state);
            lua_pushvalue(state, list);
            lua_rawseti(state, -2, 1);
            lua_replace(state, list);
        }
    }
    if (numbered != (has_body ? 0 : lua_objlen(state, 1)) || parts > 2)
    {
        return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
    }
    litryn_content_handle children[2] = {{0}, {0}};
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < parts && status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT; ++i)
    {
        lua_rawgeti(state, list, (int)i + 1);
        if (visual_at(state, -1, &kind, &bytes, &length))
        {
            litryn_content_handle text = {0};
            status = litryn_content_text(e->builder, (const unsigned char *)bytes, length, &outcome,
                                         &text);
            if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
            {
                status = litryn_content_native(e->builder, LITRYN_CONTENT_VISUAL, &text, 1, NULL, 0,
                                               &outcome, &children[i]);
            }
        }
        else if (!content_at(state, -1, &children[i]))
        {
            return content_error(state, LITRYN_CONTENT_INVALID_INPUT);
        }
        lua_pop(state, 1);
    }
    litryn_content_handle result = {0};
    if (status == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        status = litryn_content_native(e->builder, LITRYN_CONTENT_FIGURE, children, parts,
                                       settings.settings, settings.count, &outcome, &result);
    }
    settings_close(state, &settings);
    content_status(state, status, outcome);
    push_content(state, result);
    e->result->view.operation = LITRYN_LUAJIT_OP_NONE;
    return 1;
}

/* Whether the Lua value at `index` is one a `returns:` of `type` admits, besides a number's: a
 * string a Lua string; a boolean a Lua boolean; a word a Lua string that is a name; a colour or a
 * paint a name, an RGB record or a colour input; an outline a name or an outline input; a list a
 * table or a list's name. */
static bool spelled_kind(lua_State *state, int index, litryn_command_type type)
{
    const int lua = lua_type(state, index);
    const named_value *named = named_at(state, index);
    switch (type)
    {
        case LITRYN_COMMAND_STRING:
            return lua == LUA_TSTRING;
        case LITRYN_COMMAND_BOOLEAN:
            return lua == LUA_TBOOLEAN;
        case LITRYN_COMMAND_SYMBOL:
        {
            size_t length = 0;
            const char *bytes = lua == LUA_TSTRING ? lua_tolstring(state, index, &length) : NULL;
            return bytes && visual_name(bytes, length) && !memchr(bytes, '.', length);
        }
        case LITRYN_COMMAND_COLOR:
        case LITRYN_COMMAND_PAINT:
            return lua == LUA_TSTRING || lua == LUA_TTABLE ||
                   (named && named->type != LITRYN_COMMAND_GEOMETRY);
        case LITRYN_COMMAND_GEOMETRY:
            return lua == LUA_TSTRING || (named && named->type == LITRYN_COMMAND_GEOMETRY);
        case LITRYN_COMMAND_LIST:
            return lua == LUA_TSTRING || lua == LUA_TTABLE;
        default:
            return false;
    }
}

/* A command returning a value (LANGUAGE §9 "Results") gives one of the kind it declares: a number
 * a Lua number (exported as NUMBER, with the view's quantity its nearest nine-digit decimal, a
 * whole one for `integer`), a length, percentage or angle its exact object. A value of any other
 * kind leaves Lua as its source spelling, which the graph reads where the call stands as a visual's
 * is read: a string quoted, a name checked as one (a library's own value qualified, as its
 * visuals' are), an RGB colour a record, a list `[…]`. Another kind is an error at the call. The
 * value, or its spelling, is left on the stack for export. */
static bool value_result(lua_State *state, litryn_command_manifest_entry entry)
{
    litryn_quantity q = {0};
    bool admitted = false;
    const litryn_quantity_kind kinds[] = {LITRYN_QUANTITY_SCALAR, LITRYN_QUANTITY_LENGTH,
                                          LITRYN_QUANTITY_RATIO, LITRYN_QUANTITY_ANGLE};
    if (lua_gettop(state) != 1)
    {
        admitted = false;
    }
    else if (entry.result >= LITRYN_COMMAND_SCALAR && entry.result <= LITRYN_COMMAND_ANGLE)
    {
        const litryn_quantity_kind kind = kinds[entry.result - LITRYN_COMMAND_SCALAR];
        if (kind == LITRYN_QUANTITY_SCALAR && lua_type(state, 1) == LUA_TNUMBER)
        {
            admitted = isfinite(lua_tonumber(state, 1)) &&
                       number_decimal(lua_tonumber(state, 1), &q) == LITRYN_QUANTITY_EVALUATED;
        }
        else
        {
            admitted =
                lua_type(state, 1) == LUA_TUSERDATA && quantity_at(state, 1, &q) && q.kind == kind;
        }
        admitted = admitted && (!entry.result_integer || q.as.scalar.denominator == 1);
        /* A number stays a Lua number on the stack; the view's quantity holds its exact value. */
        environment(state)->result->view.quantity = q;
    }
    else if (spelled_kind(state, 1, entry.result))
    {
        lua_newtable(state);
        visual_spelling s = {.pieces = lua_gettop(state)};
        /* A string is quoted (as `alt` is); a word is never a library's name. */
        visual_value(state, &s, 1,
                     entry.result == LITRYN_COMMAND_STRING   ? "alt"
                     : entry.result == LITRYN_COMMAND_SYMBOL ? ""
                                                             : "paint",
                     0);
        visual_join(state, &s);
        size_t length = 0;
        (void)lua_tolstring(state, -1, &length);
        if (length > environment(state)->request->limits.result_bytes)
        {
            (void)visual_error(state, "This value is larger than a result may be");
        }
        lua_replace(state, 1);
        lua_settop(state, 1);
        admitted = true;
    }
    if (!admitted)
    {
        static const char message[] =
            "This command's result is not the value its returns: declares";
        diagnose(environment(state), message, sizeof(message) - 1);
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_RETURN_TYPE);
        return false;
    }
    return true;
}

static int push_arguments(lua_State *state)
{
    evaluation *e = environment(state);
    const litryn_command_binding *binding =
        e->command->bound != NULL ? e->command->bound : e->result->view.invocation.binding.result;
    const size_t count = litryn_command_binding_count(binding);
    if (count > INT_MAX - 8 || !lua_checkstack(state, (int)count + 8))
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        registry_status(state, litryn_command_binding_input(binding, i, &field, &input));
        if (input.presence == LITRYN_COMMAND_ABSENT)
        {
            lua_pushnil(state);
        }
        /* Lua has no Symbol type: a Symbol arrives as a String holding its name. */
        else if (field.type == LITRYN_COMMAND_STRING || field.type == LITRYN_COMMAND_SYMBOL)
        {
            lua_pushlstring(state, (const char *)input.value.as.string.data,
                            input.value.as.string.length);
        }
        else if (field.type == LITRYN_COMMAND_BOOLEAN)
        {
            lua_pushboolean(state, input.value.as.boolean);
        }
        else if (field.type == LITRYN_COMMAND_COLOR || field.type == LITRYN_COMMAND_PAINT ||
                 field.type == LITRYN_COMMAND_GEOMETRY)
        {
            push_named(state, field.type, input.value);
        }
        else if (field.type == LITRYN_COMMAND_LIST)
        {
            push_list(state, input.value.as.string);
        }
        else if (field.type == LITRYN_COMMAND_CONTENT)
        {
            ensure_builder(state);
            litryn_content_handle handle;
            litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
            const litryn_result status = litryn_command_content_input(
                e->builder, binding, i, call_source(e), call_authored(e), &outcome, &handle);
            content_status(state, status, outcome);
            push_content(state, handle);
        }
        else
        {
            /* A number arrives as a Lua number, a length or percentage as an exact object. */
            push_quantity(state, input.value.as.quantity);
        }
        ++e->result->view.work.inputs_marshaled;
    }
    return (int)count;
}

typedef struct chunk_reader
{
    const char *parts[2];
    size_t lengths[2], at;
} chunk_reader;

static const char *read_chunk(lua_State *state, void *user, size_t *size)
{
    chunk_reader *reader = user;
    (void)state;
    while (reader->at < 2 && reader->lengths[reader->at] == 0)
    {
        ++reader->at;
    }
    if (reader->at == 2)
    {
        *size = 0;
        return NULL;
    }
    *size = reader->lengths[reader->at];
    return reader->parts[reader->at++];
}

static const char return_prefix[] = "return ";

/* Copies the called command's body behind a preamble naming its inputs as locals, on the body's
 * first line so Lua's line numbers stay the body's. */
static bool prepare_body(lua_State *state, litryn_command_manifest_entry entry, size_t *preamble)
{
    evaluation *e = environment(state);
    litryn_luajit_view *v = &e->result->view;
    const size_t count = litryn_command_signature_count(entry.signature);
    size_t names = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_command_field f;
        registry_status(state, litryn_command_signature_field(entry.signature, i, &f));
        names += f.name.length + 1;
    }
    if (entry.body.length > e->request->limits.payload_bytes)
    {
        v->outcome = LITRYN_LUAJIT_PAYLOAD_LIMIT;
        return false;
    }
    /* "local " then each name and its separator (',' or the final '='), then "...;". */
    *preamble = count == 0 ? 0 : sizeof("local ...;") - 1 + names;
    const size_t total = *preamble + sizeof(return_prefix) - 1 + entry.body.length;
    void *memory = NULL;
    registry_status(state, allocate_output(e, total, &memory));
    e->body = memory;
    e->body_length = total;
    unsigned char *at = e->body;
    if (count != 0)
    {
        memcpy(at, "local ", 6);
        at += 6;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_command_field f;
            registry_status(state, litryn_command_signature_field(entry.signature, i, &f));
            for (size_t j = 0; j < f.name.length; ++j)
            {
                *at++ = f.name.data[j] == '-' ? '_' : f.name.data[j];
            }
            *at++ = i + 1 == count ? '=' : ',';
        }
        memcpy(at, "...;", 4);
        at += 4;
    }
    memcpy(at, return_prefix, sizeof(return_prefix) - 1);
    at += sizeof(return_prefix) - 1;
    registry_status(state, litryn_authored_result_copy_origin(e->request->authored, &entry.body,
                                                              e->request->source_id,
                                                              e->request->source, at));
    e->chunk = at;
    e->chunk_length = entry.body.length;
    e->chunk_origin = entry.body;
    v->work.source_bytes += entry.body.length;
    if (!litryn_lua_language_admits(e->chunk, e->chunk_length))
    {
        static const char message[] =
            "Expected portable Lua 5.1 source; extension or binary input refused";
        v->outcome = LITRYN_LUAJIT_COMPILE_ERROR;
        diagnose(e, message, sizeof(message) - 1);
        return false;
    }
    return true;
}

/* Code that is one Lua expression returns it, as the Lua prompt does; otherwise it is
 * statements that use `return`. */
static bool load_body(lua_State *state, size_t preamble)
{
    evaluation *e = environment(state);
    const size_t prefix = sizeof(return_prefix) - 1;
    chunk_reader expression = {.parts = {(const char *)e->body}, .lengths = {e->body_length}};
    if (lua_load(state, read_chunk, &expression, "=litryn-command") == 0)
    {
        return true;
    }
    lua_pop(state, 1);
    chunk_reader statements = {
        .parts = {(const char *)e->body, (const char *)e->body + preamble + prefix},
        .lengths = {preamble, e->body_length - preamble - prefix}};
    if (lua_load(state, read_chunk, &statements, "=litryn-command") == 0)
    {
        return true;
    }
    e->result->view.outcome = LITRYN_LUAJIT_COMPILE_ERROR;
    lua_diagnostic(e, state);
    return false;
}

static litryn_result publish_registrations(evaluation *e);
static void publish_manifest(lua_State *state);

/* The helper setup is on the stack. It runs first and its globals stay; then the call binds
 * to its declaration's signature and the declaration's body runs with the inputs. */
static bool invoke_registered(lua_State *state)
{
    evaluation *e = environment(state);
    litryn_luajit_view *v = &e->result->view;
    v->invocation.phase = LITRYN_LUAJIT_SETUP_PHASE;
    seed_registry(state);
    (void)lua_sethook(state, instruction_hook, LUA_MASKCOUNT, 1);
    v->outcome = LITRYN_LUAJIT_RUNTIME_ERROR;
    ++v->work.setup_executions;
    if (lua_pcall(state, 0, LUA_MULTRET, 0) != 0)
    {
        if (!e->native_failure && v->outcome != LITRYN_LUAJIT_INSTRUCTION_LIMIT)
        {
            lua_diagnostic(e, state);
        }
        return false;
    }
    if (lua_gettop(state) != 0)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_SETUP_ARITY);
        return false;
    }
    e->sealed = true;
    publish_manifest(state);
    registry_status(state, publish_registrations(e));
    if (v->outcome == LITRYN_LUAJIT_COMMAND_ERROR)
    {
        return false;
    }
    if (e->prepared != NULL)
    {
        const litryn_luajit_command_info *p = &e->prepared->view.invocation;
        if (p->manifest_length != v->invocation.manifest_length ||
            memcmp(p->manifest, v->invocation.manifest, p->manifest_length) != 0)
        {
            (void)command_error(state, LITRYN_LUAJIT_COMMAND_ENVIRONMENT);
            return false;
        }
    }
    if (e->prepare)
    {
        v->outcome = LITRYN_LUAJIT_PREPARED;
        return false; /* No value export. */
    }
    v->invocation.phase = LITRYN_LUAJIT_BIND_PHASE;
    const size_t selected = registration_find(state, e->call_name);
    if (selected == SIZE_MAX)
    {
        static const char message[] = "No command has this name";
        diagnose(e, message, sizeof(message) - 1);
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME);
        return false;
    }
    const registration record = ((const registration *)e->registrations.data)[selected];
    v->invocation.selected = selected;
    const bool library_call = e->command->call.source != NULL;
    const litryn_command_bind_request request = {
        .source = call_source(e),
        .authored = call_authored(e),
        .source_id = library_call ? e->command->call.source_id : e->request->source_id,
        .revision = library_call ? e->command->call.revision : e->request->revision,
        .source_length = library_call ? e->command->call.source_length : e->request->source_length,
        .invocation = e->command->invocation,
        .name = e->call_name,
        .qualified = library_call && e->command->call.qualified,
        .signature = record.signature,
        .identity = e->command->identity,
        .version = selected,
        .limits = e->command->binding,
        .names = e->command->names,
        .values = e->command->values};
    if (e->command->bound != NULL)
    {
        v->invocation.binding = (litryn_command_report){.outcome = LITRYN_COMMAND_BOUND};
    }
    else
    {
        registry_status(
            state, litryn_command_bind(e->result->allocator, &request, &v->invocation.binding));
    }
    if (v->invocation.binding.outcome != LITRYN_COMMAND_BOUND)
    {
        /* Binding precedes the body: name the field and expected kind. */
        unsigned char message[192];
        const size_t explained = litryn_command_explain(record.signature, &v->invocation.binding,
                                                        message, sizeof(message));
        diagnose(e, (const char *)message, explained);
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_BINDING);
        return false;
    }
    ensure_builder(state);
    const litryn_content_command provenance = {.identity = e->command->identity,
                                               .invocation = e->command->invocation,
                                               .whole = v->invocation.whole,
                                               .name = v->invocation.name,
                                               .header = v->invocation.header,
                                               .selected = selected,
                                               .definitions = v->invocation.registrations,
                                               .definition_count =
                                                   v->invocation.registration_count};
    const litryn_result attached = litryn_content_builder_command(e->builder, &provenance);
    content_status(state, attached == LITRYN_ERROR_LIMIT ? LITRYN_OK : attached,
                   attached == LITRYN_ERROR_LIMIT ? LITRYN_CONTENT_STORAGE_LIMIT
                                                  : LITRYN_CONTENT_BUILT);
    v->invocation.phase = LITRYN_LUAJIT_CALLBACK_PHASE;
    litryn_command_manifest_entry entry;
    registry_status(state,
                    litryn_command_manifest_entry_at(e->command->declared, selected, &entry));
    if (!entry.has_body)
    {
        /* Document evaluation refuses this natively; a direct call gets the same answer. */
        static const char message[] =
            "A value: command has no Lua body; it stands in an option value";
        diagnose(e, message, sizeof(message) - 1);
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_RETURN_TYPE);
        return false;
    }
    size_t preamble = 0;
    if (!prepare_body(state, entry, &preamble) || !load_body(state, preamble))
    {
        return false;
    }
    const int arguments = push_arguments(state);
    v->outcome = LITRYN_LUAJIT_RUNTIME_ERROR;
    ++v->work.callback_executions;
    if (lua_pcall(state, arguments, LUA_MULTRET, 0) != 0)
    {
        if (!e->native_failure && v->outcome != LITRYN_LUAJIT_INSTRUCTION_LIMIT)
        {
            lua_diagnostic(e, state);
        }
        return false;
    }
    if (entry.returns == LITRYN_COMMAND_RETURNS_VALUE)
    {
        return value_result(state, entry);
    }
    if (entry.returns == LITRYN_COMMAND_RETURNS_VISUAL)
    {
        return visual_result(state);
    }
    if (lua_gettop(state) == 1 && lua_type(state, 1) == LUA_TSTRING)
    {
        /* A returned string is plain text, never markup. */
        lua_pushinteger(state, LITRYN_LUAJIT_OP_TEXT);
        lua_pushcclosure(state, content_call, 1);
        lua_insert(state, 1);
        lua_call(state, 1, 1);
    }
    if (lua_gettop(state) == 1)
    {
        litryn_content_handle handle;
        if (!content_at(state, 1, &handle))
        {
            (void)command_error(state, LITRYN_LUAJIT_COMMAND_RETURN_TYPE);
            return false;
        }
    }
    return true;
}

static void install_quantities(lua_State *state)
{
    /* A number is a Lua number and lengths' units are constants (LANGUAGE §9),
     * so doc has only these quantity functions: a percentage and an angle from a number, and a
     * quantity's kind. */
    static const char *const names[] = {"percent", "kind",  "deg",  "__add", "__sub", "__mul",
                                        "__div",   "__unm", "__eq", "__lt",  "__le"};
    lua_newtable(state); /* quantity metatable */
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_newtable(state); /* private namespace backing */
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        lua_pushinteger(state, (lua_Integer)(LITRYN_LUAJIT_OP_PERCENT + i));
        lua_pushcclosure(state, quantity_call, 1);
        lua_setfield(state, i < 3 ? -2 : -3, names[i]);
        ++environment(state)->result->view.work.native_bindings;
    }
    lua_pushvalue(state, -2);
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.quantity");
    lua_newtable(state);
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.content");
    /* doc.text's values, each with its string, weakly: a visual's option spells one as that
     * literal text (visual_value). */
    lua_newtable(state);
    lua_newtable(state);
    lua_pushliteral(state, "k");
    lua_setfield(state, -2, "__mode");
    (void)lua_setmetatable(state, -2);
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.text");
    lua_newtable(state); /* A visual's metatable: opaque and read-only. */
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.visual");
    lua_newtable(state); /* An `fr` share's metatable: no arithmetic, read-only. */
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.fr");
    lua_newtable(state); /* Values kept reachable for the evaluation (anchor). */
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.anchored");
    lua_newtable(state); /* A colour, paint or outline input's: its spelling, read-only. */
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_pushcfunction(state, readonly);
    lua_setfield(state, -2, "__newindex");
    lua_pushcfunction(state, named_text);
    lua_setfield(state, -2, "__tostring");
    lua_pushcfunction(state, named_equal);
    lua_setfield(state, -2, "__eq");
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.named");
    static const char *const content_names[] = {"text", "content", "strong",
                                                "emph", "strike",  "format"};
    for (size_t i = 0; i < sizeof(content_names) / sizeof(content_names[0]); ++i)
    {
        lua_pushinteger(state, (lua_Integer)(LITRYN_LUAJIT_OP_TEXT + i));
        lua_pushcclosure(state, content_call, 1);
        lua_setfield(state, -2, content_names[i]);
        ++environment(state)->result->view.work.native_bindings;
    }
    static const char *const short_forms[] = {"underline", "color"};
    for (size_t i = 0; i < sizeof(short_forms) / sizeof(*short_forms); ++i)
    {
        lua_pushinteger(state, LITRYN_LUAJIT_OP_STYLE);
        lua_pushinteger(state, (lua_Integer)i + 1);
        lua_pushcclosure(state, content_call, 2);
        lua_setfield(state, -2, short_forms[i]);
        ++environment(state)->result->view.work.native_bindings;
    }
    lua_pushinteger(state, LITRYN_LUAJIT_OP_HEADING);
    lua_pushcclosure(state, content_call, 1);
    lua_setfield(state, -2, "heading");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushinteger(state, LITRYN_LUAJIT_OP_BLOCK);
    lua_pushcclosure(state, content_call, 1);
    lua_setfield(state, -2, "block");
    ++environment(state)->result->view.work.native_bindings;
    static const char *const vocabulary[] = {"list",    "item",  "link", "ref", "figure",
                                             "caption", "table", "row",  "cell"};
    for (size_t i = 0; i < sizeof(vocabulary) / sizeof(vocabulary[0]); ++i)
    {
        lua_pushinteger(state, (lua_Integer)LITRYN_LUAJIT_OP_LIST + (lua_Integer)i);
        lua_pushcclosure(state, content_call, 1);
        lua_setfield(state, -2, vocabulary[i]);
        ++environment(state)->result->view.work.native_bindings;
    }
    lua_pushinteger(state, LITRYN_LUAJIT_OP_FORWARD);
    lua_pushcclosure(state, content_call, 1);
    lua_setfield(state, -2, "forward");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushinteger(state, LITRYN_LUAJIT_OP_PAGE_NUMBER);
    lua_pushcclosure(state, content_call, 1);
    lua_setfield(state, -2, "page_number");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushcfunction(state, fr_call);
    lua_setfield(state, -2, "fr");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushcfunction(state, decimal_call);
    lua_setfield(state, -2, "decimal");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushcfunction(state, nobreak_call);
    lua_setfield(state, -2, "nobreak");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushinteger(state, LITRYN_CONTENT_VERB);
    lua_pushcclosure(state, literal_call, 1);
    lua_setfield(state, -2, "verb");
    lua_pushinteger(state, LITRYN_CONTENT_VERBATIM);
    lua_pushcclosure(state, literal_call, 1);
    lua_setfield(state, -2, "verbatim");
    /* Inline maths, `\\( … \\)`, has no command name: doc.math(notation) is its constructor. */
    lua_pushinteger(state, LITRYN_CONTENT_MATH);
    lua_pushcclosure(state, literal_call, 1);
    lua_setfield(state, -2, "math");
    lua_pushcfunction(state, equation_call);
    lua_setfield(state, -2, "equation");
    lua_pushinteger(state, LITRYN_CONTENT_SPACE);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "space");
    lua_pushinteger(state, LITRYN_CONTENT_NEWLINE);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "newline");
    environment(state)->result->view.work.native_bindings += 6;
    /* `\\tab`, `\\page-count` and `\\endnotes`, which take nothing (LANGUAGE §3). */
    lua_pushinteger(state, LITRYN_CONTENT_TAB);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "tab");
    lua_pushinteger(state, LITRYN_CONTENT_PAGE_COUNT);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "page_count");
    lua_pushinteger(state, LITRYN_CONTENT_TODAY);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "today");
    ++environment(state)->result->view.work.native_bindings;
    lua_pushinteger(state, LITRYN_CONTENT_QUOTE);
    lua_pushcclosure(state, scope_call, 1);
    lua_setfield(state, -2, "quote");
    lua_pushcfunction(state, contents_call);
    lua_setfield(state, -2, "contents");
    lua_pushinteger(state, LITRYN_CONTENT_FOOTNOTE);
    lua_pushcclosure(state, scope_call, 1);
    lua_setfield(state, -2, "footnote");
    lua_pushinteger(state, LITRYN_CONTENT_ENDNOTE);
    lua_pushcclosure(state, scope_call, 1);
    lua_setfield(state, -2, "endnote");
    lua_pushinteger(state, LITRYN_CONTENT_ENDNOTES);
    lua_pushcclosure(state, space_call, 1);
    lua_setfield(state, -2, "endnotes");
    environment(state)->result->view.work.native_bindings += 7;
    lua_pushcfunction(state, show_call);
    lua_setfield(state, -2, "show");
    ++environment(state)->result->view.work.native_bindings;

    /* The visual constructors (LANGUAGE §5 "Visual composition"). */
    static const struct
    {
        const char *lua, *command;
        int kind;
    } visuals[] = {{"rectangle", "rectangle", VISUAL_LEAF},
                   {"ellipse", "ellipse", VISUAL_LEAF},
                   {"line", "line", VISUAL_LEAF},
                   {"image", "image", VISUAL_LEAF},
                   {"path", "path", VISUAL_PATH},
                   {"group", "group", VISUAL_GROUP},
                   {"union", "union", VISUAL_GROUP},
                   {"intersect", "intersect", VISUAL_GROUP},
                   {"subtract", "subtract", VISUAL_GROUP},
                   {"move", "move", VISUAL_SEGMENT},
                   {"to", "to", VISUAL_SEGMENT},
                   {"close", "close", VISUAL_SEGMENT},
                   {"place", NULL, VISUAL_USE}};

    for (size_t i = 0; i < sizeof(visuals) / sizeof(*visuals); ++i)
    {
        lua_pushstring(state, visuals[i].command ? visuals[i].command : "");
        lua_pushinteger(state, visuals[i].kind);
        lua_pushcclosure(state, visual_call, 2);
        lua_setfield(state, -2, visuals[i].lua);
        ++environment(state)->result->view.work.native_bindings;
    }
    lua_pushvalue(state, -1);
    lua_setfield(state, LUA_REGISTRYINDEX, "litryn.doc"); /* diagnose_call */
    push_namespace(state, lua_gettop(state));
    lua_setglobal(state, "doc");
    lua_pop(state, 2);

    /* Lua's own iteration, in a fixed order, and its exact maths (LANGUAGE §9). */
    lua_pushcfunction(state, pairs_call);
    lua_setglobal(state, "pairs");
    lua_pushcfunction(state, ipairs_call);
    lua_setglobal(state, "ipairs");
    lua_newtable(state);
    static const char *const maths[] = {"floor", "ceil", "abs", "sqrt", "fmod", "min", "max"};
    for (size_t i = 0; i < sizeof(maths) / sizeof(*maths); ++i)
    {
        lua_pushinteger(state, (lua_Integer)i);
        lua_pushcclosure(state, math_call, 1);
        lua_setfield(state, -2, maths[i]);
    }
    lua_pushnumber(state, HUGE_VAL);
    lua_setfield(state, -2, "huge");
    lua_pushnumber(state, 3.141592653589793);
    lua_setfield(state, -2, "pi");
    push_namespace(state, lua_gettop(state));
    lua_setglobal(state, "math");
    lua_pop(state, 1);

    /* Units are constants: `3 * mm` is an exact length. `in` is a Lua keyword, hence `inch`. */
    static const struct
    {
        const char *name;
        litryn_quantity_unit unit;
    } units[] = {{"mm", LITRYN_QUANTITY_MM}, {"pt", LITRYN_QUANTITY_PT},
                 {"cm", LITRYN_QUANTITY_CM}, {"pc", LITRYN_QUANTITY_PC},
                 {"em", LITRYN_QUANTITY_EM}, {"inch", LITRYN_QUANTITY_INCH}};

    litryn_quantity one;
    litryn_quantity_outcome outcome;
    (void)litryn_quantity_scalar(1, 1, false, &outcome, &one);
    for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); ++i)
    {
        litryn_quantity unit;
        if (litryn_quantity_from_unit(one, units[i].unit, &outcome, &unit) != LITRYN_OK ||
            outcome != LITRYN_QUANTITY_EVALUATED)
        {
            (void)native_error(state, LITRYN_QUANTITY_INVALID_VALUE);
        }
        push_quantity(state, unit);
        lua_setglobal(state, units[i].name);
    }
}

static int protected_run(lua_State *state)
{
    evaluation *e = lua_touserdata(state, 1);
    litryn_luajit_view *v = &e->result->view;
    lua_settop(state, 0);
    if (!lua_checkstack(state, 8))
    {
        v->outcome = LITRYN_LUAJIT_INITIALIZATION_FAILED;
        return 0;
    }
#ifndef LITRYN_LUA51
    if (!luaJIT_setmode(state, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF))
    {
        v->outcome = LITRYN_LUAJIT_INITIALIZATION_FAILED;
        return 0;
    }
#endif
    v->work.jit_disabled = true;
    /* Admission rejects binary chunks and dialect extensions before either VM.
     * Loading, GC and setup/export stay under the outer lua_cpcall boundary. */
    if (!litryn_lua_language_admits(e->payload, e->payload_length))
    {
        static const char message[] =
            "Expected portable Lua 5.1 source; extension or binary input refused";
        v->outcome = LITRYN_LUAJIT_COMPILE_ERROR;
        diagnose(e, message, sizeof(message) - 1);
        return 0;
    }
    if (lua_load(state, read_payload, e, "=litryn-island") != 0)
    {
        v->outcome = LITRYN_LUAJIT_COMPILE_ERROR;
        lua_diagnostic(e, state);
        return 0;
    }
    if (e->request->mode == LITRYN_LUAJIT_COMPILE)
    {
        v->outcome = LITRYN_LUAJIT_COMPILED;
        return 0;
    }
    install_quantities(state);
    if (e->command != NULL)
    {
        if (!invoke_registered(state))
        {
            return 0;
        }
    }
    else
    {
        if (!lua_checkstack(state, (int)e->request->input_count + 8))
        {
            v->outcome = LITRYN_LUAJIT_INITIALIZATION_FAILED;
            return 0;
        }
        for (size_t i = 0; i < v->dependency_count; ++i)
        {
            const litryn_luajit_dependency *input = &v->dependencies[i];
            if (input->kind == LITRYN_LUAJIT_INPUT_QUANTITY)
            {
                push_quantity(state, input->as.quantity);
            }
            else
            {
                ensure_builder(state);
                litryn_content_binding binding = {.source = e->request->source,
                                                  .authored = e->request->authored,
                                                  .reference = input->as.content};
                litryn_content_handle handle;
                litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
                const litryn_result status =
                    litryn_content_authored(e->builder, &binding, &outcome, &handle);
                content_status(state, status, outcome);
                push_content(state, handle);
            }
            ++v->work.inputs_marshaled;
        }
        (void)lua_sethook(state, instruction_hook, LUA_MASKCOUNT, 1);
        v->outcome = LITRYN_LUAJIT_RUNTIME_ERROR;
        if (lua_pcall(state, (int)e->request->input_count, LUA_MULTRET, 0) != 0)
        {
            if (v->outcome != LITRYN_LUAJIT_INSTRUCTION_LIMIT && !e->native_failure)
            {
                lua_diagnostic(e, state);
            }
            return 0;
        }
    }
    if (lua_gettop(state) != 1)
    {
        v->outcome = LITRYN_LUAJIT_RESULT_ARITY;
        return 0;
    }
    v->outcome = LITRYN_LUAJIT_EVALUATED;
    switch (lua_type(state, 1))
    {
        case LUA_TNIL:
            v->kind = LITRYN_LUAJIT_NIL;
            break;
        case LUA_TBOOLEAN:
            v->kind = LITRYN_LUAJIT_BOOLEAN;
            v->boolean = lua_toboolean(state, 1) != 0;
            break;
        case LUA_TNUMBER:
            v->kind = LITRYN_LUAJIT_NUMBER;
            v->number = lua_tonumber(state, 1);
            if (!isfinite(v->number))
            {
                v->outcome = LITRYN_LUAJIT_NONFINITE_NUMBER;
            }
            break;
        case LUA_TUSERDATA:
        {
            litryn_content_handle handle;
            if (quantity_at(state, 1, &v->quantity))
            {
                v->kind = LITRYN_LUAJIT_QUANTITY;
            }
            else if (content_at(state, 1, &handle))
            {
                litryn_content_value *content = NULL;
                litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
                const litryn_result status =
                    litryn_content_finish(e->builder, handle, &outcome, &content);
                content_status(state, status, outcome);
                v->content = content;
                v->kind = LITRYN_LUAJIT_CONTENT;
            }
            else
            {
                v->outcome = LITRYN_LUAJIT_UNSUPPORTED_RESULT;
            }
            break;
        }
        case LUA_TSTRING:
        {
            v->kind = LITRYN_LUAJIT_BYTES;
            size_t length = 0;
            const char *bytes = lua_tolstring(state, 1, &length);
            if (length > e->request->limits.result_bytes)
            {
                v->outcome = LITRYN_LUAJIT_RESULT_LIMIT;
                break;
            }
            if (length != 0)
            {
                void *copy = NULL;
                e->status = allocate_output(e, length, &copy);
                if (e->status != LITRYN_OK)
                {
                    return 0;
                }
                memcpy(copy, bytes, length);
                v->bytes = copy;
            }
            v->byte_length = length;
            v->work.result_bytes = length;
            break;
        }
        default:
            v->outcome = LITRYN_LUAJIT_UNSUPPORTED_RESULT;
            break;
    }
    return 0;
}

/* An origin's own file is current: the caller's Source, or in a book (a composed result) the
 * Source bound to another of its files, since a setup, a command and its calls may stand in any
 * file of the book (one grant covers the book, LANGUAGE "Books"). */
static litryn_result validate_own(const litryn_authored_result *authored,
                                  const litryn_authored_origin *origin, litryn_source_id source_id,
                                  const litryn_source *source)
{
    litryn_result status =
        litryn_authored_result_validate_source(authored, origin->source_entry, source_id, source);
    if (status == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        const litryn_source *own =
            litryn_authored_result_origin_source(authored, origin, source_id, source);
        status = own != NULL && own != source ? LITRYN_OK : status;
    }
    return status;
}

/* A command call's helper setup is optional: with no root \\lua it is an empty chunk. */
static litryn_result validate_site(const litryn_luajit_request *r, bool optional,
                                   litryn_luajit_view *v)
{
    if (r->revision != litryn_source_revision(r->source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (r->source_length != litryn_source_length(r->source) ||
        (r->page_label_length && !r->page_label))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (optional && !litryn_authored_handle_is_valid(r->site))
    {
        v->outcome = LITRYN_LUAJIT_INITIALIZATION_FAILED;
        return LITRYN_OK;
    }
    litryn_authored_node_info node;
    litryn_result status = litryn_authored_result_node(r->authored, r->site, &node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (node.kind != LITRYN_AUTHORED_LUA)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool whole = false;
    for (size_t i = 0; i < node.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(r->authored, r->site, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            v->whole = origin;
            whole = true;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_PAYLOAD)
        {
            v->payload = origin;
            v->has_payload = true;
        }
    }
    if (!whole)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = validate_own(r->authored, &v->whole, r->source_id, r->source);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_lua_info raw;
    status = litryn_authored_result_lua(r->authored, r->site, &raw);
    if (status != LITRYN_OK)
    {
        return status;
    }
    v->outcome = raw.complete && v->has_payload && node.issue_count == 0 &&
                         (node.flags & LITRYN_AUTHORED_NODE_ERROR) == 0 && node.entry_count == 0
                     ? LITRYN_LUAJIT_INITIALIZATION_FAILED
                     : LITRYN_LUAJIT_INVALID_SITE;
    return LITRYN_OK;
}

static litryn_result command_site(evaluation *e)
{
    const litryn_authored_result *authored = call_authored(e);
    const litryn_source *source = call_source(e);
    const bool library_call = e->command->call.source != NULL;
    const litryn_source_id source_id =
        library_call ? e->command->call.source_id : e->request->source_id;
    litryn_luajit_command_info *v = &e->result->view.invocation;
    const litryn_authored_handle h = e->command->invocation;
    litryn_authored_node_info n;
    litryn_result s = litryn_authored_result_node(authored, h, &n);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_construct_info c;
    s = litryn_authored_result_construct(authored, h, &c);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (!c.has_name || !litryn_command_outer_valid(n, c.complete))
    {
        e->result->view.outcome = LITRYN_LUAJIT_INVALID_SITE;
        return LITRYN_OK;
    }
    s = litryn_authored_result_lines(authored, h, &v->whole);
    s = s == LITRYN_OK ? validate_own(authored, &v->whole, source_id, source) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    size_t segments;
    s = litryn_authored_result_name_segment_count(authored, c.name, &segments);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (segments != (library_call && e->command->call.qualified ? 2u : 1u))
    {
        e->result->view.outcome = LITRYN_LUAJIT_INVALID_SITE;
        return LITRYN_OK;
    }
    s = litryn_authored_result_name_segment(authored, c.name, segments - 1, &v->name);
    if (s != LITRYN_OK)
    {
        return s;
    }
    v->header = v->whole;
    /* Header ends before the first attached Content group; options/comments keep
     * their actual source envelope. No source text is searched or reparsed. */
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        if (v->registry_visits == e->command->registry.visits)
        {
            v->outcome = LITRYN_LUAJIT_COMMAND_LIMIT;
            e->result->view.outcome = LITRYN_LUAJIT_COMMAND_ERROR;
            return LITRYN_OK;
        }
        ++v->registry_visits;
        litryn_authored_entry entry;
        s = litryn_authored_result_entry(authored, h, i, &entry);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            litryn_authored_origin body;
            s = litryn_authored_result_whole(authored, entry.target, &body);
            if (s != LITRYN_OK)
            {
                return s;
            }
            v->header.length = body.start - v->whole.start;
            break;
        }
    }
    if (v->name.length > e->command->registry.bytes ||
        v->name.length > e->command->registry.storage_bytes)
    {
        v->outcome = LITRYN_LUAJIT_COMMAND_LIMIT;
        e->result->view.outcome = LITRYN_LUAJIT_COMMAND_ERROR;
        return LITRYN_OK;
    }
    void *copy = NULL;
    s = allocate_output(e, v->name.length, &copy);
    if (s != LITRYN_OK)
    {
        return s;
    }
    e->call_name = (litryn_command_bytes){.data = copy, .length = v->name.length};
    e->registry_live = v->name.length;
    v->registry_peak_bytes = e->registry_live;
    s = litryn_authored_result_copy_origin(authored, &v->name, source_id, source, copy);
    if (s != LITRYN_OK)
    {
        return s;
    }
    v->registry_bytes = v->name.length;
    return LITRYN_OK;
}

static litryn_result registry_init(evaluation *e)
{
    const litryn_allocator a = {
        .user = e, .allocate = registry_allocate, .deallocate = registry_release};
    litryn_result s =
        litryn_vector_init(&e->registrations, a, sizeof(registration), _Alignof(registration));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&e->names, a, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&e->manifest, a, 1, 1);
    }
    return s;
}

/* What setup bound, for same-operation replay comparison: routes and implementations, never
 * padding, addresses, Lua references or bytecode. Each replay reads one unchanged declaration
 * set, so a signature cannot differ here. Storage is registry-capped. */
static void manifest_integer(lua_State *state, litryn_u64 n)
{
    evaluation *e = environment(state);
    unsigned char bytes[8];
    for (size_t i = 0; i < sizeof(bytes); ++i)
    {
        bytes[i] = (unsigned char)(n & 255u);
        n >>= 8;
    }
    registry_status(state, litryn_vector_append(&e->manifest, bytes, sizeof(bytes)));
}

static void manifest_bytes(lua_State *state, litryn_command_bytes bytes)
{
    evaluation *e = environment(state);
    registry_bytes(state, bytes.length);
    manifest_integer(state, bytes.length);
    registry_status(state, litryn_vector_append(&e->manifest, bytes.data, bytes.length));
}

static void publish_manifest(lua_State *state)
{
    evaluation *e = environment(state);
    manifest_integer(state, e->registrations.length);
    const registration *records = e->registrations.data;
    for (size_t i = 0; i < e->registrations.length; ++i)
    {
        registry_visit(state);
        const registration *r = &records[i];
        manifest_bytes(state, (litryn_command_bytes){(const unsigned char *)e->names.data + r->name,
                                                     r->length});
        manifest_integer(state, i);
    }
    if (e->manifest.length > e->command->registry.storage_bytes - e->registry_live)
    {
        (void)command_error(state, LITRYN_LUAJIT_COMMAND_LIMIT);
    }
    void *copy = NULL;
    registry_status(state, allocate_output(e, e->manifest.length, &copy));
    if (copy == NULL)
    {
        /* No publication if a failed allocation's protected error unwinds. */
        return;
    }
    memcpy(copy, e->manifest.data, e->manifest.length);
    e->result->view.invocation.manifest = copy;
    e->result->view.invocation.manifest_length = e->manifest.length;
}

static litryn_result publish_registrations(evaluation *e)
{
    const size_t count = e->registrations.length;
    if (count > SIZE_MAX / sizeof(litryn_content_definition))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t records = count * sizeof(litryn_content_definition);
    if (e->names.length > SIZE_MAX - records)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t bytes = records + e->names.length;
    if (bytes == 0)
    {
        return LITRYN_OK;
    }
    if (e->result->view.invocation.manifest_length >
            e->command->registry.storage_bytes - e->registry_live ||
        bytes > e->command->registry.storage_bytes - e->registry_live -
                    e->result->view.invocation.manifest_length)
    {
        e->result->view.outcome = LITRYN_LUAJIT_COMMAND_ERROR;
        e->result->view.invocation.outcome = LITRYN_LUAJIT_COMMAND_LIMIT;
        return LITRYN_OK;
    }
    void *memory = NULL;
    litryn_result s = allocate_output(e, bytes, &memory);
    if (s != LITRYN_OK)
    {
        return s;
    }
    e->result->registration_bytes = bytes;
    const size_t peak = e->registry_live + e->result->view.invocation.manifest_length + bytes;
    if (peak > e->result->view.invocation.registry_peak_bytes)
    {
        e->result->view.invocation.registry_peak_bytes = peak;
    }
    litryn_content_definition *out = memory;
    unsigned char *text = (unsigned char *)(out + count);
    if (e->names.length)
    {
        memcpy(text, e->names.data, e->names.length);
    }
    const registration *in = e->registrations.data;
    for (size_t i = 0; i < count; ++i)
    {
        out[i] = (litryn_content_definition){
            .name = text + in[i].name,
            .name_length = in[i].length,
            .ordinal = i,
        };
    }
    e->result->view.invocation.registrations = out;
    e->result->view.invocation.registration_count = count;
    return LITRYN_OK;
}

bool litryn_luajit_limits_valid(litryn_luajit_limits limits)
{
    return !(limits.payload_bytes == 0 || limits.vm_bytes == 0 || limits.instructions == 0 ||
             limits.result_bytes == 0 || limits.diagnostic_bytes == 0 || limits.input_count == 0 ||
             limits.native_operations == 0 || limits.table_entries == 0 ||
             limits.content.storage_bytes == 0 || limits.content.nodes == 0 ||
             limits.content.edges == 0 || limits.content.text_bytes == 0 ||
             limits.content.depth == 0);
}

bool litryn_luajit_limited(const litryn_luajit_view *view)
{
    return view->outcome == LITRYN_LUAJIT_INSTRUCTION_LIMIT ||
           view->outcome == LITRYN_LUAJIT_VM_LIMIT || view->outcome == LITRYN_LUAJIT_NATIVE_LIMIT ||
           view->outcome == LITRYN_LUAJIT_RESULT_LIMIT ||
           (view->outcome == LITRYN_LUAJIT_CONTENT_ERROR &&
            view->content_outcome >= LITRYN_CONTENT_STORAGE_LIMIT);
}

/* Why a run made nothing, where neither Lua nor what refused it said it. */
static const char *refusal_words(const litryn_luajit_view *v)
{
    switch (v->outcome)
    {
        case LITRYN_LUAJIT_INSTRUCTION_LIMIT:
            return "Its Lua ran for more steps than a call may take: does a loop never end?";
        case LITRYN_LUAJIT_VM_LIMIT:
            return "Its Lua used more memory than a call may take";
        case LITRYN_LUAJIT_NATIVE_LIMIT:
            return "Its Lua asked for more calculations and content than a call may";
        case LITRYN_LUAJIT_RESULT_LIMIT:
            return "Its Lua returned more text than a call may give";
        case LITRYN_LUAJIT_RESULT_ARITY:
            return "Its Lua returned nothing, or more than one value";
        case LITRYN_LUAJIT_UNSUPPORTED_RESULT:
        case LITRYN_LUAJIT_NONFINITE_NUMBER:
            return "Its Lua returned a value that is no result";
        case LITRYN_LUAJIT_NATIVE_ERROR:
            return "Its Lua calculated with values that do not go together, or out of range";
        case LITRYN_LUAJIT_CONTENT_ERROR:
            return v->content_outcome == LITRYN_CONTENT_INVALID_TEXT
                       ? "Its Lua made text that is not UTF-8"
                   : v->content_outcome == LITRYN_CONTENT_INVALID_INPUT ||
                           v->content_outcome == LITRYN_CONTENT_UNSUPPORTED_PROPERTY
                       ? "Its Lua gave a doc constructor something it does not take"
                       : "Its Lua made more content than a call may";
        case LITRYN_LUAJIT_COMMAND_ERROR:
            return v->invocation.outcome == LITRYN_LUAJIT_COMMAND_RETURN_TYPE
                       ? "Its Lua returned something other than text or content"
                   : v->invocation.outcome == LITRYN_LUAJIT_COMMAND_SETUP_ARITY
                       ? "\\lua holds helper functions only, and this one returns a value"
                       : "It takes more than a call may";
        default:
            return "Its Lua could not run";
    }
}

static litryn_result run(litryn_allocator allocator, const litryn_luajit_request *r,
                         const litryn_luajit_command_request *command, bool prepare,
                         const litryn_luajit_result *prepared, litryn_luajit_result **out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL || r->source == NULL ||
        r->authored == NULL ||
        (r->mode != LITRYN_LUAJIT_COMPILE && r->mode != LITRYN_LUAJIT_EVALUATE) ||
        !litryn_luajit_limits_valid(r->limits) || (r->input_count != 0 && r->inputs == NULL) ||
        r->input_count > SIZE_MAX / sizeof(litryn_luajit_input) ||
        r->input_count > SIZE_MAX / sizeof(litryn_luajit_dependency) ||
        r->input_count > INT_MAX - 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->input_count <= r->limits.input_count)
    {
        for (size_t i = 0; i < r->input_count; ++i)
        {
            const litryn_luajit_input *input = &r->inputs[i];
            if (input->kind == LITRYN_LUAJIT_INPUT_QUANTITY)
            {
                if (!litryn_quantity_is_valid(input->as.quantity))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else if (input->kind == LITRYN_LUAJIT_INPUT_CONTENT)
            {
                const litryn_content_binding *binding = &input->as.content;
                if (binding->authored != r->authored || binding->source != r->source ||
                    binding->reference.source_id.value != r->source_id.value ||
                    binding->reference.revision != r->revision ||
                    binding->reference.source_length != r->source_length)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_result checked = litryn_content_check_binding(binding);
                if (checked != LITRYN_OK)
                {
                    return checked;
                }
            }
            else
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_luajit_view view = {.site = r->site,
                               .source_id = r->source_id,
                               .revision = r->revision,
                               .source_length = r->source_length,
                               .runtime_version = LITRYN_LUAJIT_VERSION,
                               .runtime_commit = LITRYN_LUAJIT_COMMIT};
    litryn_result status = validate_site(r, command != NULL, &view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* The record and its page label, whole however long. */
    const size_t label = r->page_label_length;
    if (label > SIZE_MAX - sizeof(litryn_luajit_result) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t record = sizeof(litryn_luajit_result) + label + 1;
    litryn_luajit_result *result = NULL;
    status = litryn_allocate(allocator, record, _Alignof(max_align_t), (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_luajit_result){.allocator = allocator,
                                     .view = view,
                                     .page_number = r->page_number,
                                     .page_label_length = label};
    if (label)
    {
        memcpy(result->page_label, r->page_label, label);
    }
    result->page_label[label] = '\0';
    result->view.work.adapter_allocations = 1;
    result->view.work.adapter_bytes = record;
    evaluation e = {.request = r,
                    .result = result,
                    .command = command,
                    .prepare = prepare,
                    .prepared = prepared};
    if (command != NULL)
    {
        result->view.command = true;
        result->view.invocation.identity = command->identity;
        result->view.invocation.invocation = command->invocation;
        result->view.invocation.selected = SIZE_MAX;
        result->view.invocation.phase = LITRYN_LUAJIT_SETUP_PHASE;
        e.status = prepare ? LITRYN_OK : command_site(&e);
        if (e.status == LITRYN_OK)
        {
            e.status = registry_init(&e);
        }
    }
    if (r->input_count > r->limits.input_count)
    {
        result->view.outcome = LITRYN_LUAJIT_INPUT_LIMIT;
    }
    else if (command == NULL && e.status == LITRYN_OK && r->input_count != 0)
    {
        void *copy = NULL;
        const size_t bytes = r->input_count * sizeof(litryn_luajit_dependency);
        e.status = allocate_output(&e, bytes, &copy);
        if (e.status == LITRYN_OK)
        {
            litryn_luajit_dependency *dependencies = copy;
            for (size_t i = 0; i < r->input_count; ++i)
            {
                const litryn_luajit_input *input = &r->inputs[i];
                dependencies[i] = (litryn_luajit_dependency){
                    .kind = input->kind, .identity = input->identity, .version = input->version};
                if (input->kind == LITRYN_LUAJIT_INPUT_QUANTITY)
                {
                    dependencies[i].as.quantity = input->as.quantity;
                }
                else
                {
                    dependencies[i].as.content = input->as.content.reference;
                    dependencies[i].as.content.input_ordinal = i;
                    dependencies[i].as.content.identity = input->identity;
                    dependencies[i].as.content.version = input->version;
                }
            }
            result->view.dependencies = copy;
            result->view.dependency_count = r->input_count;
            result->view.work.inputs_validated = r->input_count;
        }
    }
    if (e.status == LITRYN_OK && result->view.outcome != LITRYN_LUAJIT_INPUT_LIMIT &&
        result->view.outcome != LITRYN_LUAJIT_INVALID_SITE &&
        result->view.outcome != LITRYN_LUAJIT_COMMAND_ERROR)
    {
        e.payload_length = view.payload.length;
        if (e.payload_length > r->limits.payload_bytes)
        {
            result->view.outcome = LITRYN_LUAJIT_PAYLOAD_LIMIT;
        }
        else
        {
            if (e.payload_length != 0)
            {
                e.status = allocate_output(&e, e.payload_length, (void **)&e.payload);
                if (e.status == LITRYN_OK)
                {
                    e.status = litryn_authored_result_copy_origin(
                        r->authored, &view.payload, r->source_id, r->source, e.payload);
                }
                if (e.status == LITRYN_OK)
                {
                    result->view.work.source_bytes = e.payload_length;
                }
            }
            if (e.status == LITRYN_OK)
            {
                lua_State *state = lua_newstate(vm_allocate, &e);
                if (state != NULL)
                {
                    if (lua_cpcall(state, protected_run, &e) != 0)
                    {
                        if (!e.native_failure)
                        {
                            result->view.outcome = LITRYN_LUAJIT_RUNTIME_ERROR;
                        }
                    }
                    lua_close(state);
                }
                if (e.quota)
                {
                    result->view.outcome = LITRYN_LUAJIT_VM_LIMIT;
                }
            }
        }
    }

    if (command != NULL && result->view.outcome != LITRYN_LUAJIT_EVALUATED)
    {
        litryn_content_destroy((litryn_content_value *)result->view.content);
        result->view.content = NULL;
        litryn_command_binding_destroy(result->view.invocation.binding.result);
        result->view.invocation.binding.result = NULL;
    }
    if (e.status == LITRYN_OK && result->view.outcome != LITRYN_LUAJIT_EVALUATED &&
        result->view.outcome != LITRYN_LUAJIT_COMPILED &&
        result->view.outcome != LITRYN_LUAJIT_PREPARED && result->view.diagnostic == NULL)
    {
        const char *const words = refusal_words(&result->view);
        diagnose(&e, words, strlen(words));
    }
    if (e.builder != NULL)
    {
        (void)litryn_content_builder_work(e.builder, &result->view.work.content);
        litryn_content_builder_destroy(e.builder);
        result->view.work.content.live_bytes = 0;
    }
    if (command != NULL)
    {
        litryn_vector_destroy(&e.registrations);
        litryn_vector_destroy(&e.names);
        litryn_vector_destroy(&e.manifest);
        litryn_deallocate(allocator, (void *)e.call_name.data, e.call_name.length,
                          _Alignof(max_align_t));
    }
    litryn_deallocate(allocator, e.payload, e.payload_length, _Alignof(max_align_t));
    litryn_deallocate(allocator, e.body, e.body_length, _Alignof(max_align_t));
    if (e.status != LITRYN_OK)
    {
        litryn_luajit_destroy(result);
        return e.status;
    }
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_luajit_run(litryn_allocator allocator, const litryn_luajit_request *request,
                                litryn_luajit_result **out)
{
    return run(allocator, request, NULL, false, NULL, out);
}

static bool command_request_valid(const litryn_luajit_command_request *r)
{
    return r != NULL && r->declared != NULL && r->setup.mode == LITRYN_LUAJIT_EVALUATE &&
           r->setup.input_count == 0 && r->registrations > 0 && r->registrations <= INT_MAX - 1 &&
           r->binding.fields > 0 && r->binding.bytes > 0 && r->binding.visits > 0 &&
           r->binding.depth > 0 && r->binding.storage_bytes > 0 && r->registry.fields > 0 &&
           r->registry.bytes > 0 && r->registry.visits > 0 && r->registry.depth > 0 &&
           r->registry.storage_bytes > 0;
}

litryn_result litryn_luajit_invoke(litryn_allocator allocator,
                                   const litryn_luajit_command_request *request,
                                   litryn_luajit_result **out)
{
    if (!command_request_valid(request))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return run(allocator, &request->setup, request, false, NULL, out);
}

litryn_result litryn_luajit_prepare(litryn_allocator allocator,
                                    const litryn_luajit_setup_request *request,
                                    litryn_luajit_result **out)
{
    if (request == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_luajit_command_request r = {.setup = request->setup,
                                             .invocation = litryn_authored_handle_null(),
                                             .identity = request->identity,
                                             .registrations = request->registrations,
                                             .registry = request->registry,
                                             .binding = request->registry,
                                             .declared = request->declared};
    if (!command_request_valid(&r))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return run(allocator, &r.setup, &r, true, NULL, out);
}

litryn_result litryn_luajit_replay(litryn_allocator allocator,
                                   const litryn_luajit_command_request *request,
                                   const litryn_luajit_result *prepared, litryn_luajit_result **out)
{
    if (!command_request_valid(request) || prepared == NULL ||
        prepared->view.outcome != LITRYN_LUAJIT_PREPARED ||
        prepared->view.source_id.value != request->setup.source_id.value ||
        prepared->view.revision != request->setup.revision ||
        prepared->view.source_length != request->setup.source_length ||
        prepared->page_number != request->setup.page_number ||
        prepared->page_label_length != request->setup.page_label_length ||
        (prepared->page_label_length &&
         memcmp(prepared->page_label, request->setup.page_label, prepared->page_label_length)) ||
        !litryn_authored_handle_equal(prepared->view.site, request->setup.site))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return run(allocator, &request->setup, request, false, prepared, out);
}

litryn_result litryn_luajit_get(const litryn_luajit_result *result, litryn_luajit_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = result->view;
    return LITRYN_OK;
}

void litryn_luajit_destroy(litryn_luajit_result *result)
{
    if (result == NULL)
    {
        return;
    }
    const litryn_allocator allocator = result->allocator;
    litryn_command_binding_destroy(result->view.invocation.binding.result);
    litryn_deallocate(allocator, (void *)result->view.invocation.registrations,
                      result->registration_bytes, _Alignof(max_align_t));
    litryn_content_destroy((litryn_content_value *)result->view.content);
    litryn_deallocate(allocator, (void *)result->view.invocation.manifest,
                      result->view.invocation.manifest_length, _Alignof(max_align_t));
    litryn_deallocate(allocator, (void *)result->view.bytes, result->view.byte_length,
                      _Alignof(max_align_t));
    litryn_deallocate(allocator, (void *)result->view.diagnostic, result->view.diagnostic_length,
                      _Alignof(max_align_t));
    litryn_deallocate(allocator, (void *)result->view.dependencies,
                      result->view.dependency_count * sizeof(litryn_luajit_dependency),
                      _Alignof(max_align_t));
    litryn_deallocate(allocator, result, sizeof(*result) + result->page_label_length + 1,
                      _Alignof(max_align_t));
}
