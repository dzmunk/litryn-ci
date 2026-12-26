/* The strings of a typography store's records (litryn_typography_strings): each once, by content,
 * where it stays. */
#include "typography_build.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* The first block's bytes. */
#define BLOCK ((size_t)1024)

/* The block offset `at` lies in, *first its first offset; past the last where none may. */
static size_t block_of(size_t at, size_t *first)
{
    size_t k = 0;
    *first = 0;
    while (k < LITRYN_TYPOGRAPHY_STRING_BLOCKS && at - *first >= BLOCK << k)
    {
        *first += BLOCK << k++;
    }
    return k;
}

litryn_result litryn_typography_strings_init(litryn_typography_strings *s,
                                             litryn_allocator allocator)
{
    *s = (litryn_typography_strings){.allocator = allocator};
    return litryn_vector_init(&s->each, allocator, sizeof(litryn_typography_string),
                              _Alignof(litryn_typography_string));
}

void litryn_typography_strings_destroy(litryn_typography_strings *s)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_STRING_BLOCKS; ++k)
    {
        litryn_deallocate(s->allocator, s->blocks[k], BLOCK << k, 1);
    }
    litryn_deallocate(s->allocator, s->slots, s->slot_count * sizeof(*s->slots), _Alignof(size_t));
    litryn_vector_destroy(&s->each);
}

size_t litryn_typography_strings_bytes(const litryn_typography_strings *s)
{
    size_t bytes = s->each.capacity * s->each.element_size + s->slot_count * sizeof(*s->slots);
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_STRING_BLOCKS; ++k)
    {
        bytes += s->blocks[k] ? BLOCK << k : 0;
    }
    return bytes;
}

static const unsigned char *bytes_at(const litryn_typography_strings *s, size_t at)
{
    size_t first;
    const size_t k = block_of(at, &first);
    return s->blocks[k] + (at - first);
}

/* The slot naming the string of these bytes, or the empty one it would take. */
static size_t slot_of(const litryn_typography_strings *s, const unsigned char *bytes, size_t length,
                      litryn_u64 hash)
{
    const litryn_typography_string *each = s->each.data;
    size_t at = (size_t)hash & (s->slot_count - 1);
    for (; s->slots[at]; at = (at + 1) & (s->slot_count - 1))
    {
        const litryn_typography_string *t = &each[s->slots[at] - 1];
        if (t->hash == hash && t->text.length == length &&
            !memcmp(bytes_at(s, t->text.offset), bytes, length))
        {
            break;
        }
    }
    return at;
}

/* Slots for one more string, at most half of them taken. */
static litryn_result slot_room(litryn_typography_strings *s)
{
    if (s->each.length < s->slot_count / 2)
    {
        return LITRYN_OK;
    }
    const size_t count = s->slot_count ? s->slot_count * 2 : 16;
    if (count > SIZE_MAX / sizeof(*s->slots))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t *slots = NULL;
    TRY(litryn_allocate(s->allocator, count * sizeof(*slots), _Alignof(size_t), (void **)&slots));
    memset(slots, 0, count * sizeof(*slots));
    const litryn_typography_string *each = s->each.data;
    for (size_t i = 0; i < s->each.length; ++i)
    {
        size_t at = (size_t)each[i].hash & (count - 1);
        while (slots[at])
        {
            at = (at + 1) & (count - 1);
        }
        slots[at] = i + 1;
    }
    litryn_deallocate(s->allocator, s->slots, s->slot_count * sizeof(*slots), _Alignof(size_t));
    s->slots = slots;
    s->slot_count = count;
    return LITRYN_OK;
}

/* Where `length` bytes more go, together in the first block with room for them from the end on. */
static litryn_result place(litryn_typography_strings *s, size_t length, size_t *out)
{
    size_t first;
    size_t at = s->length;
    size_t k = block_of(at, &first);
    while (k < LITRYN_TYPOGRAPHY_STRING_BLOCKS && length > (BLOCK << k) - (at - first))
    {
        first += BLOCK << k++;
        at = first;
    }
    if (k == LITRYN_TYPOGRAPHY_STRING_BLOCKS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!s->blocks[k])
    {
        TRY(litryn_allocate(s->allocator, BLOCK << k, 1, (void **)&s->blocks[k]));
    }
    *out = at;
    return LITRYN_OK;
}

litryn_result litryn_typography_string_intern(litryn_typography_strings *s, const void *bytes,
                                              size_t length, litryn_typography_text *out)
{
    *out = (litryn_typography_text){0};
    if (!length)
    {
        return LITRYN_OK;
    }
    TRY(slot_room(s));
    const litryn_u64 hash = litryn_typography_hash(bytes, length);
    size_t *slot = &s->slots[slot_of(s, bytes, length, hash)];
    if (!*slot)
    {
        litryn_typography_string t = {.text.length = length, .hash = hash};
        TRY(place(s, length, &t.text.offset));
        TRY(litryn_vector_append(&s->each, &t, 1));
        size_t first;
        const size_t k = block_of(t.text.offset, &first);
        memcpy(s->blocks[k] + (t.text.offset - first), bytes, length);
        s->length = t.text.offset + length;
        *slot = s->each.length;
    }
    *out = ((const litryn_typography_string *)s->each.data)[*slot - 1].text;
    return LITRYN_OK;
}

const unsigned char *litryn_typography_text_in(const litryn_typography_store *store,
                                               litryn_typography_text text)
{
    static const unsigned char empty[1] = {0};
    if (!text.length)
    {
        return empty;
    }
    const litryn_typography_strings *s = store ? &store->records->strings : NULL;
    if (!s || text.offset > s->length || text.length > s->length - text.offset)
    {
        return NULL;
    }
    size_t first;
    const size_t k = block_of(text.offset, &first);
    const size_t at = text.offset - first;
    return s->blocks[k] && text.length <= (BLOCK << k) - at ? s->blocks[k] + at : NULL;
}

litryn_result litryn_typography_store_strings(const litryn_typography_store *store, size_t *count,
                                              litryn_vector *out)
{
    const litryn_typography_strings *s = &store->records->strings;
    const litryn_typography_string *each = s->each.data;
    size_t bytes = out->length;
    for (size_t i = *count; i < s->each.length; ++i)
    {
        /* Each lies in memory with its bytes: the sum cannot wrap. */
        bytes += sizeof(each[i].text.length) + each[i].text.length;
    }
    TRY(litryn_vector_reserve(out, bytes));
    for (; *count < s->each.length; ++*count)
    {
        /* Reserved: neither fails. */
        const litryn_typography_text text = each[*count].text;
        TRY(litryn_vector_append(out, &text.length, sizeof(text.length)));
        TRY(litryn_vector_append(out, bytes_at(s, text.offset), text.length));
    }
    return LITRYN_OK;
}

bool litryn_typography_store_same_strings(const litryn_typography_store *store, const void *strings,
                                          size_t bytes, size_t count)
{
    if (!store || (count && !strings))
    {
        return false;
    }
    const litryn_typography_strings *s = &store->records->strings;
    const litryn_typography_string *each = s->each.data;
    const unsigned char *at = strings;
    for (size_t i = 0; i < count && i < s->each.length; ++i)
    {
        const litryn_typography_text text = each[i].text;
        size_t length = 0;
        if (bytes < sizeof(length))
        {
            return false;
        }
        memcpy(&length, at, sizeof(length));
        if (length != text.length || length > bytes - sizeof(length) ||
            memcmp(at + sizeof(length), bytes_at(s, text.offset), length) != 0)
        {
            return false;
        }
        at += sizeof(length) + length;
        bytes -= sizeof(length) + length;
    }
    return true;
}
