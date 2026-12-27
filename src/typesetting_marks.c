#include "typesetting_marks.h"
#include <stddef.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

static size_t size_of(size_t length)
{
    return offsetof(litryn_shape_mark, bytes) + length;
}

litryn_result litryn_shape_mark_make(litryn_allocator allocator, const litryn_shape_mark *facts,
                                     const litryn_vector *bytes, litryn_shape_mark **out)
{
    if (bytes->length > SIZE_MAX - size_of(0))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_shape_mark *mark = NULL;
    TRY(litryn_allocate(allocator, size_of(bytes->length), _Alignof(litryn_shape_mark),
                        (void **)&mark));
    *mark = *facts;
    mark->allocator = allocator;
    mark->references = 1;
    mark->length = bytes->length;
    if (bytes->length)
    {
        memcpy(mark->bytes, bytes->data, bytes->length);
    }
    litryn_text_chunk_hold(mark->chunk);
    *out = mark;
    return LITRYN_OK;
}

void litryn_shape_mark_drop(litryn_shape_mark *mark)
{
    if (mark && !--mark->references)
    {
        litryn_text_chunk_drop(mark->chunk);
        litryn_deallocate(mark->allocator, mark, size_of(mark->length),
                          _Alignof(litryn_shape_mark));
    }
}

static litryn_block_metric measure(const void *entry)
{
    (void)entry;
    return (litryn_block_metric){0};
}

static void hold(void *entry)
{
    ++(*(litryn_shape_mark **)entry)->references;
}

static void let_go(void *entry)
{
    litryn_shape_mark_drop(*(litryn_shape_mark **)entry);
}

litryn_result litryn_shape_marks_init(litryn_blocks *marks, litryn_allocator allocator)
{
    return litryn_blocks_init_held(marks, allocator, sizeof(litryn_shape_mark *), measure, hold,
                                   let_go);
}

const litryn_shape_mark *litryn_shape_mark_at(const litryn_blocks *marks, size_t i)
{
    return *(litryn_shape_mark *const *)litryn_blocks_get(marks, i);
}

litryn_result litryn_shape_marks_follow(litryn_blocks *marks, const litryn_blocks *was,
                                        const litryn_vector *runs, const litryn_vector *made,
                                        const litryn_vector *replaced)
{
    const litryn_edit_range all = {0, 0, made->length};
    const litryn_edit_range *changes = was ? runs->data : &all;
    const size_t count = was ? runs->length : 1;
    const size_t end = was ? was->count : 0;
    litryn_shape_mark *const *fresh = made->data;
    const litryn_shape_probe *other = replaced->data;
    size_t used = 0;
    size_t swapped = 0;
    size_t old = 0;
    for (size_t k = 0; k <= count; ++k)
    {
        const size_t stop = k < count ? changes[k].start : end;
        if (stop < old || stop > end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Kept: the old numbers and the new ones advance together up to the next run. */
        while (old < stop)
        {
            const size_t next = swapped < replaced->length ? other[swapped].at : SIZE_MAX;
            if (next < marks->count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t kept = next - marks->count < stop - old ? next - marks->count : stop - old;
            TRY(litryn_blocks_share(marks, was, old, kept));
            old += kept;
            if (old < stop)
            {
                TRY(litryn_blocks_append(marks, &other[swapped++].mark));
                ++old;
            }
        }
        if (k < count)
        {
            if (changes[k].length > made->length - used || changes[k].end < stop)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t i = 0; i < changes[k].length; ++i)
            {
                TRY(litryn_blocks_append(marks, &fresh[used++]));
            }
            old = changes[k].end;
        }
    }
    if (used != made->length || swapped != replaced->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_blocks_finish(marks);
}
