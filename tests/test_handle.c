#include "test.h"

#include "litryn/handle.h"

bool test_handle(void)
{
    const litryn_handle null_handle = litryn_handle_null();
    const litryn_handle first = {0, 1};
    const litryn_handle reused = {0, 2};
    const litryn_handle other = {1, 1};
    const litryn_handle zero_generation = {17, 0};
    const litryn_handle maximum = {UINT32_MAX, UINT32_MAX};
    litryn_u32 generation = 42;
    CHECK(sizeof(litryn_u8) == 1 && sizeof(litryn_i8) == 1);
    CHECK(sizeof(litryn_u16) == 2 && sizeof(litryn_i16) == 2);
    CHECK(sizeof(litryn_u32) == 4 && sizeof(litryn_i32) == 4);
    CHECK(sizeof(litryn_u64) == 8 && sizeof(litryn_i64) == 8);
    CHECK(!litryn_handle_is_well_formed(null_handle));
    CHECK(!litryn_handle_is_well_formed(zero_generation));
    CHECK(litryn_handle_is_well_formed(first));
    CHECK(litryn_handle_is_well_formed(maximum));
    CHECK(litryn_handle_equal(first, first));
    CHECK(litryn_handle_equal(null_handle, litryn_handle_null()));
    CHECK(!litryn_handle_equal(first, reused));
    CHECK(!litryn_handle_equal(first, other));
    CHECK(litryn_generation_next(0, &generation) == LITRYN_OK && generation == 1);
    CHECK(litryn_generation_next(generation, &generation) == LITRYN_OK && generation == 2);
    CHECK(litryn_generation_next(UINT32_MAX - 1, &generation) == LITRYN_OK);
    CHECK(generation == UINT32_MAX);
    CHECK(litryn_generation_next(generation, &generation) == LITRYN_ERROR_LIMIT);
    CHECK(generation == UINT32_MAX);
    CHECK(litryn_generation_next(0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}
