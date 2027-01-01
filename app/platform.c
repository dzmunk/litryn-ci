#include "platform.h"
#include <string.h>

bool litryn_platform_same_file(const litryn_platform_status *a, const litryn_platform_status *b)
{
    return a->volume == b->volume && a->file == b->file;
}

bool litryn_platform_same_status(const litryn_platform_status *a, const litryn_platform_status *b)
{
    return litryn_platform_same_file(a, b) && a->size == b->size &&
           a->modified_seconds == b->modified_seconds &&
           a->modified_nanoseconds == b->modified_nanoseconds && a->kind == b->kind;
}

bool litryn_platform_matches(const char *path, const litryn_platform_expected *expected)
{
    litryn_platform_status now;
    const litryn_vector *old = expected->bytes;
    litryn_vector read = {0};
    const bool match =
        expected->status.kind == LITRYN_PLATFORM_REGULAR &&
        litryn_platform_link_status(path, &now) &&
        litryn_platform_same_status(&expected->status, &now) &&
        litryn_platform_read_file(old->allocator, path, old->length, &read, &now) == LITRYN_OK &&
        litryn_platform_same_status(&expected->status, &now) && read.length == old->length &&
        (!read.length || !memcmp(read.data, old->data, read.length)) &&
        litryn_platform_link_status(path, &now) &&
        litryn_platform_same_status(&expected->status, &now);
    litryn_vector_destroy(&read);
    return match;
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

/* The number on the line of `text` that `key` (its separator included) starts. */
static bool keyed(const char *text, size_t length, const char *key, uint64_t *out)
{
    const size_t key_length = strlen(key);
    for (size_t line = 0; line < length;)
    {
        if (length - line >= key_length && !memcmp(text + line, key, key_length))
        {
            size_t at = line + key_length;
            return decimal(text, length, &at, out) && at < length && text[at] == '\n';
        }
        const char *end = memchr(text + line, '\n', length - line);
        line = end ? (size_t)(end - text) + 1 : length;
    }
    return false;
}

uint64_t litryn_platform_cgroup_reclaimable(const char *stat, size_t length)
{
    uint64_t inactive;
    uint64_t dirty;
    uint64_t writeback;
    if (!keyed(stat, length, "inactive_file ", &inactive) ||
        !keyed(stat, length, "file_dirty ", &dirty) ||
        !keyed(stat, length, "file_writeback ", &writeback) || dirty > inactive ||
        writeback > inactive - dirty)
    {
        return 0;
    }
    return inactive - dirty - writeback;
}

bool litryn_platform_meminfo_available(const char *text, size_t length, uint64_t *out)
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

bool litryn_platform_cgroup_room(const char *max, size_t max_length, const char *current,
                                 size_t current_length, uint64_t reclaimable, uint64_t *out)
{
    uint64_t limit;
    uint64_t used;
    size_t at = 0;
    size_t used_at = 0;
    if (!decimal(max, max_length, &at, &limit) || (at < max_length && max[at] != '\n') ||
        !decimal(current, current_length, &used_at, &used) ||
        (used_at < current_length && current[used_at] != '\n'))
    {
        return false; /* "max" (no limit), or text this reader does not know. */
    }
    used -= reclaimable < used ? reclaimable : used; /* The files are read one after another. */
    *out = used < limit ? limit - used : 0;
    return true;
}

litryn_result litryn_platform_name_insert(litryn_vector *names, const char *name, size_t length)
{
    const char *const held = names->data;
    size_t at = 0;
    while (at < names->length)
    {
        const char *const other = held + at;
        const size_t other_length = strlen(other);
        const size_t common = other_length < length ? other_length : length;
        const int order = memcmp(name, other, common);
        if (order < 0 || (!order && length < other_length))
        {
            break;
        }
        at += other_length + 1;
    }
    const size_t end = names->length;
    if (length > SIZE_MAX - 1 - end)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_result r = litryn_vector_reserve(names, end + length + 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *const bytes = names->data;
    memmove(bytes + at + length + 1, bytes + at, end - at);
    memcpy(bytes + at, name, length);
    bytes[at + length] = 0;
    names->length = end + length + 1;
    return LITRYN_OK;
}

const char *litryn_platform_last_separator(const char *path)
{
    const char *last = NULL;
    for (const char *p = path; *p; ++p)
    {
#ifdef _WIN32
        if (*p == '/' || *p == '\\')
#else
        if (*p == '/')
#endif
        {
            last = p;
        }
    }
    return last;
}

uint64_t litryn_platform_thread_cpu(void)
{
    _Static_assert(1000000 % CLOCKS_PER_SEC == 0, "a clock tick is whole microseconds");
    const clock_t now = litryn_platform_thread_clock();
    return now == (clock_t)-1 ? UINT64_MAX : (uint64_t)now * (uint64_t)(1000000 / CLOCKS_PER_SEC);
}
