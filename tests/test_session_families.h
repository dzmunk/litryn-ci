#ifndef LITRYN_TEST_SESSION_FAMILIES_H
#define LITRYN_TEST_SESSION_FAMILIES_H

#include <string.h>

#include "font_catalogue.h"
#include "test_live_native.h"

/* The sessions' texts may name `families` of the bundled fonts from here on: EB Garamond has faces
 * of every weight, and code is set in JetBrains Mono. Their faces, which session_families_close
 * releases. */
static litryn_font_resource *session_families_open(void)
{
    static const char *const families[] = {"EB Garamond", "JetBrains Mono"};
    const litryn_allocator allocator = litryn_allocator_system();
    const size_t size = litryn_font_catalogue_face_count() * sizeof(litryn_font_resource);
    litryn_font_resource *faces = NULL;
    if (litryn_allocate(allocator, size, _Alignof(litryn_font_resource), (void **)&faces) !=
        LITRYN_OK)
    {
        return NULL;
    }
    memset(faces, 0, size);
    for (size_t k = 0; k < sizeof(families) / sizeof(*families); ++k)
    {
        size_t missing;
        const size_t family =
            litryn_font_catalogue_find((const unsigned char *)families[k], strlen(families[k]));
        if (litryn_font_catalogue_read(allocator, LITRYN_TEST_ROOT "/dependencies/fonts", family,
                                       faces, &missing) != LITRYN_OK)
        {
            fprintf(stderr, "%s is not read\n", families[k]);
        }
    }
    session_native.catalogue = faces;
    return faces;
}

static void session_families_close(litryn_font_resource *faces)
{
    const litryn_allocator allocator = litryn_allocator_system();
    session_native.catalogue = NULL;
    litryn_font_catalogue_release(allocator, faces);
    litryn_deallocate(allocator, faces,
                      litryn_font_catalogue_face_count() * sizeof(litryn_font_resource),
                      _Alignof(litryn_font_resource));
}

#endif
