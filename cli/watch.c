#include "watch.h"
#include <string.h>

typedef struct litryn_watch_file
{
    const char *path; /* Held in the watch's paths. */
    litryn_platform_status status;
    bool present;
} litryn_watch_file;

litryn_result litryn_watch_init(litryn_watch *watch, litryn_allocator allocator)
{
    *watch = (litryn_watch){0};
    litryn_held_text_init(&watch->paths, allocator);
    return litryn_vector_init(&watch->files, allocator, sizeof(litryn_watch_file),
                              _Alignof(litryn_watch_file));
}

litryn_result litryn_watch_note(litryn_watch *watch, const char *path,
                                const litryn_platform_status *status)
{
    const litryn_watch_file *files = watch->files.data;
    for (size_t i = 0; i < watch->files.length; ++i)
    {
        if (!strcmp(files[i].path, path))
        {
            return LITRYN_OK;
        }
    }
    litryn_watch_file file = {.present = status != NULL};
    const litryn_result held = litryn_held_text_copy(&watch->paths, path, &file.path);
    if (held != LITRYN_OK)
    {
        return held;
    }
    if (status)
    {
        file.status = *status;
    }
    return litryn_vector_append(&watch->files, &file, 1);
}

void litryn_watch_clear(litryn_watch *watch)
{
    litryn_vector_clear(&watch->files);
    litryn_held_text_destroy(&watch->paths);
}

size_t litryn_watch_count(const litryn_watch *watch)
{
    return watch->files.length;
}

/* Reads each file's status again: whether one stands otherwise than last read, which it then
 * holds. */
bool litryn_watch_changed(litryn_watch *watch)
{
    litryn_watch_file *files = watch->files.data;
    const size_t count = watch->files.length;
    bool differs = false;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_platform_status status;
        const bool present = litryn_platform_status_of(files[i].path, &status);
        if (present != files[i].present ||
            (present && !litryn_platform_same_status(&status, &files[i].status)))
        {
            differs = true;
        }
        files[i].present = present;
        files[i].status = present ? status : (litryn_platform_status){0};
    }
    return differs;
}

bool litryn_watch_wait(litryn_watch *watch, unsigned interval_ms)
{
    litryn_watch_file *files = watch->files.data;
    const size_t count = watch->files.length;
    if (!count)
    {
        return false;
    }
    /* Their paths, for the system to report changes beside them; without room for that list, the
     * wait is the interval's. */
    const char **paths = NULL;
    const litryn_allocator allocator = watch->files.allocator;
    const bool listed = count <= SIZE_MAX / sizeof(*paths) &&
                        litryn_allocate(allocator, count * sizeof(*paths), _Alignof(const char *),
                                        (void **)&paths) == LITRYN_OK;
    for (size_t i = 0; listed && i < count; ++i)
    {
        paths[i] = files[i].path;
    }
    while (!litryn_watch_changed(watch))
    {
        litryn_platform_wait_for_change(paths, listed ? count : 0, interval_ms);
    }
    if (listed)
    {
        litryn_deallocate(allocator, paths, count * sizeof(*paths), _Alignof(const char *));
    }
    /* Until the files stand still for a whole interval: a save may write in parts. */
    do
    {
        litryn_platform_pause(interval_ms);
    } while (litryn_watch_changed(watch));
    return true;
}

void litryn_watch_destroy(litryn_watch *watch)
{
    litryn_vector_destroy(&watch->files);
    litryn_held_text_destroy(&watch->paths);
}
