#ifndef LITRYN_WATCH_H
#define LITRYN_WATCH_H
#include "held_text.h"
#include "litryn/vector.h"
#include "platform.h"
#include <stdbool.h>

/* The files one run of `litryn compile --watch` read, and how each stood when read, so that a
 * save of any of them starts the next run (PUBLISHING_SDK "Compile flags and rendering entry
 * points"). Each file's status is read again until one differs, by its presence, identity, size or
 * modification time, as a save in place or by renaming a new file over it changes; between reads
 * the command waits out the interval, or less where the system reports a change in one of the
 * files' directories (litryn_platform_wait_for_change). The engine knows nothing of it: watching is
 * the command line's. */
typedef struct litryn_watch
{
    litryn_vector files;    /* litryn_watch_file, each path once. */
    litryn_held_text paths; /* Their paths, whole. */
} litryn_watch;

/* Begins an empty list over `allocator`. */
litryn_result litryn_watch_init(litryn_watch *, litryn_allocator allocator);

/* Records `path`, standing as `status` (NULL when nothing is there, so that its coming starts the
 * next run): the first record of a path is kept, whole, however long. */
litryn_result litryn_watch_note(litryn_watch *, const char *path,
                                const litryn_platform_status *status);

/* Forgets every file, for the next run's reads. */
void litryn_watch_clear(litryn_watch *);

size_t litryn_watch_count(const litryn_watch *);
/* Compare once and update the recorded statuses, without waiting. */
bool litryn_watch_changed(litryn_watch *);

/* Blocks, reading each file's status every `interval_ms` milliseconds, until one differs from its
 * record; then on until the files stand still for one interval, so that a save written in parts
 * is read whole. The records then hold the files as they stand. False only when there is nothing
 * to watch. */
bool litryn_watch_wait(litryn_watch *, unsigned interval_ms);

void litryn_watch_destroy(litryn_watch *);
#endif
