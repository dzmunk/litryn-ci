#include "native_policy.h"
#include "platform.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#endif
#ifdef LITRYN_TEXT_LIANG
#include "hyphenation_liang.h"
#endif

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
    /* In inches: 796/127 by 1231/127. */
    const litryn_quantity_length width = {.absolute = {796, 127, false}, .em = {0, 1, false}};
    const litryn_quantity_length height = {.absolute = {1231, 127, false}, .em = {0, 1, false}};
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
    litryn_layout_unit inch;
    litryn_layout_unit leading;
    litryn_layout_unit above;
    if (!point_measure("72", &inch) || litryn_layout_scale_ratio(inch, 1, 5, &leading) ||
        litryn_layout_scale_ratio(leading, 10, 13, &above))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_line_geometry_strut){.above_baseline = above, .below_baseline = leading - above};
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

litryn_result litryn_native_spacing(void *u, const litryn_line_geometry_space_request *q,
                                    litryn_line_geometry_space *out)
{
    unsigned heading = 0;
    if (u != NULL)
    {
        litryn_text_itemization_view view;
        const litryn_result s = litryn_text_itemization_get(u, &view);
        if (s != LITRYN_OK || q->paragraph >= view.paragraph_count)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        heading = litryn_text_paragraph_of(&view, q->paragraph)->heading_level;
    }
    litryn_line_geometry_space spacing;
    if (!default_measure(LITRYN_PUBLISHING_SPACE_BEFORE, heading, &spacing.before) ||
        !default_measure(LITRYN_PUBLISHING_SPACE_AFTER, heading, &spacing.after))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = spacing;
    return LITRYN_OK;
}

/* A decimal number from its text at *at, which moves past it. */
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

size_t litryn_native_memory_quota(void)
{
#ifdef __EMSCRIPTEN__
    /* The module's maximum memory, past which its allocations fail as they would. */
    return emscripten_get_heap_max();
#else
    uint64_t available;
    return litryn_platform_memory_available(&available) ? litryn_native_memory_headroom(available)
                                                        : SIZE_MAX;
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
    litryn_platform_status st;
    if (fetched == 2 && !litryn_platform_status_of(path, &st) && errno == ENOENT)
    {
        *out = LITRYN_HYPHENATION_LIANG_ABSENT;
        return LITRYN_OK;
    }
    litryn_vector read = {0};
    const litryn_result r =
        litryn_platform_read_file(bytes->allocator, path, PACK_BYTES, &read, NULL);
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
        (void)remove(path);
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

bool litryn_native_hyphenation_next(const struct litryn_hyphenation_liang_registry *registry,
                                    litryn_native_hyphenation_file *file)
{
#ifdef LITRYN_TEXT_LIANG
    litryn_hyphenation_liang_file asked = {.name = file->name};
    if (!litryn_hyphenation_liang_registry_next(registry, &asked))
    {
        return false;
    }
    *file =
        (litryn_native_hyphenation_file){.name = asked.name,
                                         .digest = asked.digest,
                                         .missing = asked.state == LITRYN_HYPHENATION_LIANG_ABSENT};
    return true;
#else
    (void)registry;
    (void)file;
    return false;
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
