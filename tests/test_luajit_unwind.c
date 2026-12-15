/* Pinned-runtime boundary witness. No libraries, coroutine API or script-side
 * protected calls are exposed; callbacks use the same C protection as the adapter. */
#include "test.h"

#include <lua.h>
#include <luajit.h>
#include <stdint.h>
#include <string.h>

#if LITRYN_TEST_ASAN
#include <sanitizer/asan_interface.h>
#endif

#define NOINLINE __attribute__((noinline))

typedef union block
{
    max_align_t alignment;
    size_t capacity;
} block;

typedef struct vm_memory
{
    test_allocator_state allocations;
    bool refuse;
} vm_memory;

typedef struct frame_record
{
    uintptr_t redzone;
    bool fake;
} frame_record;

typedef struct probe
{
    vm_memory *memory;
    frame_record frames[8];
    size_t count, depth, width, mode, completed, real, fake;
    bool valid;
} probe;

static void *allocate(void *user, void *pointer, size_t old_size, size_t size)
{
    vm_memory *m = user;
    const litryn_allocator a = test_allocator_make(&m->allocations);
    block *old = pointer == NULL ? NULL : (block *)pointer - 1;
    (void)old_size; /* Lua's NULL old_size may be a type tag. */
    if (size == 0)
    {
        if (old != NULL)
        {
            litryn_deallocate(a, old, sizeof(*old) + old->capacity, _Alignof(block));
        }
        return NULL;
    }
    if (old != NULL && size <= old->capacity)
    {
        return pointer;
    }
    if (m->refuse || size > SIZE_MAX - sizeof(block))
    {
        return NULL;
    }
    void *copy = NULL;
    if (litryn_allocate(a, sizeof(block) + size, _Alignof(block), &copy) != LITRYN_OK)
    {
        return NULL;
    }
    block *next = copy;
    next->capacity = size;
    if (old != NULL)
    {
        memcpy(next + 1, old + 1, old->capacity);
        litryn_deallocate(a, old, sizeof(*old) + old->capacity, _Alignof(block));
    }
    return next + 1;
}

static NOINLINE void remember(probe *p, unsigned char *bytes, size_t length)
{
    if (p->count == sizeof(p->frames) / sizeof(p->frames[0]))
    {
        p->valid = false;
        return;
    }
    frame_record *record = &p->frames[p->count++];
    record->redzone = (uintptr_t)bytes - 1;
#if LITRYN_TEST_ASAN
    void *begin = NULL, *end = NULL;
    record->fake =
        __asan_addr_is_in_fake_stack(__asan_get_current_fake_stack(), bytes, &begin, &end) != NULL;
    p->valid = p->valid && __asan_region_is_poisoned(bytes, length) == NULL &&
               __asan_address_is_poisoned((void *)record->redzone) != 0;
#else
    (void)length;
#endif
    if (record->fake)
    {
        ++p->fake;
    }
    else
    {
        ++p->real;
    }
}

static NOINLINE int action(lua_State *state, probe *p)
{
    if (p->mode == 1)
    {
        lua_pushliteral(state, "protected error");
        return lua_error(state);
    }
    if (p->mode == 2)
    {
        p->memory->refuse = true;
        (void)lua_newuserdata(state, 16384);
        p->valid = false; /* Must unwind on allocator refusal. */
    }
    if (p->mode == 3)
    {
        p->memory->refuse = true;
        lua_pushliteral(state, "new error string that has not been interned");
        p->valid = false; /* Error construction must itself fail with OOM. */
        return lua_error(state);
    }
    return 0;
}

static int descend(lua_State *state, probe *p, size_t depth);

#define FRAME(name, capacity) \
    static NOINLINE int name(lua_State *state, probe *p, size_t depth) \
    { \
        unsigned char bytes[capacity]; \
        memset(bytes, 37, sizeof(bytes)); \
        remember(p, bytes, sizeof(bytes)); \
        const int result = depth == 0 ? action(state, p) : descend(state, p, depth - 1); \
        /* Read live storage after the child: no tail-call or dead-array shortcut. */ \
        p->valid = p->valid && bytes[0] == 37 && bytes[sizeof(bytes) - 1] == 37; \
        return result; \
    }

FRAME(small_frame, 32)
FRAME(medium_frame, 4096)
/* Larger than the admitted ASan fake-stack classes: always exercise real shadow. */
FRAME(large_frame, 131072)

static NOINLINE int descend(lua_State *state, probe *p, size_t depth)
{
    switch (p->width)
    {
        case 0:
            return small_frame(state, p, depth);
        case 1:
            return medium_frame(state, p, depth);
        default:
            return large_frame(state, p, depth);
    }
}

static int callback(lua_State *state)
{
    probe *p = lua_touserdata(state, 1);
    (void)descend(state, p, p->depth);
    ++p->completed;
    lua_pushinteger(state, 73);
    return 1;
}

static bool run(lua_State *state, vm_memory *memory, size_t mode, size_t width, size_t depth,
                bool cpcall, size_t *real, size_t *fake)
{
    probe p = {.memory = memory, .depth = depth, .width = width, .mode = mode, .valid = true};
    lua_settop(state, 0);
    int status;
    if (cpcall)
    {
        status = lua_cpcall(state, callback, &p);
    }
    else
    {
        lua_pushcfunction(state, callback);
        lua_pushlightuserdata(state, &p);
        status = lua_pcall(state, 1, 1, 0);
    }
    memory->refuse = false;
    CHECK(p.valid && p.count == depth + 1 && p.completed == (mode == 0 ? 1u : 0u));
    CHECK(status == (mode == 0 ? 0 : mode == 1 ? LUA_ERRRUN : LUA_ERRMEM));
    if (mode == 0)
    {
        CHECK(cpcall ? lua_gettop(state) == 0 : lua_tointeger(state, -1) == 73);
    }
    else
    {
        CHECK(lua_type(state, -1) == LUA_TSTRING);
        if (mode == 1)
        {
            CHECK(strcmp(lua_tostring(state, -1), "protected error") == 0);
        }
    }
#if LITRYN_TEST_ASAN
    for (size_t i = 0; i < p.count; ++i)
    {
        /* Query sanitizer metadata only, never an expired local object. Fake
         * frames may remain poisoned/quarantined; that is not an error. */
        if (!p.frames[i].fake)
        {
            CHECK(__asan_address_is_poisoned((void *)p.frames[i].redzone) == 0);
        }
    }
#endif
    *real += p.real;
    *fake += p.fake;
    lua_settop(state, 0);
    return true;
}

static bool cycles(void)
{
    vm_memory memory = {0};
    lua_State *state = lua_newstate(allocate, &memory);
    CHECK(state != NULL && luaJIT_setmode(state, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF));
    size_t real = 0;
    size_t fake = 0;
    for (size_t cycle = 0; cycle < 8; ++cycle)
    {
        for (size_t width = 0; width < 3; ++width)
        {
            for (size_t depth = 0; depth < 4; ++depth)
            {
                for (size_t mode = 0; mode < 4; ++mode)
                {
                    CHECK(run(state, &memory, mode, width, depth, cycle % 2 == 0, &real, &fake));
                    /* Reuse the same VM/allocator and initialize another native
                     * frame immediately after every protected error. */
                    CHECK(run(state, &memory, 0, width, depth, false, &real, &fake));
                    (void)lua_gc(state, LUA_GCCOLLECT, 0);
                }
            }
        }
    }
    CHECK(real > 0);
#if LITRYN_TEST_ASAN
    if (__asan_get_current_fake_stack() != NULL)
    {
        CHECK(fake > 0);
    }
#endif
    lua_close(state);
    CHECK(memory.allocations.live_count == 0 && !memory.allocations.metadata_error);
    printf("PASS pinned VM error/success cycles: real=%zu fake=%zu allocations=%zu\n", real, fake,
           memory.allocations.allocations);
    return true;
}

static bool initialization(void)
{
    vm_memory memory = {0};
    lua_State *state = lua_newstate(allocate, &memory);
    CHECK(state != NULL);
    const size_t attempts = memory.allocations.attempts;
    lua_close(state);
    CHECK(memory.allocations.live_count == 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory = (vm_memory){.allocations.fail_on_attempt = fail};
        CHECK(lua_newstate(allocate, &memory) == NULL);
        CHECK(memory.allocations.live_count == 0 && !memory.allocations.metadata_error);
        memory.allocations.fail_on_attempt = 0;
        state = lua_newstate(allocate, &memory);
        CHECK(state != NULL && luaJIT_setmode(state, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF));
        size_t real = 0;
        size_t fake = 0;
        CHECK(run(state, &memory, 0, 2, 2, true, &real, &fake));
        lua_close(state);
        CHECK(memory.allocations.live_count == 0 && !memory.allocations.metadata_error);
    }
    printf("PASS pinned VM initialization OOM/retry: sites=%zu\n", attempts);
    return true;
}

#if LITRYN_TEST_ASAN
/* These intentional faults run only in separately checked sanitizer children. */
static NOINLINE int read_byte(volatile unsigned char *bytes, size_t offset)
{
    return bytes[offset];
}

static int invalid_stack(lua_State *state)
{
    unsigned char bytes[32] = {0};
    const size_t *offset = lua_touserdata(state, 1);
    return read_byte(bytes, *offset);
}

static int invalid_heap(lua_State *state)
{
    (void)state;
    void *bytes = NULL;
    const litryn_allocator a = litryn_allocator_system();
    if (litryn_allocate(a, 32, _Alignof(max_align_t), &bytes) != LITRYN_OK)
    {
        return 0;
    }
    const uintptr_t address = (uintptr_t)bytes;
    litryn_deallocate(a, bytes, 32, _Alignof(max_align_t));
    return read_byte((void *)address, 0);
}

static int negative(const char *mode)
{
    vm_memory memory = {0};
    lua_State *state = lua_newstate(allocate, &memory);
    if (state == NULL)
    {
        return 2;
    }
    if (strcmp(mode, "--negative-after-recovery") == 0)
    {
        size_t real = 0, fake = 0;
        if (!run(state, &memory, 1, 2, 3, true, &real, &fake))
        {
            return 2;
        }
    }
    size_t offset = 32;
    (void)lua_cpcall(state, strcmp(mode, "--negative-heap") == 0 ? invalid_heap : invalid_stack,
                     &offset);
    lua_close(state);
    return 0; /* The harness must reject an undiagnosed memory error. */
}
#endif

int main(int argc, char **argv)
{
#if LITRYN_TEST_ASAN
    if (argc == 2 && (strcmp(argv[1], "--negative-stack") == 0 ||
                      strcmp(argv[1], "--negative-after-recovery") == 0 ||
                      strcmp(argv[1], "--negative-heap") == 0))
    {
        return negative(argv[1]);
    }
#else
    (void)argv;
#endif
    if (argc != 1)
    {
        return 2;
    }
    return cycles() && initialization() ? 0 : 1;
}
