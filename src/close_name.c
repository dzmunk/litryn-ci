#include "close_name.h"
#include <string.h>

static unsigned char folded(unsigned char c, bool fold)
{
    return fold && c >= 'A' && c <= 'Z' ? (unsigned char)(c | 0x20) : c;
}

/* Edits between a[0 .. n) and b[0 .. m), each at most LITRYN_CLOSE_NAME_BYTES; `fold` ignores
 * ASCII case. */
static size_t edits(const unsigned char *a, size_t n, const unsigned char *b, size_t m, bool fold)
{
    size_t rows[3][LITRYN_CLOSE_NAME_BYTES + 1];
    for (size_t k = 0; k <= m; ++k)
    {
        rows[0][k] = k;
    }
    for (size_t i = 1; i <= n; ++i)
    {
        size_t *row = rows[i % 3];
        const size_t *above = rows[(i + 2) % 3];
        const size_t *twice = rows[(i + 1) % 3];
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
    return rows[n % 3][m];
}

void litryn_close_name_start(litryn_close_name *search, const unsigned char *written, size_t length)
{
    *search = (litryn_close_name){.written = written, .length = length};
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
    if (!name || !n || n > LITRYN_CLOSE_NAME_BYTES || !length || length > LITRYN_CLOSE_NAME_BYTES)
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
    const size_t d = edits(search->written, n, candidate, length, true);
    if (d > most)
    {
        return;
    }
    const size_t exact = edits(search->written, n, candidate, length, false);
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
