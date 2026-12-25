/* Only utf8proc's allocation symbols are redirected here. Any call fails the probe. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

void *litryn_probe_malloc(size_t size);
void *litryn_probe_calloc(size_t count, size_t size);
void *litryn_probe_realloc(void *memory, size_t size);
void litryn_probe_free(void *memory);

static void forbidden(void)
{
    fputs("unexpected utf8proc allocation/deallocation\n", stderr);
    exit(90);
}

void *litryn_probe_malloc(size_t size)
{
    (void)size;
    forbidden();
    return NULL;
}

void *litryn_probe_calloc(size_t count, size_t size)
{
    (void)count;
    return litryn_probe_malloc(size);
}

void *litryn_probe_realloc(void *memory, size_t size)
{
    (void)memory;
    return litryn_probe_malloc(size);
}

void litryn_probe_free(void *memory)
{
    (void)memory;
    forbidden();
}
