#ifndef LITRYN_TEST_EXAMPLE_DOCUMENTS_H
#define LITRYN_TEST_EXAMPLE_DOCUMENTS_H

#include "litryn/vector.h"
#include "platform.h"
#include "test.h"

/* Gives `visit` the path of each document in `folder` and in the folders within it. */
static void each_document(const char *folder, void (*visit)(void *user, const char *path),
                          void *user)
{
    litryn_vector entries;
    CHECK(litryn_platform_list_directory(litryn_allocator_system(), folder, &entries) == LITRYN_OK);
    const char *names = entries.data;
    for (size_t at = 0; at < entries.length; at += strlen(names + at) + 1)
    {
        char path[4096];
        litryn_platform_status is;
        const char *ending = strrchr(names + at, '.');
        CHECK((size_t)snprintf(path, sizeof(path), "%s/%s", folder, names + at) < sizeof(path));
        if (litryn_platform_status_of(path, &is) && is.kind == LITRYN_PLATFORM_DIRECTORY)
        {
            each_document(path, visit, user);
        }
        else if (ending && !strcmp(ending, ".litryn"))
        {
            visit(user, path);
        }
    }
    litryn_vector_destroy(&entries);
}

#endif
