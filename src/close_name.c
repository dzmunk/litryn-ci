#include "close_name.h"
#include <stdint.h>
#include <string.h>

static unsigned char folded(unsigned char c, bool fold)
{
    return fold && c >= 'A' && c <= 'Z' ? (unsigned char)(c | 0x20) : c;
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
    search->found = NULL;
    search->found_length = search->distance = search->exact = 0;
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

/* Byte order, a shorter name before a longer one it begins. */
static bool earlier(const char *a, size_t n, const char *b, size_t m)
{
    const int order = memcmp(a, b, n < m ? n : m);
    return order < 0 || (order == 0 && n < m);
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
    const unsigned char *candidate = (const unsigned char *)name;
    const size_t d = edits(search, search->written, n, candidate, length, true);
    if (d > most)
    {
        return;
    }
    const size_t exact = edits(search, search->written, n, candidate, length, false);
    if (!search->found || d < search->distance ||
        (d == search->distance &&
         (exact < search->exact ||
          (exact == search->exact && earlier(name, length, search->found, search->found_length)))))
    {
        search->found = name;
        search->found_length = length;
        search->distance = d;
        search->exact = exact;
    }
}

const char *litryn_close_name_found(const litryn_close_name *search, size_t *length)
{
    if (search->same || !search->found)
    {
        return NULL;
    }
    if (length)
    {
        *length = search->found_length;
    }
    return search->found;
}
