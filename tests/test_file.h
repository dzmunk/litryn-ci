#ifndef LITRYN_TEST_FILE_H
#define LITRYN_TEST_FILE_H
#include "litryn/vector.h"
#include "test.h"

/* A file's bytes, the caller's to destroy. */
static inline bool read_fixture(const char *path, litryn_vector *out)
{
    FILE *f = fopen(path, "rb");
    CHECK(f);
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    unsigned char block[4096];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), f)) != 0)
        CHECK(litryn_vector_append(out, block, n) == LITRYN_OK);
    CHECK(!ferror(f) && fclose(f) == 0);
    return true;
}

#endif
