#ifndef LITRYN_NATIVE_TIMING_H
#define LITRYN_NATIVE_TIMING_H
#include "litryn/types.h"
#include <time.h>

/* Host clock(): native process CPU; the pinned Emscripten process shim is elapsed.
 * Zero also means unavailable/below resolution. Core observations never read a clock. */
static inline litryn_u64 litryn_native_cpu_elapsed(clock_t begin, clock_t end)
{
    if (begin == (clock_t)-1 || end == (clock_t)-1 || end < begin)
    {
        return 0;
    }
    const long double microseconds =
        ((long double)end - (long double)begin) * 1000000 / CLOCKS_PER_SEC;
    return microseconds >= (long double)UINT64_MAX ? 0 : (litryn_u64)microseconds;
}
#endif
