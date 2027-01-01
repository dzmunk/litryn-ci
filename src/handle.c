#include "litryn/handle.h"

litryn_handle litryn_handle_null(void)
{
    const litryn_handle handle = {
        .index = 0,
        .generation = 0,
    };
    return handle;
}

bool litryn_handle_is_well_formed(litryn_handle handle)
{
    return handle.generation != 0;
}

bool litryn_handle_equal(litryn_handle left, litryn_handle right)
{
    return left.index == right.index && left.generation == right.generation;
}

litryn_result litryn_generation_next(litryn_u32 generation, litryn_u32 *out_generation)
{
    if (out_generation == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (generation == UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out_generation = generation + 1;
    return LITRYN_OK;
}
