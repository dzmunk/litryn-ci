/* The way of a line with right angles: the fewest turns over the few places it can turn at. */
#include "line_route.h"

#include <string.h>

#define FAR (INT64_C(1) << 58)

enum
{
    PLACES = 6, /* On each axis: both ends, where it crosses, both outsides, its first turn. */
    PIECES = LITRYN_ROUTE_POINTS - 1
};

/* What a way costs beside its turns, the first that differs deciding. */
typedef struct cost
{
    bool known, off; /* It first turns elsewhere than it is asked to. */
    int64_t length;
} cost;

/* From one side of the start to one of the end. */
typedef struct search
{
    int64_t place[2][PLACES];
    size_t places[2];
    size_t from[2], to[2]; /* Of `place`, by axis. */
    unsigned leaves, arrives;
    const int64_t *box[2]; /* The two objects', NULL for none. */
    bool turns;
    int64_t turn;                                    /* Where on its first piece's axis. */
    cost best[2][LITRYN_ROUTE_WAYS][PLACES][PLACES]; /* By its last piece: this one and the last. */
    unsigned char came[PIECES][LITRYN_ROUTE_WAYS][PLACES][PLACES]; /* Where that piece began. */
    unsigned char way[PIECES][LITRYN_ROUTE_WAYS][PLACES][PLACES];  /* And how it got there. */
} search;

static bool cheaper(const cost *a, const cost *b)
{
    return !b->known || (a->off != b->off ? b->off : a->length < b->length);
}

/* Whether the piece from `a` to `b` on `axis`, at `across` on the other, runs inside the box. */
static bool inside(const int64_t *box, unsigned axis, int64_t a, int64_t b, int64_t across)
{
    const int64_t low = a < b ? a : b;
    const int64_t high = a < b ? b : a;
    return box && low < box[axis + 2] && high > box[axis] && across > box[1 - axis] &&
           across < box[3 - axis];
}

static void add_place(search *s, unsigned axis, int64_t at, size_t *out)
{
    size_t k = 0;
    while (k < s->places[axis] && s->place[axis][k] != at)
    {
        ++k;
    }
    if (k == s->places[axis])
    {
        s->place[axis][s->places[axis]++] = at;
    }
    if (out)
    {
        *out = k;
    }
}

/* Every piece on from the place `x`, `y` (of `place`) in the way `way`, the line's `n`th. */
static void go_on(search *s, size_t n, const size_t at[2], unsigned before, unsigned way)
{
    const unsigned axis = way & 1u;
    const bool ahead = way < LITRYN_ROUTE_LEFT;
    const int64_t here = s->place[axis][at[axis]];
    const int64_t across = s->place[1 - axis][at[1 - axis]];
    for (size_t k = 0; k < s->places[axis]; ++k)
    {
        const int64_t there = s->place[axis][k];
        if (ahead ? there <= here : there >= here)
        {
            continue;
        }
        size_t to[2] = {at[0], at[1]};
        to[axis] = k;
        const bool last = way == s->arrives && to[0] == s->to[0] && to[1] == s->to[1];
        /* What leaves an object's side, and what comes to one, is outside it. */
        if ((n && inside(s->box[0], axis, here, there, across)) ||
            (!last && inside(s->box[1], axis, here, there, across)))
        {
            continue;
        }
        const cost *was = n ? &s->best[(n - 1) & 1u][before][at[0]][at[1]] : NULL;
        const cost now = {.known = true,
                          .off = was ? was->off : !last && s->turns && there != s->turn,
                          .length =
                              (was ? was->length : 0) + (ahead ? there - here : here - there)};
        cost *best = &s->best[n & 1u][way][to[0]][to[1]];
        if (cheaper(&now, best))
        {
            *best = now;
            s->came[n][way][to[0]][to[1]] = (unsigned char)at[axis];
            s->way[n][way][to[0]][to[1]] = (unsigned char)before;
        }
    }
}

/* The way with the fewest turns, `pieces` of it at most: how many it has, 0 for none, and what it
 * costs beside them. */
static size_t find_way(search *s, size_t pieces, cost *out)
{
    for (size_t n = 0; n < pieces; ++n)
    {
        memset(s->best[n & 1u], 0, sizeof(s->best[0]));
        if (!n)
        {
            go_on(s, 0, s->from, 0, s->leaves);
        }
        for (unsigned before = 0; n && before < LITRYN_ROUTE_WAYS; ++before)
        {
            for (size_t x = 0; x < s->places[0]; ++x)
            {
                for (size_t y = 0; y < s->places[1]; ++y)
                {
                    const size_t at[2] = {x, y};
                    if (s->best[(n - 1) & 1u][before][x][y].known)
                    {
                        go_on(s, n, at, before, (before + 1) % LITRYN_ROUTE_WAYS);
                        go_on(s, n, at, before, (before + 3) % LITRYN_ROUTE_WAYS);
                    }
                }
            }
        }
        *out = s->best[n & 1u][s->arrives][s->to[0]][s->to[1]];
        if (out->known)
        {
            return n + 1;
        }
    }
    return 0;
}

/* The places of the way found, from its end back. */
static void read_way(const search *s, size_t pieces, int64_t out[LITRYN_ROUTE_POINTS][2])
{
    size_t at[2] = {s->to[0], s->to[1]};
    unsigned way = s->arrives;
    for (size_t n = pieces; n-- > 0;)
    {
        out[n + 1][0] = s->place[0][at[0]];
        out[n + 1][1] = s->place[1][at[1]];
        const unsigned before = s->way[n][way][at[0]][at[1]];
        at[way & 1u] = s->came[n][way][at[0]][at[1]];
        way = before;
    }
    out[0][0] = s->place[0][s->from[0]];
    out[0][1] = s->place[1][s->from[1]];
}

/* How far the side `way` of the end's object faces away from what stands at `other`. */
static int64_t faces_away(const litryn_route_end *end, unsigned way, const int64_t other[2])
{
    const unsigned axis = way & 1u;
    const int64_t middle = end->box[axis] + (end->box[axis + 2] - end->box[axis]) / 2;
    return !end->object ? 0 : way < LITRYN_ROUTE_LEFT ? middle - other[axis] : other[axis] - middle;
}

/* The end's own middle: of its object's box, or the place itself. */
static void middle_of(const litryn_route_end *end, const int64_t at[2], int64_t out[2])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        out[axis] =
            end->object ? end->box[axis] + (end->box[axis + 2] - end->box[axis]) / 2 : at[axis];
    }
}

static void open_search(const litryn_route_request *q, const int64_t from[2], const int64_t to[2],
                        unsigned leaves, unsigned enters, bool blocked, search *s)
{
    s->places[0] = s->places[1] = 0;
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        add_place(s, axis, from[axis], &s->from[axis]);
        add_place(s, axis, to[axis], &s->to[axis]);
        if (q->crosses[axis])
        {
            add_place(s, axis, q->cross[axis], NULL);
        }
        add_place(s, axis, q->round[axis], NULL);
        add_place(s, axis, q->round[axis + 2], NULL);
    }
    s->leaves = leaves;
    s->arrives = (enters + 2) % LITRYN_ROUTE_WAYS;
    s->turns = q->turns;
    s->turn = from[leaves & 1u] + (leaves < LITRYN_ROUTE_LEFT ? q->turn : -q->turn);
    if (q->turns)
    {
        add_place(s, leaves & 1u, s->turn, NULL);
    }
    for (size_t k = 0; k < 2; ++k)
    {
        s->box[k] = blocked && q->end[k].object ? q->end[k].box : NULL;
    }
}

static bool near_enough(const litryn_route_request *q)
{
    bool near = q->turn >= 0 && q->turn < FAR;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        near = near && q->run[axis] > -FAR && q->run[axis] < FAR;
        near = near && (!q->crosses[axis] || (q->cross[axis] > -FAR && q->cross[axis] < FAR));
        for (size_t k = 0; k < 2; ++k)
        {
            near = near && q->round[axis + 2 * k] > -FAR && q->round[axis + 2 * k] < FAR;
            for (size_t way = 0; way < LITRYN_ROUTE_WAYS; ++way)
            {
                near = near && q->end[k].at[way][axis] > -FAR && q->end[k].at[way][axis] < FAR;
            }
        }
    }
    return near;
}

litryn_result litryn_line_route(const litryn_route_request *q, int64_t out[LITRYN_ROUTE_POINTS][2],
                                size_t *count)
{
    *count = 0;
    if (!near_enough(q))
    {
        return LITRYN_ERROR_LIMIT;
    }
    search s;
    memset(&s, 0, sizeof(s));
    size_t least = PIECES + 1;
    cost best = {.known = false};
    int64_t away = 0;
    for (unsigned blocked = 2; blocked-- > 0 && least > PIECES;)
    {
        for (unsigned pair = 0; pair < LITRYN_ROUTE_WAYS * LITRYN_ROUTE_WAYS; ++pair)
        {
            const unsigned leaves = pair / LITRYN_ROUTE_WAYS;
            const unsigned enters = pair % LITRYN_ROUTE_WAYS;
            if (!((q->end[0].sides >> leaves) & 1u) || !((q->end[1].sides >> enters) & 1u))
            {
                continue;
            }
            const int64_t *from = q->end[0].at[leaves];
            const int64_t moved[2] = {from[0] + q->run[0], from[1] + q->run[1]};
            const int64_t *to = q->runs ? moved : q->end[1].at[enters];
            open_search(q, from, to, leaves, enters, blocked != 0, &s);
            cost found = {.known = false};
            const size_t pieces = find_way(&s, least < PIECES ? least : PIECES, &found);
            int64_t middle[2][2];
            middle_of(&q->end[0], from, middle[0]);
            middle_of(&q->end[1], to, middle[1]);
            const int64_t faces = faces_away(&q->end[0], leaves, middle[1]) +
                                  faces_away(&q->end[1], enters, middle[0]);
            if (!pieces || (pieces == least && (found.off != best.off ? found.off
                                                : faces != away       ? faces > away
                                                                      : !cheaper(&found, &best))))
            {
                continue;
            }
            least = pieces;
            best = found;
            away = faces;
            *count = pieces + 1;
            read_way(&s, pieces, out);
        }
    }
    return *count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}
