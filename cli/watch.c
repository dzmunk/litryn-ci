#include "watch.h"
#include <string.h>
#include <time.h>

typedef struct litryn_watch_file
{
    const char *path; /* Held in the watch's paths. */
    struct stat status;
    bool present;
} litryn_watch_file;

litryn_result litryn_watch_init(litryn_watch *watch, litryn_allocator allocator)
{
    *watch = (litryn_watch){0};
    litryn_held_text_init(&watch->paths, allocator);
    return litryn_vector_init(&watch->files, allocator, sizeof(litryn_watch_file),
                              _Alignof(litryn_watch_file));
}

litryn_result litryn_watch_note(litryn_watch *watch, const char *path, const struct stat *status)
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

/* The modification time to the nanosecond. POSIX names it st_mtim; macOS has st_mtime and
 * st_mtimensec under strict POSIX (as this build compiles), st_mtimespec otherwise. */
static struct timespec modified(const struct stat *status)
{
#if defined(__APPLE__) && defined(_POSIX_C_SOURCE) && !defined(_DARWIN_C_SOURCE)
    return (struct timespec){.tv_sec = status->st_mtime, .tv_nsec = status->st_mtimensec};
#elif defined(__APPLE__)
    return status->st_mtimespec;
#else
    return status->st_mtim;
#endif
}

static bool same(const struct stat *a, const struct stat *b)
{
    const struct timespec ta = modified(a);
    const struct timespec tb = modified(b);
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           ta.tv_sec == tb.tv_sec && ta.tv_nsec == tb.tv_nsec;
}

/* Reads each file's status again: whether one stands otherwise than last read, which it then
 * holds. */
static bool changed(litryn_watch_file *files, size_t count)
{
    bool differs = false;
    for (size_t i = 0; i < count; ++i)
    {
        struct stat status;
        const bool present = stat(files[i].path, &status) == 0;
        if (present != files[i].present || (present && !same(&status, &files[i].status)))
        {
            differs = true;
        }
        files[i].present = present;
        files[i].status = present ? status : (struct stat){0};
    }
    return differs;
}

static void pause_for(unsigned interval_ms)
{
    struct timespec wait = {.tv_sec = interval_ms / 1000,
                            .tv_nsec = (long)(interval_ms % 1000) * 1000000L};
    while (nanosleep(&wait, &wait) != 0)
    {
    }
}

bool litryn_watch_wait(litryn_watch *watch, unsigned interval_ms)
{
    litryn_watch_file *files = watch->files.data;
    const size_t count = watch->files.length;
    if (!count)
    {
        return false;
    }
    while (!changed(files, count))
    {
        pause_for(interval_ms);
    }
    /* Until the files stand still: a save may write in parts. */
    do
    {
        pause_for(interval_ms);
    } while (changed(files, count));
    return true;
}

void litryn_watch_destroy(litryn_watch *watch)
{
    litryn_vector_destroy(&watch->files);
    litryn_held_text_destroy(&watch->paths);
}
