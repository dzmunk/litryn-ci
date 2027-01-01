#ifndef LITRYN_TEST_PATH_SEGMENTS_H
#define LITRYN_TEST_PATH_SEGMENTS_H

#include "path_geometry.h"
#include <stdbool.h>
#include <stddef.h>

/* Whether `count` segments are the same in every field. Their bytes may differ: a segment has some
 * between its fields that no value sets. */
static inline bool same_segments(const litryn_path_segment *a, const litryn_path_segment *b,
                                 size_t count)
{
    bool same = true;
    for (size_t i = 0; i < count; ++i)
    {
        same = same && a[i].verb == b[i].verb;
        for (size_t p = 0; p < 3; ++p)
        {
            same = same && a[i].x[p] == b[i].x[p] && a[i].y[p] == b[i].y[p];
        }
    }
    return same;
}

#endif
