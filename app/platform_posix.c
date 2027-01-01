#include "platform.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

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

static litryn_platform_status converted(const struct stat *st)
{
    const struct timespec t = modified(st);
    return (litryn_platform_status){.volume = (uint64_t)st->st_dev,
                                    .file = (uint64_t)st->st_ino,
                                    .size = st->st_size > 0 ? (uint64_t)st->st_size : 0,
                                    .modified_seconds = (int64_t)t.tv_sec,
                                    .modified_nanoseconds = (uint32_t)t.tv_nsec,
                                    .kind = S_ISREG(st->st_mode)   ? LITRYN_PLATFORM_REGULAR
                                            : S_ISDIR(st->st_mode) ? LITRYN_PLATFORM_DIRECTORY
                                            : S_ISLNK(st->st_mode) ? LITRYN_PLATFORM_LINK
                                                                   : LITRYN_PLATFORM_OTHER};
}

bool litryn_platform_status_of(const char *path, litryn_platform_status *out)
{
    struct stat st;
    if (stat(path, &st) != 0)
    {
        return false;
    }
    *out = converted(&st);
    return true;
}

bool litryn_platform_link_status(const char *path, litryn_platform_status *out)
{
    struct stat st;
    if (lstat(path, &st) != 0)
    {
        return false;
    }
    *out = converted(&st);
    return true;
}

litryn_result litryn_platform_read_file(litryn_allocator allocator, const char *path, size_t limit,
                                        litryn_vector *out, litryn_platform_status *status)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    struct stat st;
    litryn_result s = LITRYN_OK;
    litryn_vector v = {0};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uintmax_t)st.st_size > limit)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&v, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve(&v, (size_t)st.st_size);
    }
    while (s == LITRYN_OK && v.length < (size_t)st.st_size)
    {
        const ssize_t n =
            read(fd, (unsigned char *)v.data + v.length, (size_t)st.st_size - v.length);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        v.length += (size_t)n;
    }
    unsigned char extra;
    if (s == LITRYN_OK && read(fd, &extra, 1) != 0)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)close(fd);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return s;
    }
    *out = v;
    if (status)
    {
        *status = converted(&st);
    }
    return LITRYN_OK;
}

FILE *litryn_platform_open(const char *path, const char *mode)
{
    return fopen(path, mode);
}

bool litryn_platform_replace_file(const char *path, const void *bytes, size_t length,
                                  const litryn_platform_status *keep,
                                  const litryn_platform_expected *expected)
{
    static const char suffix[] = ".tmp.XXXXXX";
    const size_t path_length = strlen(path);
    if (path_length > SIZE_MAX - sizeof(suffix))
    {
        return false;
    }
    litryn_allocator system = litryn_allocator_system();
    const size_t size = path_length + sizeof(suffix);
    char *temporary = NULL;
    if (litryn_allocate(system, size, 1, (void **)&temporary) != LITRYN_OK)
    {
        return false;
    }
    memcpy(temporary, path, path_length);
    memcpy(temporary + path_length, suffix, sizeof(suffix));
    const int fd = mkstemp(temporary);
    if (fd < 0)
    {
        litryn_deallocate(system, temporary, size, 1);
        return false;
    }
    mode_t mode;
    bool ok = true;
    if (expected)
    {
        struct stat st;
        ok = lstat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, W_OK) == 0;
        mode = ok ? st.st_mode & (mode_t)0777 : 0;
    }
    else
    {
        const mode_t mask = umask(0);
        (void)umask(mask);
        mode = (mode_t)0666 & ~mask;
    }
    size_t offset = 0;
    ok = ok && fchmod(fd, mode) == 0;
    while (ok && offset < length)
    {
        const ssize_t n = write(fd, (const unsigned char *)bytes + offset, length - offset);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            ok = false;
            break;
        }
        offset += (size_t)n;
    }
    if (ok && fsync(fd) != 0)
    {
        ok = false;
    }
    if (close(fd) != 0)
    {
        ok = false;
    }
    litryn_platform_status now;
    if (ok && keep && litryn_platform_status_of(path, &now) &&
        litryn_platform_same_file(keep, &now))
    {
        ok = false;
    }
    if (ok && expected)
    {
        ok = litryn_platform_matches(path, expected);
    }
    if (ok && rename(temporary, path) != 0)
    {
        ok = false;
    }
    if (!ok)
    {
        const int error = errno;
        (void)unlink(temporary);
        errno = error;
    }
    litryn_deallocate(system, temporary, size, 1);
    return ok;
}

bool litryn_platform_make_directory(const char *path)
{
    return mkdir(path, 0777) == 0 || errno == EEXIST;
}

static const char proof_name[] = "/review.pdf";

bool litryn_platform_proof_path(litryn_allocator allocator, litryn_vector *path)
{
    const char *root = getenv("TMPDIR");
    root = root && *root ? root : "/tmp";
    static const char pattern[] = "/litryn-XXXXXX";
    litryn_vector v = {0};
    if (*root != '/' || litryn_vector_init(&v, allocator, 1, 1) != LITRYN_OK ||
        litryn_vector_append(&v, root, strlen(root)) != LITRYN_OK ||
        litryn_vector_append(&v, pattern, sizeof(pattern)) != LITRYN_OK ||
        v.length > SIZE_MAX - sizeof(proof_name) ||
        litryn_vector_reserve(&v, v.length + sizeof(proof_name)) != LITRYN_OK || !mkdtemp(v.data))
    {
        litryn_vector_destroy(&v);
        return false;
    }
    memcpy((char *)v.data + v.length - 1, proof_name, sizeof(proof_name));
    v.length += sizeof(proof_name) - 1;
    *path = v;
    return true;
}

void litryn_platform_proof_release(litryn_vector *path, const char *comparison)
{
    if (path->length)
    {
        if (comparison)
        {
            (void)unlink(comparison);
        }
        (void)unlink(path->data);
        ((char *)path->data)[path->length - sizeof(proof_name)] = 0;
        (void)rmdir(path->data);
        litryn_vector_destroy(path);
    }
}

#ifndef __EMSCRIPTEN__
/* Only an installed program in an absolute PATH directory. An empty PATH entry must
 * never select a program next to the writer's file. */
static bool viewer(litryn_vector *name)
{
    static const char leaf[] = "/pdftoppm";
    for (const char *dir = getenv("PATH"); dir && *dir;)
    {
        const char *end = strchr(dir, ':');
        const size_t n = end ? (size_t)(end - dir) : strlen(dir);
        if (*dir == '/')
        {
            name->length = 0;
            if (litryn_vector_append(name, dir, n) != LITRYN_OK ||
                litryn_vector_append(name, leaf, sizeof(leaf)) != LITRYN_OK)
            {
                return false;
            }
            if (access(name->data, X_OK) == 0)
            {
                return true;
            }
        }
        dir = end ? end + 1 : NULL;
    }
    return false;
}

static bool collect_page(pid_t child, int fd, litryn_vector *png)
{
    bool complete = false;
    unsigned char bytes[16384];
    for (;;)
    {
        const ssize_t n = read(fd, bytes, sizeof(bytes));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            complete = n == 0;
            break;
        }
        if ((size_t)n > LITRYN_PROOF_PNG_LIMIT - png->length ||
            litryn_vector_append(png, bytes, (size_t)n) != LITRYN_OK)
        {
            break;
        }
    }
    if (!complete)
    {
        (void)kill(child, SIGKILL);
    }
    int status;
    pid_t waited;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return complete && waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

bool litryn_platform_proof_page(const char *pdf, size_t page, litryn_vector *png)
{
#ifdef __EMSCRIPTEN__
    (void)pdf;
    (void)page;
    (void)png;
    return false;
#else
    litryn_vector program = {0};
    int ends[2];
    if (litryn_vector_init(&program, png->allocator, 1, 1) != LITRYN_OK || !viewer(&program) ||
        pipe(ends) != 0)
    {
        litryn_vector_destroy(&program);
        return false;
    }
    char number[32];
    char edge[16];
    snprintf(number, sizeof(number), "%zu", page);
    snprintf(edge, sizeof(edge), "%d", LITRYN_PROOF_EDGE);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)close(ends[0]);
        const int input = open(pdf, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        const int quiet = open("/dev/null", O_WRONLY);
        if (input < 0 || quiet < 0)
        {
            _exit(1);
        }
        /* Release each original before reusing its number. The child can inherit
         * a closed standard error, in which case input can be descriptor 2. */
        const int source = dup2(input, STDIN_FILENO);
        (void)close(input);
        const int target = dup2(ends[1], STDOUT_FILENO);
        (void)close(ends[1]);
        const int errors = dup2(quiet, STDERR_FILENO);
        (void)close(quiet);
        if (source < 0 || target < 0 || errors < 0)
        {
            _exit(1);
        }
        /* alarm survives exec. Set it in the child only. */
        (void)alarm(LITRYN_PROOF_TIMEOUT_MS / 1000);
        execl(program.data, "pdftoppm", "-png", "-singlefile", "-scale-to", edge, "-f", number,
              "-l", number, "-", (char *)NULL);
        _exit(1);
    }
    (void)close(ends[1]);
    litryn_vector_destroy(&program);
    const bool ok = child > 0 && collect_page(child, ends[0], png);
    (void)close(ends[0]);
    return ok;
#endif
}

litryn_result litryn_platform_program(litryn_allocator allocator, litryn_vector *out)
{
    char file[PATH_MAX];
#ifdef __APPLE__
    char run[PATH_MAX];
    uint32_t size = sizeof(run);
    const size_t length =
        _NSGetExecutablePath(run, &size) == 0 && realpath(run, file) ? strlen(file) : 0;
#else
    const ssize_t read = readlink("/proc/self/exe", file, sizeof(file));
    const size_t length = read > 0 && (size_t)read < sizeof(file) ? (size_t)read : 0;
#endif
    litryn_result r = litryn_vector_init(out, allocator, 1, 1);
    if (r == LITRYN_OK && length)
    {
        file[length] = '\0';
        r = litryn_vector_append(out, file, length + 1);
    }
    return r;
}

litryn_result litryn_platform_list_directory(litryn_allocator allocator, const char *path,
                                             litryn_vector *out)
{
    DIR *directory = opendir(path);
    if (!directory)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector names = {0};
    litryn_result r = litryn_vector_init(&names, allocator, 1, 1);
    for (const struct dirent *entry; r == LITRYN_OK && (entry = readdir(directory)) != NULL;)
    {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
        {
            r = litryn_platform_name_insert(&names, entry->d_name, strlen(entry->d_name));
        }
    }
    (void)closedir(directory);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&names);
        return r;
    }
    *out = names;
    return LITRYN_OK;
}

void litryn_platform_pause(unsigned milliseconds)
{
    struct timespec wait = {.tv_sec = milliseconds / 1000,
                            .tv_nsec = (long)(milliseconds % 1000) * 1000000L};
    while (nanosleep(&wait, &wait) != 0)
    {
    }
}

void litryn_platform_wait_for_change(const char *const *paths, size_t count, unsigned milliseconds)
{
    (void)paths;
    (void)count;
    litryn_platform_pause(milliseconds);
}

void litryn_platform_binary_streams(void)
{
}

char **litryn_platform_arguments(int argc, char **argv)
{
    (void)argc;
    return argv;
}

int litryn_platform_input_waiting(unsigned milliseconds)
{
    struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
    const int ready = poll(&input, 1, milliseconds > INT32_MAX ? INT32_MAX : (int)milliseconds);
    return ready < 0 ? -1 : ready > 0;
}

int litryn_platform_shell(const char *command)
{
    const int status = system(command);
    return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

clock_t litryn_platform_thread_clock(void)
{
#if defined(CLOCK_THREAD_CPUTIME_ID) && !defined(__EMSCRIPTEN__)
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0 || t.tv_sec < 0 || t.tv_nsec < 0 ||
        (uint64_t)t.tv_sec > UINT64_MAX / CLOCKS_PER_SEC - 1)
    {
        return (clock_t)-1;
    }
    const uint64_t ticks =
        (uint64_t)t.tv_sec * CLOCKS_PER_SEC + (uint64_t)t.tv_nsec / (1000000000 / CLOCKS_PER_SEC);
    /* A 32-bit clock_t holds 35 minutes of microseconds: past them the clock is unavailable. */
    const clock_t now = (clock_t)ticks;
    return (uint64_t)now == ticks ? now : (clock_t)-1;
#else
    return clock();
#endif
}

#ifndef __EMSCRIPTEN__
/* A small text file's bytes (a /proc or cgroup file reports its size as 0 or a page). */
static size_t read_small(const char *path, char *out, size_t capacity)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return 0;
    }
    size_t length = 0;
    while (length < capacity)
    {
        const ssize_t n = read(fd, out + length, capacity - length);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            break;
        }
        length += (size_t)n;
    }
    (void)close(fd);
    return length;
}

bool litryn_platform_cgroup_least_room(const char *mount, const char *membership, uint64_t *out)
{
    /* cgroup v2 is the one line "0::/path". */
    const char *line = strstr(membership, "0::/");
    if (!line || (line != membership && line[-1] != '\n'))
    {
        return false;
    }
    char group[4096];
    const char *end = strchr(line, '\n');
    const size_t path_length = end ? (size_t)(end - line) - 3 : strlen(line + 3);
    if (path_length >= sizeof(group) - 64)
    {
        return false;
    }
    memcpy(group, line + 3, path_length);
    group[path_length] = 0;
    bool limited = false;
    for (size_t at = path_length;;)
    {
        char path[sizeof(group) + 256];
        char max[64];
        char current[64];
        char stat[4096];
        group[at] = 0;
        (void)snprintf(path, sizeof(path), "%s%s/memory.max", mount, group);
        const size_t max_length = read_small(path, max, sizeof(max));
        (void)snprintf(path, sizeof(path), "%s%s/memory.current", mount, group);
        const size_t current_length = read_small(path, current, sizeof(current));
        (void)snprintf(path, sizeof(path), "%s%s/memory.stat", mount, group);
        const size_t stat_length = read_small(path, stat, sizeof(stat));
        uint64_t room;
        if (litryn_platform_cgroup_room(max, max_length, current, current_length,
                                        litryn_platform_cgroup_reclaimable(stat, stat_length),
                                        &room) &&
            (!limited || room < *out))
        {
            *out = room;
            limited = true;
        }
        while (at && group[at - 1] != '/')
        {
            --at;
        }
        if (at <= 1)
        {
            break;
        }
        --at; /* The parent: the path less its last component. */
    }
    return limited;
}
#endif

bool litryn_platform_memory_available(uint64_t *out)
{
#ifdef __EMSCRIPTEN__
    (void)out;
    return false;
#else
    char meminfo[8192];
    const size_t length = read_small("/proc/meminfo", meminfo, sizeof(meminfo));
    uint64_t available = 0;
    uint64_t room = 0;
    bool known = litryn_platform_meminfo_available(meminfo, length, &available);
    char membership[4096];
    membership[read_small("/proc/self/cgroup", membership, sizeof(membership) - 1)] = 0;
    if (litryn_platform_cgroup_least_room("/sys/fs/cgroup", membership, &room))
    {
        available = known && available < room ? available : room;
        known = true;
    }
    if (known)
    {
        *out = available;
    }
    return known;
#endif
}

uint32_t litryn_platform_today(void)
{
    const time_t now = time(NULL);
    struct tm local;
    if (now == (time_t)-1 || !localtime_r(&now, &local) || local.tm_year < -1899 ||
        local.tm_year > 8099)
    {
        return 0;
    }
    return (uint32_t)(local.tm_year + 1900) * 10000u + (uint32_t)(local.tm_mon + 1) * 100u +
           (uint32_t)local.tm_mday;
}
