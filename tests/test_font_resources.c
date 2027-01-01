#include "font_resources.h"
#include "test.h"
#include <string.h>

static bool ownership(void)
{
    unsigned char bytes[] = {1, 2, 3};
    litryn_font_resource faces[] = {{bytes, 3, 0, 1000, 100, 0}, {bytes + 1, 2, 1, 2048, 200, 0}};
    litryn_font_resource_limits limits = {2, 5, 10000};
    test_allocator_state a = {0};
    litryn_font_resources *r = NULL;
    CHECK(litryn_font_resources_create(test_allocator_make(&a), UINT64_MAX, faces, 2, limits, &r) ==
          LITRYN_OK);
    size_t attempts = a.attempts;
    const size_t storage = test_allocator_live_bytes(&a);
    litryn_font_resource got;
    CHECK(litryn_font_resources_get(r, UINT64_MAX, 2, &got) == LITRYN_OK && got.face_index == 1 &&
          got.units_per_em == 2048 && got.length == 2 && got.bytes[1] == 3);
    litryn_font_resource previous = got;
    CHECK(litryn_font_resources_get(r, 1, 2, &got) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&previous, &got, sizeof(got)));
    CHECK(litryn_font_resources_get(r, UINT64_MAX, UINT64_MAX, &got) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t retained = a.live_count;
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a.fail_on_attempt = a.attempts + fail;
        litryn_font_resources *out = r;
        CHECK(litryn_font_resources_create(test_allocator_make(&a), 2, faces, 2, limits, &out) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              out == r);
        CHECK(a.live_count == retained && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_font_resources_create(test_allocator_make(&a), 2, faces, 2, limits, &out) ==
              LITRYN_OK);
        litryn_font_resources_destroy(out);
    }
    litryn_font_resources *out = r;
    limits.bytes = 4;
    CHECK(litryn_font_resources_create(test_allocator_make(&a), 3, faces, 2, limits, &out) ==
              LITRYN_ERROR_LIMIT &&
          out == r);
    limits.bytes = 5;
    limits.storage_bytes = storage - 1;
    CHECK(litryn_font_resources_create(test_allocator_make(&a), 3, faces, 2, limits, &out) ==
              LITRYN_ERROR_LIMIT &&
          out == r);
    limits.storage_bytes = storage;
    CHECK(litryn_font_resources_create(test_allocator_make(&a), 3, faces, 2, limits, &out) ==
          LITRYN_OK);
    litryn_font_resources_destroy(out);
    memset(bytes, 0, sizeof(bytes));
    memset(faces, 0, sizeof(faces));
    CHECK(litryn_font_resources_retain(r) == LITRYN_OK);
    litryn_font_resources_destroy(r);
    CHECK(litryn_font_resources_get(r, UINT64_MAX, 1, &got) == LITRYN_OK && got.bytes[2] == 3);
    litryn_font_resources_destroy(r);
    CHECK(!a.live_count && !a.metadata_error);
    printf("font resources bytes=5 storage=%zu allocations=%zu failure/retry/retention passed\n",
           storage, attempts);
    return true;
}

/* A face is called by the number given, or by its place, and two by one number only where they are
 * the same face. */
static bool numbers(void)
{
    static const unsigned char bytes[] = {1, 2, 3, 1, 2, 3};
    const litryn_font_resource_limits limits = {3, 6, 10000};
    const litryn_u64 instance = litryn_font_face_value(2, 700, 0);
    litryn_font_resource faces[] = {{bytes, 3, 0, 1000, 100, 0},
                                    {bytes, 3, 1, 1000, 100, 40},
                                    {bytes + 3, 3, 1, 1000, 100, 40}};
    litryn_font_resources *r = NULL;
    litryn_font_resource got;
    CHECK(litryn_font_resources_create(litryn_allocator_system(), 1, faces, 3, limits, &r) ==
          LITRYN_OK);
    CHECK(litryn_font_resources_numbered(r, 1) == 1 && litryn_font_resources_numbered(r, 3) == 40 &&
          litryn_font_resources_numbered(r, instance) == litryn_font_face_value(40, 700, 0) &&
          !litryn_font_resources_numbered(r, 0) && !litryn_font_resources_numbered(r, 4));
    CHECK(litryn_font_resources_find(r, 40) == 2 && litryn_font_resources_find(r, 1) == 1 &&
          !litryn_font_resources_find(r, 2) && !litryn_font_resources_find(NULL, 1));
    CHECK(litryn_font_resources_get(r, 1, 2, &got) == LITRYN_OK && got.number == 40 &&
          litryn_font_resources_get(r, 1, 1, &got) == LITRYN_OK && got.number == 1);
    litryn_font_resources_destroy(r);
    static const litryn_u32 clash[][2] = {{0, 1}, {40, 0}};
    for (size_t k = 0; k < sizeof(clash) / sizeof(*clash); ++k)
    {
        faces[2].face_index = k ? 2 : 1;
        faces[1].number = clash[k][1];
        faces[0].number = clash[k][0];
        faces[2].number = k ? 40 : 7;
        CHECK(litryn_font_resources_create(litryn_allocator_system(), 1, faces, 3, limits, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    puts("font resources are found by their numbers");
    return true;
}

int main(void)
{
    return ownership() && numbers() ? 0 : 1;
}
