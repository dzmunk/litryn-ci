#include "protrusion_table.h"

#include <stdint.h>
#include <string.h>

typedef struct list
{
    size_t first, count;
    litryn_u64 digest;
} list;

size_t litryn_protrusion_settle(litryn_protrusion_amount *amounts,
                                litryn_protrusion_amount *scratch, size_t count)
{
    /* Bottom-up merge by scalar, the earlier run first on ties: written order is kept. */
    litryn_protrusion_amount *from = amounts, *to = scratch;
    for (size_t width = 1; width<count; width = width> count / 2 ? count : width * 2)
    {
        for (size_t low = 0; low < count; low += 2 * width)
        {
            const size_t middle = count - low > width ? low + width : count;
            const size_t high = count - middle > width ? middle + width : count;
            size_t a = low, b = middle, k = low;
            while (a < middle && b < high)
            {
                to[k++] = from[b].scalar < from[a].scalar ? from[b++] : from[a++];
            }
            while (a < middle)
            {
                to[k++] = from[a++];
            }
            while (b < high)
            {
                to[k++] = from[b++];
            }
        }
        litryn_protrusion_amount *swap = from;
        from = to;
        to = swap;
    }
    if (from != amounts && count)
    {
        memcpy(amounts, from, count * sizeof(*amounts));
    }
    /* Each scalar's sides, later over earlier. */
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (kept && amounts[kept - 1].scalar == amounts[i].scalar)
        {
            litryn_protrusion_amount *at = &amounts[kept - 1];
            at->left = amounts[i].left != LITRYN_PROTRUSION_UNSET ? amounts[i].left : at->left;
            at->right = amounts[i].right != LITRYN_PROTRUSION_UNSET ? amounts[i].right : at->right;
        }
        else
        {
            amounts[kept++] = amounts[i];
        }
    }
    return kept;
}

static litryn_u64 mix(litryn_u64 hash, litryn_u64 word)
{
    for (unsigned k = 0; k < 8; ++k)
    {
        hash = (hash ^ (word >> (8 * k) & 0xffu)) * UINT64_C(0x100000001b3);
    }
    return hash;
}

litryn_u64 litryn_protrusion_digest(const litryn_protrusion_amount *amounts, size_t count)
{
    litryn_u64 hash = mix(UINT64_C(0xcbf29ce484222325), count);
    for (size_t i = 0; i < count; ++i)
    {
        hash = mix(hash, (litryn_u64)amounts[i].scalar << 32 | (litryn_u64)amounts[i].left << 16 |
                             amounts[i].right);
    }
    return hash ? hash : 1;
}

litryn_result litryn_protrusion_tables_init(litryn_protrusion_tables *tables,
                                            litryn_allocator allocator)
{
    if (!tables || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *tables = (litryn_protrusion_tables){.allocator = allocator};
    litryn_result status =
        litryn_vector_init(&tables->lists, allocator, sizeof(list), _Alignof(list));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&tables->amounts, allocator, sizeof(litryn_protrusion_amount),
                                    _Alignof(litryn_protrusion_amount));
    }
    return status;
}

void litryn_protrusion_tables_destroy(litryn_protrusion_tables *tables)
{
    if (tables)
    {
        litryn_vector_destroy(&tables->lists);
        litryn_vector_destroy(&tables->amounts);
    }
}

/* The first list whose digest is not below `digest`. */
static size_t lower(const litryn_protrusion_tables *t, litryn_u64 digest)
{
    const list *lists = t->lists.data;
    size_t low = 0;
    size_t high = t->lists.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (lists[mid].digest < digest)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

litryn_result litryn_protrusion_intern(litryn_protrusion_tables *tables,
                                       const litryn_protrusion_amount *amounts, size_t count,
                                       litryn_u64 *digest)
{
    if (!tables || !amounts || !count || !digest)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 d = litryn_protrusion_digest(amounts, count);
    const size_t at = lower(tables, d);
    if (at < tables->lists.length)
    {
        const list *held = &((const list *)tables->lists.data)[at];
        if (held->digest == d)
        {
            const litryn_protrusion_amount *same =
                (const litryn_protrusion_amount *)tables->amounts.data + held->first;
            if (held->count != count || memcmp(same, amounts, count * sizeof(*amounts)))
            {
                return LITRYN_ERROR_LIMIT;
            }
            *digest = d;
            return LITRYN_OK;
        }
    }
    litryn_result status = litryn_vector_reserve(&tables->lists, tables->lists.length + 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&tables->amounts, tables->amounts.length + count);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const list made = {tables->amounts.length, count, d};
    (void)litryn_vector_append(&tables->amounts, amounts, count);
    (void)litryn_vector_append(&tables->lists, &made, 1);
    list *lists = tables->lists.data;
    memmove(lists + at + 1, lists + at, (tables->lists.length - 1 - at) * sizeof(*lists));
    lists[at] = made;
    *digest = d;
    return LITRYN_OK;
}

bool litryn_protrusion_find(const litryn_protrusion_tables *tables, litryn_u64 digest,
                            const litryn_protrusion_amount **amounts, size_t *count)
{
    *amounts = NULL;
    *count = 0;
    if (!tables || !digest)
    {
        return false;
    }
    const size_t at = lower(tables, digest);
    if (at == tables->lists.length)
    {
        return false;
    }
    const list *held = &((const list *)tables->lists.data)[at];
    if (held->digest != digest)
    {
        return false;
    }
    *amounts = (const litryn_protrusion_amount *)tables->amounts.data + held->first;
    *count = held->count;
    return true;
}

size_t litryn_protrusion_tables_bytes(const litryn_protrusion_tables *tables)
{
    return tables ? tables->lists.capacity * tables->lists.element_size +
                        tables->amounts.capacity * tables->amounts.element_size
                  : 0;
}
