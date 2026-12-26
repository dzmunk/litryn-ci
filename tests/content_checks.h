#ifndef LITRYN_CONTENT_CHECKS_H
#define LITRYN_CONTENT_CHECKS_H
#include "content_value.h"
#include "test.h"
#include <string.h>

static bool content_text_is(const litryn_content_value *v, litryn_content_handle h,
                            const void *expected, size_t count)
{
    litryn_content_node n;
    const unsigned char *bytes = NULL;
    size_t length = SIZE_MAX;
    CHECK(litryn_content_inspect(v, h, &n) == LITRYN_OK && n.kind == LITRYN_CONTENT_TEXT);
    CHECK(litryn_content_bytes(v, h, &bytes, &length) == LITRYN_OK && length == count);
    CHECK(count == 0 || memcmp(bytes, expected, count) == 0);
    return true;
}

static bool content_hello(const litryn_content_value *v, bool lua)
{
    const litryn_content_handle root = litryn_content_root(v);
    litryn_content_node n;
    CHECK(litryn_content_inspect(v, root, &n) == LITRYN_OK);
    CHECK(n.kind == LITRYN_CONTENT_SEQUENCE && n.child_count == 2 && n.generator.lua == lua);
    litryn_content_handle child;
    litryn_content_handle body;
    CHECK(litryn_content_child(v, root, 0, &child) == LITRYN_OK);
    CHECK(content_text_is(v, child, "Hello, ", 7));
    CHECK(litryn_content_child(v, root, 1, &child) == LITRYN_OK);
    CHECK(litryn_content_inspect(v, child, &n) == LITRYN_OK && n.kind == LITRYN_CONTENT_STRONG &&
          n.child_count == 1 && n.property_count == 0);
    CHECK(litryn_content_child(v, child, 0, &body) == LITRYN_OK);
    CHECK(content_text_is(v, body, "Litryn!", 7));
    return true;
}
#endif
