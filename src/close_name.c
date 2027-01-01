#include "close_name.h"
#include <stdint.h>
#include <string.h>

static unsigned char folded(unsigned char c, bool fold)
{
    return fold && c >= 'A' && c <= 'Z' ? (unsigned char)(c | 0x20) : c;
}

/* Which letters a name is written with, ASCII case aside: a bit is one of them, or several. */
static litryn_u32 letters_of(const unsigned char *name, size_t length)
{
    litryn_u32 letters = 0;
    for (size_t i = 0; i < length; ++i)
    {
        letters |= UINT32_C(1) << (name[i] & 31u);
    }
    return letters;
}

/* Whether `set` has more than `most` bits. */
static bool more_than(litryn_u32 set, size_t most)
{
    for (; most; --most)
    {
        set &= set - 1;
    }
    return set != 0;
}

/* Edits between a[0 .. n) and b[0 .. m), m at most n + 2, in the search's rows; `fold` ignores
 * ASCII case. */
static size_t edits(const litryn_close_name *search, const unsigned char *a, size_t n,
                    const unsigned char *b, size_t m, bool fold)
{
    const size_t stride = search->length + 3;
    size_t *const rows = search->rows;
    for (size_t k = 0; k <= m; ++k)
    {
        rows[k] = k;
    }
    for (size_t i = 1; i <= n; ++i)
    {
        size_t *row = rows + (i % 3) * stride;
        const size_t *above = rows + ((i + 2) % 3) * stride;
        const size_t *twice = rows + ((i + 1) % 3) * stride;
        row[0] = i;
        for (size_t k = 1; k <= m; ++k)
        {
            const unsigned char x = folded(a[i - 1], fold);
            const unsigned char y = folded(b[k - 1], fold);
            size_t best = above[k - 1] + (x != y);
            best = above[k] + 1 < best ? above[k] + 1 : best;
            best = row[k - 1] + 1 < best ? row[k - 1] + 1 : best;
            if (i > 1 && k > 1 && x == folded(b[k - 2], fold) && folded(a[i - 2], fold) == y &&
                twice[k - 2] + 1 < best)
            {
                best = twice[k - 2] + 1;
            }
            row[k] = best;
        }
    }
    return rows[(n % 3) * stride + m];
}

litryn_result litryn_close_name_start(litryn_close_name *search, litryn_allocator allocator,
                                      const unsigned char *written, size_t length)
{
    search->written = written;
    search->length = length;
    search->letters = letters_of(written, length);
    search->count = 0;
    search->same = false;
    search->allocator = allocator;
    search->rows = search->inline_rows;
    if (length <= LITRYN_CLOSE_NAME_INLINE)
    {
        return LITRYN_OK;
    }
    if (length > SIZE_MAX / sizeof(size_t) / 3 - 3)
    {
        search->rows = NULL;
        return LITRYN_ERROR_OVERFLOW;
    }
    void *rows = NULL;
    const litryn_result r =
        litryn_allocate(allocator, 3 * (length + 3) * sizeof(size_t), _Alignof(size_t), &rows);
    search->rows = r == LITRYN_OK ? rows : NULL;
    return r;
}

void litryn_close_name_finish(litryn_close_name *search)
{
    if (search && search->rows && search->rows != search->inline_rows)
    {
        litryn_deallocate(search->allocator, search->rows,
                          3 * (search->length + 3) * sizeof(size_t), _Alignof(size_t));
    }
    if (search)
    {
        search->rows = NULL;
    }
}

/* Whether `a` goes before `b`; of one name twice neither does. */
static bool closer(const litryn_close_found *a, const litryn_close_found *b)
{
    const int order = memcmp(a->name, b->name, a->length < b->length ? a->length : b->length);
    return a->distance != b->distance ? a->distance < b->distance
           : a->exact != b->exact     ? a->exact < b->exact
           : order                    ? order < 0
                                      : a->length < b->length;
}

void litryn_close_name_offer(litryn_close_name *search, const char *name, size_t length)
{
    const size_t n = search->length;
    if (!name || !n || !length || !search->rows)
    {
        return;
    }
    if (length == n && !memcmp(name, search->written, n))
    {
        search->same = true;
        return;
    }
    const size_t most = n <= 4 ? 1 : 2;
    if ((length > n ? length - n : n - length) > most)
    {
        return;
    }
    /* An edit brings at most one letter that was not there and takes at most one away: that alone
     * rules out nearly every name. */
    const unsigned char *candidate = (const unsigned char *)name;
    const litryn_u32 letters = letters_of(candidate, length);
    if (more_than(letters & ~search->letters, most) || more_than(search->letters & ~letters, most))
    {
        return;
    }
    const size_t d = edits(search, search->written, n, candidate, length, true);
    if (d > most)
    {
        return;
    }
    const litryn_close_found found = {
        .name = name,
        .length = length,
        .distance = d,
        .exact = edits(search, search->written, n, candidate, length, false)};
    litryn_close_found *all = search->found;
    size_t at = 0;
    while (at < LITRYN_CLOSE_NAMES && at < search->count && closer(all + at, &found))
    {
        ++at;
    }
    if (at == LITRYN_CLOSE_NAMES || (at < search->count && !closer(&found, all + at)))
    {
        return; /* It is not of the closest, or was offered before. */
    }
    search->count += search->count < LITRYN_CLOSE_NAMES;
    memmove(all + at + 1, all + at, (search->count - at - 1) * sizeof(*all));
    all[at] = found;
}

const litryn_close_found *litryn_close_name_found(const litryn_close_name *search, size_t *count)
{
    *count = search->same ? 0 : search->count;
    return search->found;
}
