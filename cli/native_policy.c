#include "native_policy.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#endif
#ifdef LITRYN_TEXT_LIANG
#include "hyphenation_liang.h"
#endif

litryn_result litryn_native_read_file(litryn_allocator a, const char *path, size_t cap,
                                      litryn_vector *out, struct stat *metadata)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    struct stat st;
    litryn_result s = LITRYN_OK;
    litryn_vector v = {0};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uintmax_t)st.st_size > cap)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&v, a, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve(&v, (size_t)st.st_size);
    }
    while (s == LITRYN_OK && v.length < (size_t)st.st_size)
    {
        ssize_t n = read(fd, (unsigned char *)v.data + v.length, (size_t)st.st_size - v.length);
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
    }
    else
    {
        *out = v;
        *metadata = st;
    }
    return s;
}

/* A whole number of points, as a layout length. */
static bool point_measure(const char *s, litryn_layout_unit *out)
{
    unsigned n = 0;
    if (!*s)
    {
        return false;
    }
    for (; *s; ++s)
    {
        if (*s < '0' || *s > '9' || n > 10000)
        {
            return false;
        }
        n = n * 10 + (unsigned)(*s - '0');
    }
    if (!n || n > 10000)
    {
        return false;
    }
    litryn_quantity v;
    litryn_quantity_outcome outcome;
    if (litryn_quantity_scalar(n, 1, false, &outcome, &v) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    if (litryn_quantity_from_unit(v, LITRYN_QUANTITY_PT, &outcome, &v) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    return litryn_layout_from_length(v.as.length, out) == LITRYN_OK;
}

bool litryn_native_default_body(litryn_layout_unit *measure, litryn_layout_unit *extent)
{
    /* In inches: 1719/254 by 2589/254. */
    const litryn_quantity_length width = {.absolute = {1719, 254, false}, .em = {0, 1, false}};
    const litryn_quantity_length height = {.absolute = {2589, 254, false}, .em = {0, 1, false}};
    return litryn_layout_from_length(width, measure) == LITRYN_OK &&
           litryn_layout_from_length(height, extent) == LITRYN_OK;
}

litryn_result litryn_native_strut(void *u, const litryn_line_geometry_strut_request *q,
                                  litryn_line_geometry_strut *out)
{
    (void)u;
    (void)q;
    /* The default leading, 1.2em of the default 12pt (LANGUAGE §6): 72pt / 5, ten thirteenths of
     * it above the baseline. */
    litryn_layout_unit inch, leading, above;
    if (!point_measure("72", &inch) || litryn_layout_scale_ratio(inch, 1, 5, &leading) ||
        litryn_layout_scale_ratio(leading, 10, 13, &above))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_line_geometry_strut){above, leading - above};
    return LITRYN_OK;
}

/* Layout's length for `field` where nothing writes it, in layout units; zero is none. */
static bool default_measure(litryn_publishing_paragraph_field field, unsigned heading,
                            litryn_layout_unit *out)
{
    litryn_quantity_length length;
    if (!litryn_publishing_paragraph_default(field, heading, &length))
    {
        return false;
    }
    *out = 0;
    return !length.absolute.numerator || litryn_layout_from_length(length, out) == LITRYN_OK;
}

litryn_result litryn_native_spacing(void *u, const litryn_block_layout_spacing_request *q,
                                    litryn_block_layout_spacing *out)
{
    unsigned heading = 0;
    if (u != NULL)
    {
        litryn_text_itemization_view view;
        const litryn_result s = litryn_text_itemization_get(u, &view);
        if (s != LITRYN_OK || q->input_paragraph >= view.paragraph_count)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        heading = view.paragraphs[q->input_paragraph].heading_level;
    }
    litryn_block_layout_spacing spacing;
    if (!default_measure(LITRYN_PUBLISHING_SPACE_BEFORE, heading, &spacing.before) ||
        !default_measure(LITRYN_PUBLISHING_SPACE_AFTER, heading, &spacing.after))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = spacing;
    return LITRYN_OK;
}

/* A decimal number of bytes from its text, optionally followed by " kB" (meminfo's KiB). */
static bool decimal(const char *text, size_t length, size_t *at, uint64_t *out)
{
    uint64_t n = 0;
    const size_t start = *at;
    for (; *at < length && text[*at] >= '0' && text[*at] <= '9'; ++*at)
    {
        const unsigned digit = (unsigned)(text[*at] - '0');
        if (n > (UINT64_MAX - digit) / 10)
        {
            return false;
        }
        n = n * 10 + digit;
    }
    *out = n;
    return *at > start;
}

bool litryn_native_meminfo_available(const char *text, size_t length, uint64_t *out)
{
    static const char key[] = "MemAvailable:";
    for (size_t line = 0; line < length;)
    {
        if (length - line >= sizeof(key) - 1 && !memcmp(text + line, key, sizeof(key) - 1))
        {
            size_t at = line + sizeof(key) - 1;
            while (at < length && text[at] == ' ')
            {
                ++at;
            }
            uint64_t kib;
            if (!decimal(text, length, &at, &kib) || length - at < 3 ||
                memcmp(text + at, " kB", 3) || kib > UINT64_MAX / 1024)
            {
                return false;
            }
            *out = kib * 1024;
            return true;
        }
        const char *end = memchr(text + line, '\n', length - line);
        line = end ? (size_t)(end - text) + 1 : length;
    }
    return false;
}

bool litryn_native_cgroup_room(const char *max, size_t max_length, const char *current,
                               size_t current_length, uint64_t *out)
{
    uint64_t limit, used;
    size_t at = 0, used_at = 0;
    if (!decimal(max, max_length, &at, &limit) || (at < max_length && max[at] != '\n') ||
        !decimal(current, current_length, &used_at, &used) ||
        (used_at < current_length && current[used_at] != '\n'))
    {
        return false; /* "max" (no limit), or text this reader does not know. */
    }
    *out = used < limit ? limit - used : 0;
    return true;
}

size_t litryn_native_memory_headroom(uint64_t available)
{
    const uint64_t floor = (uint64_t)64 << 20;
    uint64_t headroom = available / 8 > floor ? available / 8 : floor;
    headroom = headroom < available / 2 ? headroom : available / 2;
    const uint64_t quota = available - headroom;
    return quota < SIZE_MAX ? (size_t)quota : SIZE_MAX;
}

bool litryn_native_memory_size(const char *text, size_t *out)
{
    const size_t length = strlen(text);
    size_t at = 0;
    uint64_t n;
    if (!decimal(text, length, &at, &n) || !n)
    {
        return false;
    }
    static const char units[] = "KMGT";
    if (at + 1 == length)
    {
        const char *unit = memchr(units, text[at], sizeof(units) - 1);
        if (!unit)
        {
            return false;
        }
        for (const char *u = units; u <= unit; ++u)
        {
            if (n > UINT64_MAX / 1024)
            {
                return false;
            }
            n *= 1024;
        }
    }
    else if (at != length)
    {
        return false;
    }
    if (n > SIZE_MAX)
    {
        return false;
    }
    *out = (size_t)n;
    return true;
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

/* The least room of the process's cgroup v2 and its ancestors; false when none is limited. */
static bool cgroup_room(uint64_t *out)
{
    char membership[4096];
    const size_t length = read_small("/proc/self/cgroup", membership, sizeof(membership) - 1);
    membership[length] = 0;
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
        char path[4200], max[64], current[64];
        group[at] = 0;
        (void)snprintf(path, sizeof(path), "/sys/fs/cgroup%s/memory.max", group);
        const size_t max_length = read_small(path, max, sizeof(max));
        (void)snprintf(path, sizeof(path), "/sys/fs/cgroup%s/memory.current", group);
        const size_t current_length = read_small(path, current, sizeof(current));
        uint64_t room;
        if (litryn_native_cgroup_room(max, max_length, current, current_length, &room) &&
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

size_t litryn_native_memory_quota(void)
{
#ifdef __EMSCRIPTEN__
    /* The module's maximum memory, past which its allocations fail as they would. */
    return emscripten_get_heap_max();
#else
    char meminfo[8192];
    const size_t length = read_small("/proc/meminfo", meminfo, sizeof(meminfo));
    uint64_t available = 0, room = 0;
    bool known = litryn_native_meminfo_available(meminfo, length, &available);
    if (cgroup_room(&room))
    {
        available = known && available < room ? available : room;
        known = true;
    }
    return known ? litryn_native_memory_headroom(available) : SIZE_MAX;
#endif
}

#ifdef LITRYN_TEXT_LIANG
#ifdef __EMSCRIPTEN__
/* Fetches the pack at `path` into the module's file system (apps/editor/browser/engine.mjs checks
 * its bytes): 1 when it is there, 0 when it could not be had, -1 when the release has none; 2 where
 * the module's host fetches nothing (a Wasm build of litryn compile), which reads the directory
 * as a native host does. */
EM_JS(int, browser_fetch_pack, (const char *path),
      { return globalThis.litrynFetchPack ? globalThis.litrynFetchPack(UTF8ToString(path)) : 2; })
#endif

/* A pack file's largest size: far past any hyph-utf8 language's. */
#define PACK_BYTES ((size_t)64 << 20)

static litryn_result load_pack(void *user, const char *file, size_t length, litryn_vector *bytes,
                               litryn_hyphenation_liang_supply *out)
{
    const char *directory = user;
    /* Only a stem's own letters, digits and hyphens, then one dot and the kind's letters, name a
     * file, so no name reaches outside the directory. */
    bool name = length && length <= 80 && file[0] != '-' && file[0] != '.';
    size_t dots = 0;
    for (size_t i = 0; name && i < length; ++i)
    {
        const char c = file[i];
        dots += c == '.';
        name = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && !dots) || c == '.';
    }
    const size_t room = strlen(directory);
    char path[4096];
    if (!name || dots != 1 || file[length - 1] == '.' || room > sizeof(path) - 82)
    {
        *out = LITRYN_HYPHENATION_LIANG_ABSENT;
        return LITRYN_OK;
    }
    memcpy(path, directory, room);
    path[room] = '/';
    memcpy(path + room + 1, file, length);
    path[room + 1 + length] = '\0';
#ifdef __EMSCRIPTEN__
    const int fetched = browser_fetch_pack(path);
    if (fetched <= 0)
    {
        *out = fetched ? LITRYN_HYPHENATION_LIANG_ABSENT : LITRYN_HYPHENATION_LIANG_UNAVAILABLE;
        return LITRYN_OK;
    }
#else
    const int fetched = 2;
#endif
    struct stat st;
    if (fetched == 2 && stat(path, &st) != 0 && errno == ENOENT)
    {
        *out = LITRYN_HYPHENATION_LIANG_ABSENT;
        return LITRYN_OK;
    }
    litryn_vector read = {0};
    struct stat ignored;
    const litryn_result r =
        litryn_native_read_file(bytes->allocator, path, PACK_BYTES, &read, &ignored);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return r;
    }
    *out = r == LITRYN_OK ? LITRYN_HYPHENATION_LIANG_LOADED : LITRYN_HYPHENATION_LIANG_UNAVAILABLE;
    if (r == LITRYN_OK)
    {
        litryn_vector_destroy(bytes);
        *bytes = read;
    }
    if (fetched == 1)
    {
        /* The module's copy is the registry's now; the browser's cache keeps the file. */
        (void)unlink(path);
    }
    return LITRYN_OK;
}
#endif

litryn_result litryn_native_hyphenation_create(litryn_allocator allocator, const char *directory,
                                               struct litryn_hyphenation_liang_registry **out)
{
    if (!out || !directory)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
#ifdef LITRYN_TEXT_LIANG
    return litryn_hyphenation_liang_registry_create(allocator, load_pack, (void *)directory, out);
#else
    (void)allocator;
    return LITRYN_OK;
#endif
}

void litryn_native_hyphenation_destroy(struct litryn_hyphenation_liang_registry *registry)
{
#ifdef LITRYN_TEXT_LIANG
    litryn_hyphenation_liang_registry_destroy(registry);
#else
    (void)registry;
#endif
}

const char *
litryn_native_hyphenation_wanted(const struct litryn_hyphenation_liang_registry *registry,
                                 const char *language, size_t length)
{
#ifdef LITRYN_TEXT_LIANG
    return registry && litryn_hyphenation_liang_registry_state(registry, language, length) ==
                           LITRYN_HYPHENATION_LIANG_UNASKED
               ? litryn_hyphenation_liang_pack(language, length)
               : NULL;
#else
    (void)registry;
    (void)language;
    (void)length;
    return NULL;
#endif
}

bool litryn_native_hyphenation_retry(struct litryn_hyphenation_liang_registry *registry)
{
#ifdef LITRYN_TEXT_LIANG
    return litryn_hyphenation_liang_registry_retry(registry);
#else
    (void)registry;
    return false;
#endif
}
