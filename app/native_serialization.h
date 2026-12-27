#ifndef LITRYN_NATIVE_SERIALIZATION_H
#define LITRYN_NATIVE_SERIALIZATION_H
#include "litryn/result.h"
#include "native_timing.h"
#include <stdbool.h>
#include <time.h>

/* Private, request-local host observation. NULL disables even the clock reads.
 * Each interval is entered at most once. Masks distinguish skipped/unavailable
 * from a valid duration below clock resolution. No allocator or output ownership. */
typedef struct litryn_serialization_profile
{
    litryn_u64 us[6]; /* source, packet, SVG, parts/selection, HTML, temporaries */
    unsigned entered, valid;
    litryn_u64 svg_us[4]; /* Nested within SVG: setup, outlines, page/draws, cleanup. */
    unsigned svg_entered, svg_valid, svg_stage;
    clock_t svg_begin;
    clock_t begin;
    clock_t (*read_clock)(void); /* NULL: litryn_platform_thread_clock, the slot's own clock; tests
                                    may supply a failed one. */
    litryn_u64 revision, publication, source_id;
    size_t source_bytes, packet_bytes, svg_bytes, output_bytes;
    size_t source_chunks, encoded_chunks; /* Sectioned source cuts, and those made afresh. */
    size_t pages, painted_pages; /* And pages, and those not referred to a retained paint. */
    size_t drawn_lines;          /* Lines on those, not copied from where they last stood. */
    bool sections, invoked;
    litryn_result result;
} litryn_serialization_profile;

static inline void litryn_serialization_begin(litryn_serialization_profile *p, unsigned stage)
{
    if (p && stage < 6)
    {
        p->entered |= 1u << stage;
        p->begin = p->read_clock ? p->read_clock() : litryn_platform_thread_clock();
    }
}

static inline void litryn_serialization_end(litryn_serialization_profile *p, unsigned stage)
{
    if (p && stage < 6)
    {
        const clock_t end = p->read_clock ? p->read_clock() : litryn_platform_thread_clock();
        if (p->begin != (clock_t)-1 && end != (clock_t)-1 && end >= p->begin)
        {
            const long double us =
                ((long double)end - (long double)p->begin) * 1000000 / CLOCKS_PER_SEC;
            if (us < (long double)UINT64_MAX)
            {
                p->us[stage] = (litryn_u64)us;
                p->valid |= 1u << stage;
            }
        }
    }
}

/* stage 4 closes the last interval on every backend return, including failure. */
static inline void litryn_serialization_svg(litryn_serialization_profile *p, unsigned stage)
{
    if (!p || stage > 4)
    {
        return;
    }
    const clock_t now = p->read_clock ? p->read_clock() : litryn_platform_thread_clock();
    if (p->svg_entered && p->svg_stage < 4 && p->svg_begin != (clock_t)-1 && now != (clock_t)-1 &&
        now >= p->svg_begin)
    {
        const long double us =
            ((long double)now - (long double)p->svg_begin) * 1000000 / CLOCKS_PER_SEC;
        if (us < (long double)UINT64_MAX)
        {
            p->svg_us[p->svg_stage] = (litryn_u64)us;
            p->svg_valid |= 1u << p->svg_stage;
        }
    }
    p->svg_stage = stage;
    p->svg_begin = now;
    if (stage < 4)
    {
        p->svg_entered |= 1u << stage;
    }
}
#endif
