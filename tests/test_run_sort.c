#include "test.h"
/* The editing index's natural merge sort against a reference: runs that
 * interleave in long blocks, as a footnoted page's text and notes do, and in single elements,
 * random runs, a one-element tail, and every allocation failure. */
#include "native_edit_order.h"
#include <string.h>

static bool value_before(const void *context, const void *x, const void *y)
{
    (void)context;
    return *(const size_t *)x < *(const size_t *)y;
}

static bool small_before(const void *context, const void *x, const void *y)
{
    (void)context;
    return *(const litryn_u32 *)x < *(const litryn_u32 *)y;
}

static size_t next(litryn_u64 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (size_t)(*state >> 11);
}

/* The values 0 .. n - 1 in `v`, in the arrangement `kind` makes. */
static void arrange(size_t *v, size_t n, unsigned kind, litryn_u64 *state)
{
    size_t o = 0;
    if (kind == 0) /* Descending: every run one element. */
    {
        for (size_t i = 0; i < n; ++i)
            v[i] = n - 1 - i;
        return;
    }
    if (kind == 1) /* Pages of text then notes: each page's text, then its notes, in order. */
    {
        const size_t half = n / 2;
        const size_t page = 1 + next(state) % 40;
        for (size_t p = 0; p * page < half || p * page < n - half; ++p)
        {
            for (size_t i = p * page; i < (p + 1) * page && i < half; ++i)
                v[o++] = i;
            for (size_t i = p * page; i < (p + 1) * page && half + i < n; ++i)
                v[o++] = half + i;
        }
        return;
    }
    if (kind == 2) /* Sorted but for a one-element tail before them all. */
    {
        for (size_t i = 0; i + 1 < n; ++i)
            v[i] = i + 1;
        if (n)
            v[n - 1] = 0;
        return;
    }
    if (kind == 3) /* Sorted. */
    {
        for (size_t i = 0; i < n; ++i)
            v[i] = i;
        return;
    }
    /* Random runs: each value dealt to one of a few runs, the runs set one after another. */
    const size_t runs = 1 + next(state) % 9;
    for (size_t r = 0; r < runs; ++r)
    {
        litryn_u64 deal = *state;
        for (size_t i = 0; i < n; ++i)
        {
            if (next(&deal) % runs == r)
                v[o++] = i;
        }
    }
    *state = *state * 6364136223846793005u + 1;
}

int main(void)
{
    static size_t values[4096], copy[4096];
    static litryn_u32 small[4096];
    litryn_u64 state = 0x9e3779b97f4a7c15u;
    test_allocator_state memory = {0};
    for (size_t round = 0; round < 400; ++round)
    {
        const size_t n = round < 8 ? round : 1 + next(&state) % 4096;
        const unsigned kind = (unsigned)(round % 5);
        arrange(values, n, kind, &state);
        for (size_t i = 0; i < n; ++i)
            small[i] = (litryn_u32)values[i];
        memcpy(copy, values, n * sizeof(*values));
        CHECK(litryn_edit_run_sort(test_allocator_make(&memory), values, n, sizeof(*values),
                                   _Alignof(size_t), value_before, NULL) == LITRYN_OK);
        CHECK(litryn_edit_run_sort(test_allocator_make(&memory), small, n, sizeof(*small),
                                   _Alignof(litryn_u32), small_before, NULL) == LITRYN_OK);
        for (size_t i = 0; i < n; ++i)
            CHECK(values[i] == i && small[i] == i);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (round % 50 == 7)
        {
            /* Each allocation failing leaves the values as they were and nothing behind. */
            for (size_t fail = 1; fail <= 2; ++fail)
            {
                memcpy(values, copy, n * sizeof(*values));
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_result r =
                    litryn_edit_run_sort(test_allocator_make(&memory), values, n, sizeof(*values),
                                         _Alignof(size_t), value_before, NULL);
                memory.fail_on_attempt = 0;
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_OK);
                if (r != LITRYN_OK)
                    CHECK(!memcmp(values, copy, n * sizeof(*values)));
                CHECK(!memory.live_count && !memory.metadata_error);
            }
        }
    }
    puts("PASS run sort: interleaved blocks, single-element runs, random runs, a one-element tail "
         "and sorted input as a reference sorts them; allocation failures leave the input");
    return 0;
}
