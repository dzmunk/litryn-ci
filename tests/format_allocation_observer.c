/* Linux/glibc test-only interposition. Private libc entry points avoid dlsym's
 * bootstrap allocations. Never compiled into Litryn or used as its allocator. */
#include <stddef.h>
#include <stdio.h>

extern void *__libc_malloc(size_t size);
extern void *__libc_calloc(size_t count, size_t size);
extern void *__libc_realloc(void *memory, size_t size);
extern void *__libc_memalign(size_t alignment, size_t size);
extern void __libc_free(void *memory);

static _Thread_local int observing;
static _Thread_local size_t calls, bytes, releases;

void litryn_test_allocation_begin(void);
void litryn_test_allocation_end(void);
void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *memory, size_t size);
void free(void *memory);
void *aligned_alloc(size_t alignment, size_t size);
void *memalign(size_t alignment, size_t size);
int posix_memalign(void **out, size_t alignment, size_t size);

static void record(size_t size)
{
    if (observing)
    {
        ++calls;
        bytes += size;
    }
}

void litryn_test_allocation_begin(void)
{
    calls = bytes = releases = 0;
    observing = 1;
}

void litryn_test_allocation_end(void)
{
    observing = 0;
    printf("system calls=%zu bytes=%zu frees=%zu\n", calls, bytes, releases);
}

void *malloc(size_t size)
{
    record(size);
    return __libc_malloc(size);
}

void *calloc(size_t count, size_t size)
{
    record(count * size);
    return __libc_calloc(count, size);
}

void *realloc(void *memory, size_t size)
{
    record(size);
    return __libc_realloc(memory, size);
}

void free(void *memory)
{
    if (observing && memory != NULL)
        ++releases;
    __libc_free(memory);
}

void *aligned_alloc(size_t alignment, size_t size)
{
    record(size);
    return __libc_memalign(alignment, size);
}

void *memalign(size_t alignment, size_t size)
{
    record(size);
    return __libc_memalign(alignment, size);
}

int posix_memalign(void **out, size_t alignment, size_t size)
{
    /* Same glibc ABI contract; ENOMEM=12 and EINVAL=22 on this test platform. */
    if (alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0)
        return 22;
    record(size);
    void *memory = __libc_memalign(alignment, size);
    if (memory == NULL)
        return 12;
    *out = memory;
    return 0;
}
