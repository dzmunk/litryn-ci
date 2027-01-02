#include "held_text.h"

#include <stdint.h>
#include <string.h>

/* A block: the block before it, and how many bytes it holds and has taken, after this header. */
typedef struct block
{
    struct block *before;
    size_t capacity, used;
} block;

/* A block's size: the first FIRST_BLOCK_BYTES, each next twice the one before up to BLOCK_BYTES,
 * so an owner holding a few short names takes little; text longer than its block has one of its
 * own. */
#define FIRST_BLOCK_BYTES 256u
#define BLOCK_BYTES 4096u

void litryn_held_text_init(litryn_held_text *text, litryn_allocator allocator)
{
    *text = (litryn_held_text){.allocator = allocator};
}

void litryn_held_text_destroy(litryn_held_text *text)
{
    if (!text)
    {
        return;
    }
    for (block *b = text->last; b;)
    {
        block *before = b->before;
        litryn_deallocate(text->allocator, b, sizeof(block) + b->capacity, _Alignof(block));
        b = before;
    }
    text->last = NULL;
}

litryn_result litryn_held_text_make(litryn_held_text *text, size_t length, char **out)
{
    if (!length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > SIZE_MAX - 1 - sizeof(block))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    block *b = text->last;
    if (!b || b->capacity - b->used <= length)
    {
        const size_t next = !b                               ? FIRST_BLOCK_BYTES
                            : b->capacity >= BLOCK_BYTES / 2 ? BLOCK_BYTES
                                                             : 2 * b->capacity;
        const size_t capacity = length + 1 > next ? length + 1 : next;
        void *memory = NULL;
        const litryn_result r =
            litryn_allocate(text->allocator, sizeof(block) + capacity, _Alignof(block), &memory);
        if (r != LITRYN_OK)
        {
            return r;
        }
        b = memory;
        *b = (block){.before = text->last, .capacity = capacity};
        text->last = b;
    }
    char *at = (char *)(b + 1) + b->used;
    at[length] = '\0';
    b->used += length + 1;
    *out = at;
    return LITRYN_OK;
}

litryn_result litryn_held_text_hold(litryn_held_text *text, const void *bytes, size_t length,
                                    const char **out)
{
    if (!length)
    {
        *out = "";
        return LITRYN_OK;
    }
    char *at = NULL;
    const litryn_result r = litryn_held_text_make(text, length, &at);
    if (r == LITRYN_OK)
    {
        memcpy(at, bytes, length);
        *out = at;
    }
    return r;
}

litryn_result litryn_held_text_copy(litryn_held_text *text, const char *from, const char **out)
{
    return litryn_held_text_hold(text, from ? from : "", from ? strlen(from) : 0, out);
}

size_t litryn_held_text_bytes(const litryn_held_text *text)
{
    size_t bytes = 0;
    for (const block *b = text->last; b; b = b->before)
    {
        bytes += sizeof(block) + b->capacity;
    }
    return bytes;
}

/* A held name: where it is, its length and its hash. */
struct litryn_held_name
{
    const char *text;
    size_t length;
    uint64_t hash;
};

static uint64_t name_hash(const unsigned char *bytes, size_t length)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ bytes[i]) * UINT64_C(0x100000001b3);
    }
    return h;
}

/* What names share: their text, and an open addressing table of them, its `size` a power of two
 * or zero. */
struct litryn_held_store
{
    size_t holders;
    litryn_held_text text;
    struct litryn_held_name *table;
    size_t size, count;
};

void litryn_held_names_init(litryn_held_names *names, litryn_allocator allocator)
{
    *names = (litryn_held_names){.allocator = allocator};
}

void litryn_held_names_share(litryn_held_names *names, const litryn_held_names *from)
{
    *names = *from;
    if (names->store)
    {
        ++names->store->holders;
    }
}

void litryn_held_names_destroy(litryn_held_names *names)
{
    struct litryn_held_store *const store = names ? names->store : NULL;
    if (!store)
    {
        return;
    }
    names->store = NULL;
    if (--store->holders)
    {
        return;
    }
    if (store->table)
    {
        litryn_deallocate(names->allocator, store->table, store->size * sizeof(*store->table),
                          _Alignof(struct litryn_held_name));
    }
    litryn_held_text_destroy(&store->text);
    litryn_deallocate(names->allocator, store, sizeof(*store), _Alignof(struct litryn_held_store));
}

/* The names' store, made where nothing was held yet. */
static litryn_result names_store(litryn_held_names *names, struct litryn_held_store **out)
{
    if (!names->store)
    {
        void *memory = NULL;
        const litryn_result r = litryn_allocate(names->allocator, sizeof(*names->store),
                                                _Alignof(struct litryn_held_store), &memory);
        if (r != LITRYN_OK)
        {
            return r;
        }
        names->store = memory;
        *names->store = (struct litryn_held_store){.holders = 1};
        litryn_held_text_init(&names->store->text, names->allocator);
    }
    *out = names->store;
    return LITRYN_OK;
}

litryn_result litryn_held_names_text(litryn_held_names *names, litryn_held_text **out)
{
    struct litryn_held_store *store = NULL;
    const litryn_result r = names_store(names, &store);
    *out = r == LITRYN_OK ? &store->text : NULL;
    return r;
}

/* Where a name of `hash` with these bytes stands in `table`, or the empty place it would take. */
static size_t name_find(const struct litryn_held_name *table, size_t size, const void *bytes,
                        size_t length, uint64_t hash)
{
    size_t at = (size_t)hash & (size - 1);
    while (table[at].text && (table[at].hash != hash || table[at].length != length ||
                              memcmp(table[at].text, bytes, length)))
    {
        at = (at + 1) & (size - 1);
    }
    return at;
}

bool litryn_held_names_within(const litryn_held_names *a, const litryn_held_names *b)
{
    const struct litryn_held_store *const in = b->store;
    for (size_t i = 0; a->store && i < a->store->size; ++i)
    {
        const struct litryn_held_name *n = a->store->table + i;
        if (n->text &&
            (!in || !in->size ||
             !in->table[name_find(in->table, in->size, n->text, n->length, n->hash)].text))
        {
            return false;
        }
    }
    return true;
}

/* A table twice the size (64 at first) holding every name, in *grown; the names' own is kept. */
static litryn_result names_grow(const struct litryn_held_store *names,
                                struct litryn_held_name **grown, size_t *grown_size)
{
    const size_t size = names->size ? 2 * names->size : 64;
    if (size > SIZE_MAX / sizeof(*names->table))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *memory = NULL;
    const litryn_result r = litryn_allocate(names->text.allocator, size * sizeof(*names->table),
                                            _Alignof(struct litryn_held_name), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    struct litryn_held_name *table = memory;
    memset(table, 0, size * sizeof(*table));
    for (size_t i = 0; i < names->size; ++i)
    {
        const struct litryn_held_name *n = &names->table[i];
        if (n->text)
        {
            table[name_find(table, size, n->text, n->length, n->hash)] = *n;
        }
    }
    *grown = table;
    *grown_size = size;
    return LITRYN_OK;
}

/* `table` of `size` entries released. */
static void names_release(const struct litryn_held_store *names, struct litryn_held_name *table,
                          size_t size)
{
    if (table)
    {
        litryn_deallocate(names->text.allocator, table, size * sizeof(*table),
                          _Alignof(struct litryn_held_name));
    }
}

litryn_result litryn_held_names_hold(litryn_held_names *held_names, const void *bytes,
                                     size_t length, const char **out)
{
    if (!length)
    {
        *out = "";
        return LITRYN_OK;
    }
    if (length > SIZE_MAX - 1 - sizeof(block))
    {
        return LITRYN_ERROR_OVERFLOW; /* Refused before a byte is read, as text refuses it. */
    }
    struct litryn_held_store *names = NULL;
    const litryn_result made = names_store(held_names, &names);
    if (made != LITRYN_OK)
    {
        return made;
    }
    const uint64_t hash = name_hash(bytes, length);
    if (names->size)
    {
        const size_t at = name_find(names->table, names->size, bytes, length, hash);
        if (names->table[at].text)
        {
            *out = names->table[at].text;
            return LITRYN_OK;
        }
    }
    /* A larger table is made first and installed only once the text is held, so a failure
     * leaves the table as it was. */
    struct litryn_held_name *grown = NULL;
    size_t grown_size = 0;
    if (names->count + 1 > names->size / 2)
    {
        const litryn_result r = names_grow(names, &grown, &grown_size);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const char *held = NULL;
    const litryn_result r = litryn_held_text_hold(&names->text, bytes, length, &held);
    if (r != LITRYN_OK)
    {
        names_release(names, grown, grown_size);
        return r;
    }
    if (grown)
    {
        names_release(names, names->table, names->size);
        names->table = grown;
        names->size = grown_size;
    }
    names->table[name_find(names->table, names->size, bytes, length, hash)] =
        (struct litryn_held_name){.text = held, .length = length, .hash = hash};
    ++names->count;
    *out = held;
    return LITRYN_OK;
}

litryn_result litryn_held_names_copy(litryn_held_names *names, const char *from, const char **out)
{
    return litryn_held_names_hold(names, from ? from : "", from ? strlen(from) : 0, out);
}

const char *litryn_held_names_find(const litryn_held_names *held_names, const char *text)
{
    const struct litryn_held_store *const names = held_names->store;
    const size_t length = strlen(text);
    const uint64_t hash = name_hash((const unsigned char *)text, length);
    if (!names || !names->size)
    {
        return NULL;
    }
    return names->table[name_find(names->table, names->size, text, length, hash)].text;
}

size_t litryn_held_names_bytes(const litryn_held_names *held_names)
{
    const struct litryn_held_store *const names = held_names->store;
    return !names ? 0 : litryn_held_text_bytes(&names->text) + names->size * sizeof(*names->table);
}

void litryn_spelling_init(litryn_spelling *s, litryn_allocator allocator)
{
    s->allocator = allocator;
    s->bytes = s->small;
    s->length = 0;
    s->capacity = sizeof(s->small);
    s->small[0] = '\0';
}

void litryn_spelling_destroy(litryn_spelling *s)
{
    if (!s)
    {
        return;
    }
    if (s->bytes != s->small)
    {
        litryn_deallocate(s->allocator, s->bytes, s->capacity, 1);
    }
    s->bytes = s->small;
    s->capacity = sizeof(s->small);
    s->length = 0;
    s->small[0] = '\0';
}

litryn_result litryn_spelling_extend(litryn_spelling *s, size_t length, char **out)
{
    if (length > SIZE_MAX - 1 - s->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t need = s->length + length + 1;
    if (need > s->capacity)
    {
        size_t capacity = s->capacity;
        while (capacity < need)
        {
            capacity = capacity > SIZE_MAX / 2 ? need : 2 * capacity;
        }
        void *memory = NULL;
        const litryn_result r = litryn_allocate(s->allocator, capacity, 1, &memory);
        if (r != LITRYN_OK)
        {
            return r;
        }
        memcpy(memory, s->bytes, s->length + 1);
        if (s->bytes != s->small)
        {
            litryn_deallocate(s->allocator, s->bytes, s->capacity, 1);
        }
        s->bytes = memory;
        s->capacity = capacity;
    }
    *out = s->bytes + s->length;
    s->length += length;
    s->bytes[s->length] = '\0';
    return LITRYN_OK;
}

litryn_result litryn_spelling_append(litryn_spelling *s, const void *bytes, size_t length)
{
    char *at = NULL;
    const litryn_result r = litryn_spelling_extend(s, length, &at);
    if (r == LITRYN_OK && length)
    {
        memcpy(at, bytes, length);
    }
    return r;
}

litryn_result litryn_spelling_add(litryn_spelling *s, const char *text)
{
    return litryn_spelling_append(s, text, strlen(text));
}

void litryn_spelling_cut(litryn_spelling *s, size_t length)
{
    if (length < s->length)
    {
        s->length = length;
        s->bytes[length] = '\0';
    }
}
