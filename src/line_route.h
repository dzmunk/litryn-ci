#ifndef LITRYN_LINE_ROUTE_H
#define LITRYN_LINE_ROUTE_H

#include "litryn/result.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The way of a line with right angles between two places (LANGUAGE "Lines with right angles"), of
 * level and upright pieces, in Q31.32 inches. */

/* The four ways a piece can run, clockwise: the axis is the way's lowest bit. */
enum
{
    LITRYN_ROUTE_RIGHT,
    LITRYN_ROUTE_DOWN,
    LITRYN_ROUTE_LEFT,
    LITRYN_ROUTE_UP,
    LITRYN_ROUTE_WAYS
};

/* One end. It may leave its object on each side whose bit, 1 << way, `sides` has, standing at
 * at[way] there; a point that is no object's side has all four, at one place. With `object`, `box`
 * (left, top, right, bottom) is its object's, which the line's other pieces keep out of, and of two
 * sides alike in turns it leaves by the one that faces the other end. */
typedef struct litryn_route_end
{
    unsigned sides;
    int64_t at[LITRYN_ROUTE_WAYS][2];
    bool object;
    int64_t box[4];
} litryn_route_end;

typedef struct litryn_route_request
{
    litryn_route_end end[2]; /* Its start, then its end. */
    bool runs;               /* Its end stands at its start's place, moved by `run`, instead. */
    int64_t run[2];
    /* Where it turns on its way across (`crosses` for each axis: where on that axis), and the box
     * it goes along the outside of where it must go round. */
    bool crosses[2];
    int64_t cross[2], round[4];
    bool turns; /* It first turns `turn` from its start, where that takes no more turns. */
    int64_t turn;
} litryn_route_request;

enum
{
    LITRYN_ROUTE_POINTS = 8
};

/* The way with the fewest turns, of these the one that first turns where it is asked to, then the
 * one facing, then the shortest: its *count points, its start first, two for a straight one. It
 * goes through the objects only where no way goes round. Its ends in one place are
 * LITRYN_ERROR_INVALID_ARGUMENT, a place beyond +-2^58 LITRYN_ERROR_LIMIT. */
litryn_result litryn_line_route(const litryn_route_request *q, int64_t out[LITRYN_ROUTE_POINTS][2],
                                size_t *count);

#endif
