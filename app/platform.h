#ifndef LITRYN_PLATFORM_H
#define LITRYN_PLATFORM_H
#include "litryn/vector.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* The programs' one view of the operating system (DEVELOPMENT "Platform layer"): file status,
 * reading, writing and directories; waiting for a change; standard streams and arguments;
 * processes; available memory. The engine makes no such call. platform_posix.c serves Linux, macOS
 * and Emscripten, platform_windows.c Windows, and platform.c holds what both share. A path is UTF-8
 * bytes, separated by '/' (and on Windows also '\'); the Windows side converts it to a wide path
 * here and nowhere else. */

typedef enum litryn_platform_kind
{
    LITRYN_PLATFORM_OTHER,
    LITRYN_PLATFORM_REGULAR,
    LITRYN_PLATFORM_DIRECTORY,
    LITRYN_PLATFORM_LINK /* Only from litryn_platform_link_status: a symbolic link or junction. */
} litryn_platform_kind;

/* A file as the system reports it. Its identity is the pair (volume, file): POSIX's device and
 * inode; Windows' volume serial number and file index. The modification time is the system's
 * whole precision: nanoseconds where POSIX has them, 100 ns on Windows. */
typedef struct litryn_platform_status
{
    uint64_t volume, file;
    uint64_t size;
    int64_t modified_seconds; /* Since 1970-01-01 UTC. */
    uint32_t modified_nanoseconds;
    litryn_platform_kind kind;
} litryn_platform_status;

/* The status of the file `path` names, through links; false (errno set) when it has none. */
bool litryn_platform_status_of(const char *path, litryn_platform_status *out);
/* The same without following a final link: a link reports LITRYN_PLATFORM_LINK. */
bool litryn_platform_link_status(const char *path, litryn_platform_status *out);
/* Whether two statuses are one file. */
bool litryn_platform_same_file(const litryn_platform_status *, const litryn_platform_status *);
/* Whether two statuses are one file standing alike: its size and modification time too. */
bool litryn_platform_same_status(const litryn_platform_status *, const litryn_platform_status *);

/* The regular file at `path`, whole, into a new byte vector over `allocator`, at most `limit`
 * bytes (LITRYN_ERROR_LIMIT past it, or when it is not a regular file), with its status when
 * `status` is not NULL. LITRYN_ERROR_INVALID_ARGUMENT when it cannot be opened or read whole. */
litryn_result litryn_platform_read_file(litryn_allocator allocator, const char *path, size_t limit,
                                        litryn_vector *out, litryn_platform_status *status);
/* fopen of a UTF-8 path. */
FILE *litryn_platform_open(const char *path, const char *mode);

typedef struct litryn_platform_expected
{
    litryn_platform_status status;
    const litryn_vector *bytes;
} litryn_platform_expected;

/* Reread immediately before replacement. The expected bytes, identity and status must still
 * match a regular file, without following a final link. */
bool litryn_platform_matches(const char *path, const litryn_platform_expected *);

/* Writes `bytes` to a new temporary file beside `path`, flushed to the disk, and renames it over
 * `path`; unless `path` names `keep` by then (when not NULL), which is never replaced. The file
 * is an ordinary one: on POSIX readable and writable as the process's umask allows. False when
 * any step fails, leaving no temporary file behind. With `expected`, replace only that exact
 * source file, keeping its permissions. */
bool litryn_platform_replace_file(const char *path, const void *bytes, size_t length,
                                  const litryn_platform_status *keep,
                                  const litryn_platform_expected *expected);
/* Reserve a fresh directory for a temporary proof, returning the absolute UTF-8 name of the
 * PDF inside, terminated by a zero byte. Release removes the optional comparison beside the
 * PDF, the PDF and the directory. */
bool litryn_platform_proof_path(litryn_allocator, litryn_vector *path);
void litryn_platform_proof_release(litryn_vector *path, const char *comparison);

/* Run pdftoppm from PATH on one page of this private proof. Standard input is the PDF,
 * standard output goes to an empty byte vector, never to the program's own streams. No
 * shell or persistent image file. The caller discards the bytes on any failure. */
enum
{
    LITRYN_PROOF_EDGE = 1230,
    LITRYN_PROOF_TIMEOUT_MS = 30000,
    LITRYN_PROOF_PNG_LIMIT = 8 * 1024 * 1024
};

bool litryn_platform_proof_page(const char *pdf, size_t page, litryn_vector *png);
/* Makes the directory `path`: true when made or when one is there. */
bool litryn_platform_make_directory(const char *path);
/* The names in the directory `path` but "." and "..", each followed by a zero byte, in byte
 * order, into a new byte vector over `allocator`. */
litryn_result litryn_platform_list_directory(litryn_allocator allocator, const char *path,
                                             litryn_vector *out);
/* Adds `name`, of `length` bytes, and a zero byte to `names` (as litryn_platform_list_directory
 * makes them) in byte order: for the two sides. */
litryn_result litryn_platform_name_insert(litryn_vector *names, const char *name, size_t length);
/* The last separator in `path` ('/', and on Windows also '\'), or NULL. */
const char *litryn_platform_last_separator(const char *path);
/* The file of the program that runs, a link to it followed, and a zero byte into a new byte vector
 * over `allocator`; nothing where the system does not tell it, as in a browser. */
litryn_result litryn_platform_program(litryn_allocator allocator, litryn_vector *out);

/* Returns after `milliseconds`. */
void litryn_platform_pause(unsigned milliseconds);
/* Returns after at most `milliseconds`, sooner when the system reports a change in a directory
 * holding one of the `count` files at `paths` (Windows); the caller reads their status again to
 * know whether one of them changed. Elsewhere it pauses. */
void litryn_platform_wait_for_change(const char *const *paths, size_t count, unsigned milliseconds);

/* Sets standard input, output and error to carry bytes as they are: Windows would otherwise
 * translate line endings. */
void litryn_platform_binary_streams(void);
/* The program's arguments as UTF-8: on Windows read again from the wide command line and held
 * until the process ends; elsewhere `argv` itself. NULL when they cannot be held. */
char **litryn_platform_arguments(int argc, char **argv);
/* Whether standard input has bytes waiting, or has ended, within `milliseconds`: 1 when it does,
 * 0 when the time passed, -1 when it cannot be told. */
int litryn_platform_input_waiting(unsigned milliseconds);
/* Runs `command` with the system's POSIX shell, `sh -c COMMAND` (on Windows the `sh` on PATH, as
 * Git for Windows gives), and waits for it: its exit status, or -1 when it did not run or end. */
int litryn_platform_shell(const char *command);

/* The calling thread's CPU time in clock()'s units (CLOCKS_PER_SEC): POSIX's
 * CLOCK_THREAD_CPUTIME_ID, Windows' GetThreadTimes (user and kernel time), else clock(), which the
 * pinned Emscripten process shim gives as elapsed time. (clock_t)-1 when unavailable. */
clock_t litryn_platform_thread_clock(void);
/* The same reading in microseconds, so that intervals read with one and nested in an interval read
 * with the other never sum past it. UINT64_MAX when unavailable. */
uint64_t litryn_platform_thread_cpu(void);

/* Today's date in this computer's local time, year * 10000 + month * 100 + day: the date given to
 * a composition (LANGUAGE "\\today"). Zero when the clock cannot be read. */
uint32_t litryn_platform_today(void);

/* The memory the system says is available to the process, in bytes: on Linux the least of
 * /proc/meminfo's MemAvailable and the room of the process's cgroup v2 and its ancestors, both of
 * which count file data the kernel can drop as room; on Windows the available physical memory.
 * False where the system says neither. */
bool litryn_platform_memory_available(uint64_t *out);
/* The parts read on Linux, apart for tests. MemAvailable from /proc/meminfo's text, in bytes; false
 * when absent or malformed. */
bool litryn_platform_meminfo_available(const char *, size_t, uint64_t *);
/* The file data a cgroup can drop at once, from its memory.stat text: inactive_file, the file pages
 * the kernel reclaims first (shared memory and tmpfs are not among them), less file_dirty and
 * file_writeback, which are written out before they go. Zero when a count is absent or malformed.
 */
uint64_t litryn_platform_cgroup_reclaimable(const char *, size_t);
/* A cgroup's room from its memory.max and memory.current texts and the bytes of current it can
 * drop: never more than max. False when unlimited ("max") or malformed; zero when what cannot be
 * dropped is past max. */
bool litryn_platform_cgroup_room(const char *, size_t, const char *, size_t, uint64_t, uint64_t *);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
/* The least room of the cgroup v2 a /proc/self/cgroup text names and its ancestors, their files
 * under `mount`; false when none is limited, or the text names no cgroup v2. */
bool litryn_platform_cgroup_least_room(const char *mount, const char *membership, uint64_t *);
#endif
#endif
