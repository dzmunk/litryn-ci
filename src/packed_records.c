#include "packed_records.h"
#include "record_columns.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

enum
{
    WORD = sizeof(litryn_u32)
};

/* A word that differs among a block's records. A block is the count of these, its first record,
 * these, and the bytes their columns stand in. */
typedef struct packed_word
{
    litryn_u32 at; /* Its place in a record. */
    litryn_column column;
} packed_word;

_Static_assert(sizeof(packed_word) % WORD == 0 && _Alignof(packed_word) == _Alignof(litryn_u32),
               "a block is words");

/* One word of an array of records, as a column of it. */
static litryn_column word_of(size_t at, size_t size)
{
    return (litryn_column){
        .at = (litryn_u32)at, .mask = UINT32_MAX, .stride = (unsigned short)size};
}

/* Packs `count` records as the next block, `varied` being room for the words that differ. */
static litryn_result pack_block(litryn_packed_records *out, litryn_vector *varied,
                                const unsigned char *records, size_t count)
{
    const size_t size = out->size;
    size_t length = 0;
    litryn_vector_clear(varied);
    for (size_t at = 0; at < size; at += WORD)
    {
        const litryn_column from = word_of(at, size);
        size_t taken;
        packed_word word = {.at = (litryn_u32)at,
                            .column = litryn_column_fit(records, &from, 0, count, &taken)};
        if (word.column.stride || word.column.step)
        {
            word.column.at = (litryn_u32)length;
            length += taken;
            TRY(litryn_vector_append(varied, &word, 1));
        }
    }
    const litryn_u32 words = (litryn_u32)varied->length;
    const size_t start = out->words.length;
    const size_t columns = 1 + (size + varied->length * sizeof(packed_word)) / WORD;
    /* A column's read takes four bytes from its place on. */
    const size_t total = columns + 1 + (length + WORD - 2) / WORD;
    const litryn_u32 block = (litryn_u32)start;
    if (start > UINT32_MAX - total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_append(&out->blocks, &block, 1));
    if (total > out->words.capacity - start)
    {
        TRY(litryn_vector_reserve(&out->words, start + total));
    }
    litryn_u32 *to = (litryn_u32 *)out->words.data + start;
    memset(to, 0, total * WORD);
    to[0] = words;
    memcpy(to + 1, records, size);
    if (words)
    {
        memcpy(to + 1 + size / WORD, varied->data, words * sizeof(packed_word));
    }
    for (size_t i = 0; i < varied->length; ++i)
    {
        const packed_word *word = (const packed_word *)varied->data + i;
        const litryn_column from = word_of(word->at, size);
        litryn_column_write((unsigned char *)(to + columns), &word->column, records, &from, 0,
                            count);
    }
    out->words.length = start + total;
    return LITRYN_OK;
}

litryn_result litryn_records_pack(litryn_packed_records *out, litryn_allocator allocator,
                                  const void *records, size_t size, size_t count)
{
    if (!size || size % WORD || size > USHRT_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_packed_records){.size = size, .count = count};
    litryn_vector varied = {0};
    litryn_result s =
        litryn_vector_init(&varied, allocator, sizeof(packed_word), _Alignof(packed_word));
    s = s == LITRYN_OK ? litryn_vector_init(&out->words, allocator, WORD, _Alignof(litryn_u32)) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&out->blocks, allocator, WORD, _Alignof(litryn_u32))
                       : s;
    for (size_t i = 0; s == LITRYN_OK && i < count; i += LITRYN_PACKED_BLOCK)
    {
        const size_t left = count - i;
        s = pack_block(out, &varied, (const unsigned char *)records + i * size,
                       left < LITRYN_PACKED_BLOCK ? left : LITRYN_PACKED_BLOCK);
    }
    s = s == LITRYN_OK ? litryn_vector_shrink_exact(&out->words) : s;
    s = s == LITRYN_OK ? litryn_vector_shrink_exact(&out->blocks) : s;
    litryn_vector_destroy(&varied);
    if (s != LITRYN_OK)
    {
        litryn_packed_records_destroy(out);
    }
    return s;
}

void litryn_packed_record_read(const litryn_packed_records *p, size_t i, void *out)
{
    const litryn_u32 *block = (const litryn_u32 *)p->words.data +
                              ((const litryn_u32 *)p->blocks.data)[i / LITRYN_PACKED_BLOCK];
    const packed_word *word = (const packed_word *)(const void *)(block + 1 + p->size / WORD);
    const packed_word *const end = word + block[0];
    const unsigned char *columns = (const unsigned char *)end;
    memcpy(out, block + 1, p->size);
    for (; word < end; ++word)
    {
        const litryn_u32 value = litryn_column_at(columns, &word->column, i % LITRYN_PACKED_BLOCK);
        memcpy((unsigned char *)out + word->at, &value, sizeof(value));
    }
}

void litryn_packed_records_destroy(litryn_packed_records *p)
{
    litryn_vector_destroy(&p->words);
    litryn_vector_destroy(&p->blocks);
    *p = (litryn_packed_records){0};
}
