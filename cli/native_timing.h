#ifndef LITRYN_NATIVE_TIMING_H
#define LITRYN_NATIVE_TIMING_H
#include "litryn/types.h"
#include <time.h>

/* The calling thread's CPU time in microseconds where the host has a thread clock (POSIX
 * CLOCK_THREAD_CPUTIME_ID: another process's load moves it only through the caches), else
 * clock()'s, which the pinned Emscripten process shim gives as elapsed time. UINT64_MAX when
 * unavailable. Core observations never read a clock. */
static inline litryn_u64 litryn_native_cpu_now(void)
{
#if defined(CLOCK_THREAD_CPUTIME_ID) && !defined(__EMSCRIPTEN__)
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0 || t.tv_sec < 0 || t.tv_nsec < 0 ||
        (litryn_u64)t.tv_sec > (UINT64_MAX - 1) / 1000000u - 1)
    {
        return UINT64_MAX;
    }
    return (litryn_u64)t.tv_sec * 1000000u + (litryn_u64)t.tv_nsec / 1000u;
#else
    const clock_t now = clock();
    const long double microseconds = (long double)now * 1000000 / CLOCKS_PER_SEC;
    return now == (clock_t)-1 || microseconds < 0 || microseconds >= (long double)UINT64_MAX
               ? UINT64_MAX
               : (litryn_u64)microseconds;
#endif
}

/* Microseconds from begin to end of litryn_native_cpu_now; zero also means unavailable or below
 * resolution. */
static inline litryn_u64 litryn_native_cpu_elapsed(litryn_u64 begin, litryn_u64 end)
{
    return begin == UINT64_MAX || end == UINT64_MAX || end < begin ? 0 : end - begin;
}
#endif
