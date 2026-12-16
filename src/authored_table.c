#include "authored_table_access.h"
#include <stdalign.h>
#include <stdint.h>
#include <string.h>

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (left > SIZE_MAX - right)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static bool multiply_size(size_t left, size_t right, size_t *out)
{
    if (left != 0 && right > SIZE_MAX / left)
    {
        return false;
    }
    *out = left * right;
    return true;
}

litryn_result litryn_authored_table_init(litryn_authored_table *table, litryn_allocator allocator,
                                         size_t entry_size, size_t alignment)
{
    litryn_result result;
    if (table == NULL || entry_size == 0 || alignment == 0 ||
        !litryn_alignment_is_supported(alignment) || entry_size % alignment != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *table = (litryn_authored_table){0};
    result = litryn_vector_init(&table->blocks, allocator, sizeof(litryn_authored_block *),
                                alignof(litryn_authored_block *));
    if (result != LITRYN_OK)
    {
        return result;
    }
    table->allocator = allocator;
    table->entry_size = entry_size;
    table->alignment = alignment;
    return LITRYN_OK;
}

void litryn_authored_table_destroy(litryn_authored_table *table)
{
    size_t index;
    litryn_authored_block **blocks;
    if (table == NULL)
    {
        return;
    }
    blocks = (litryn_authored_block **)table->blocks.data;
    for (index = 0; index < table->blocks.length; ++index)
    {
        litryn_authored_block *block = blocks[index];
        litryn_deallocate(table->allocator, block, block->allocation_size, alignof(max_align_t));
    }
    litryn_vector_destroy(&table->blocks);
    *table = (litryn_authored_table){0};
}

litryn_result litryn_authored_table_append(litryn_authored_table *table, const void *entry)
{
    litryn_authored_block *block;
    litryn_authored_block **blocks;
    size_t payload_size;
    size_t allocation_size;
    litryn_result result;
    if (table == NULL || entry == NULL || table->entry_size == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (table->count == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    blocks = (litryn_authored_block **)table->blocks.data;
    block = table->blocks.length == 0 ? NULL : blocks[table->blocks.length - 1];
    if (block == NULL || block->count == LITRYN_AUTHORED_BLOCK_CAPACITY)
    {
        litryn_authored_block *new_block = NULL;
        if (!multiply_size(LITRYN_AUTHORED_BLOCK_CAPACITY, table->entry_size, &payload_size) ||
            !add_size(offsetof(litryn_authored_block, data), payload_size, &allocation_size))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        result = litryn_allocate(table->allocator, allocation_size, alignof(max_align_t),
                                 (void **)&new_block);
        if (result != LITRYN_OK)
        {
            return result;
        }
        new_block->count = 0;
        new_block->allocation_size = allocation_size;
        result = litryn_vector_append(&table->blocks, &new_block, 1);
        if (result != LITRYN_OK)
        {
            litryn_deallocate(table->allocator, new_block, allocation_size, alignof(max_align_t));
            return result;
        }
        block = new_block;
    }
    memcpy(block->data + block->count * table->entry_size, entry, table->entry_size);
    ++block->count;
    ++table->count;
    return LITRYN_OK;
}

const void *litryn_authored_table_get(const litryn_authored_table *table, size_t index)
{
    return litryn_authored_table_lookup(table, index);
}

bool litryn_authored_table_is_valid(const litryn_authored_table *table)
{
    size_t index;
    size_t total = 0;
    litryn_authored_block *const *blocks;
    if (table == NULL || table->entry_size == 0 ||
        !litryn_alignment_is_supported(table->alignment) ||
        table->entry_size % table->alignment != 0)
    {
        return false;
    }
    blocks = (litryn_authored_block *const *)table->blocks.data;
    for (index = 0; index < table->blocks.length; ++index)
    {
        size_t expected = index + 1 == table->blocks.length ? table->count - total
                                                            : LITRYN_AUTHORED_BLOCK_CAPACITY;
        if (blocks[index] == NULL || blocks[index]->count != expected || expected == 0 ||
            expected > LITRYN_AUTHORED_BLOCK_CAPACITY || total > SIZE_MAX - expected)
        {
            return false;
        }
        total += expected;
    }
    return total == table->count && (table->count == 0) == (table->blocks.length == 0);
}
