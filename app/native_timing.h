#ifndef LITRYN_NATIVE_TIMING_H
#define LITRYN_NATIVE_TIMING_H
#include "litryn/types.h"
#include "platform.h"

/* The calling thread's CPU time in microseconds (litryn_platform_thread_cpu: where the system has a
 * thread clock, another process's load moves it only through the caches). UINT64_MAX when
 * unavailable. Core observations never read a clock. */
static inline litryn_u64 litryn_native_cpu_now(void)
{
    return litryn_platform_thread_cpu();
}

/* Microseconds from begin to end of litryn_native_cpu_now; zero also means unavailable or below
 * resolution. */
static inline litryn_u64 litryn_native_cpu_elapsed(litryn_u64 begin, litryn_u64 end)
{
    return begin == UINT64_MAX || end == UINT64_MAX || end < begin ? 0 : end - begin;
}
#endif
