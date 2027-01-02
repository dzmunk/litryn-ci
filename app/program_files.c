#include "program_files.h"
#include "litryn/vector.h"
#include "platform.h"
#include <stddef.h>
#include <string.h>

/* Where this build has them: its checkout, and the font bundle's folder (cmake/NativeHosts.cmake).
 */
#ifndef LITRYN_CHECKOUT
#define LITRYN_CHECKOUT "."
#endif
#ifndef LITRYN_FONT_BUNDLE
#define LITRYN_FONT_BUNDLE "font-bundle"
#endif

/* `name` within `folder`. */
static litryn_result within(litryn_program_files *files, const void *folder, size_t length,
                            const char *name, const char **out)
{
    const size_t rest = strlen(name);
    char *path = NULL;
    const litryn_result r = litryn_held_text_make(&files->text, length + rest, &path);
    if (r == LITRYN_OK)
    {
        memcpy(path, folder, length);
        memcpy(path + length, name, rest);
        *out = path;
    }
    return r;
}

/* The folder `name` beside the program where it is there, else `built`. */
static litryn_result place(litryn_program_files *files, const litryn_vector *beside,
                           const char *name, const char *built, const char **out)
{
    const char *path = NULL;
    const litryn_result r =
        beside->length ? within(files, beside->data, beside->length, name, &path) : LITRYN_OK;
    litryn_platform_status status;
    *out =
        path && litryn_platform_status_of(path, &status) && status.kind == LITRYN_PLATFORM_DIRECTORY
            ? path
            : built;
    return r;
}

litryn_result litryn_program_files_find(litryn_allocator allocator, litryn_program_files *out)
{
    static const char folder[] = "litryn-data/";
    *out = (litryn_program_files){0};
    litryn_held_text_init(&out->text, allocator);
    /* The program's file, then that folder beside it. */
    litryn_vector beside = {0};
    litryn_result r = litryn_platform_program(allocator, &beside);
    if (r == LITRYN_OK && beside.length)
    {
        const char *const program = beside.data;
        const char *const last = litryn_platform_last_separator(program);
        beside.length = last ? (size_t)(last - program) + 1 : 0;
        r = litryn_vector_append(&beside, folder, sizeof(folder) - 1);
    }

    const struct
    {
        const char *name, *built;
        const char **out;
    } places[] = {
        {"fonts", LITRYN_CHECKOUT "/dependencies/fonts", &out->fonts},
        {"font-bundle", LITRYN_FONT_BUNDLE, &out->font_bundle},
        {"hyphenation/packs", LITRYN_CHECKOUT "/dependencies/hyphenation/packs", &out->hyphenation},
        {"starters", LITRYN_CHECKOUT "/examples/starters", &out->starters},
    };

    for (size_t i = 0; r == LITRYN_OK && i < sizeof(places) / sizeof(*places); ++i)
    {
        r = place(out, &beside, places[i].name, places[i].built, places[i].out);
    }
    litryn_vector_destroy(&beside);
    if (r == LITRYN_OK)
    {
        r = within(out, out->fonts, strlen(out->fonts), "/tinos", &out->family);
    }
    return r == LITRYN_OK ? within(out, out->fonts, strlen(out->fonts),
                                   "/stix-two-math/STIXTwoMath-Regular.otf", &out->math_font)
                          : r;
}

void litryn_program_files_release(litryn_program_files *files)
{
    litryn_held_text_destroy(&files->text);
    *files = (litryn_program_files){0};
}
