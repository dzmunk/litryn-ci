#include "line_route.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

/* The way of a line with right angles: what the agreed drawings show, place by place, and of
 * arbitrary boxes what every way has in common, against a count of turns found without the search.
 */

enum
{
    RIGHT = 1 << LITRYN_ROUTE_RIGHT,
    DOWN = 1 << LITRYN_ROUTE_DOWN,
    LEFT = 1 << LITRYN_ROUTE_LEFT,
    UP = 1 << LITRYN_ROUTE_UP,
    ANY = RIGHT | DOWN | LEFT | UP
};

/* An end on the middles of a box's sides. */
static litryn_route_end boxed(unsigned sides, int64_t left, int64_t top, int64_t right,
                              int64_t bottom)
{
    const int64_t x = left + (right - left) / 2;
    const int64_t y = top + (bottom - top) / 2;
    return (litryn_route_end){.sides = sides,
                              .at = {{right, y}, {x, bottom}, {left, y}, {x, top}},
                              .object = true,
                              .box = {left, top, right, bottom}};
}

static litryn_route_end bare(int64_t x, int64_t y)
{
    return (litryn_route_end){.sides = ANY, .at = {{x, y}, {x, y}, {x, y}, {x, y}}};
}

static bool goes(const litryn_route_request *q, size_t count, const int64_t (*expected)[2])
{
    int64_t at[LITRYN_ROUTE_POINTS][2];
    size_t made = 0;
    CHECK(litryn_line_route(q, at, &made) == LITRYN_OK);
    CHECK(made == count);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(at[i][0] == expected[i][0] && at[i][1] == expected[i][1]);
    }
    return true;
}

static bool agreed_ways(void)
{
    /* One box over two: each line turns in the gap between them. */
    litryn_route_request q = {.end = {boxed(DOWN, 100, 0, 200, 40), boxed(UP, 20, 100, 80, 140)},
                              .crosses = {false, true},
                              .cross = {0, 70},
                              .round = {-5, -5, 305, 145}};
    CHECK(goes(&q, 4, (const int64_t[][2]){{150, 40}, {150, 70}, {50, 70}, {50, 100}}));
    /* Straight where the two stand in line. */
    q.end[1] = boxed(UP, 120, 100, 180, 140);
    CHECK(goes(&q, 2, (const int64_t[][2]){{150, 40}, {150, 100}}));
    /* Its first turn where it is asked for, and no turn more for it. */
    q.turns = true;
    q.turn = 12;
    CHECK(goes(&q, 2, (const int64_t[][2]){{150, 40}, {150, 100}}));
    q.end[1] = boxed(UP, 20, 100, 80, 140);
    CHECK(goes(&q, 4, (const int64_t[][2]){{150, 40}, {150, 52}, {50, 52}, {50, 100}}));
    q.turns = false;
    /* From a right side to a right side, outside all three boxes. */
    q = (litryn_route_request){.end = {boxed(RIGHT, 30, 200, 90, 240), boxed(RIGHT, 30, 0, 90, 40)},
                               .crosses = {false, true},
                               .cross = {0, 170},
                               .round = {-5, -5, 125, 245}};
    CHECK(goes(&q, 4, (const int64_t[][2]){{90, 220}, {125, 220}, {125, 20}, {90, 20}}));
    /* One turn from a right side to a top. */
    q.end[0] = boxed(RIGHT, 0, 0, 40, 40);
    q.end[1] = boxed(UP, 100, 100, 140, 140);
    CHECK(goes(&q, 3, (const int64_t[][2]){{40, 20}, {120, 20}, {120, 100}}));
    /* A side not written: the one with the fewest turns, and of two the one that faces. */
    q.end[1].sides = ANY;
    CHECK(goes(&q, 3, (const int64_t[][2]){{40, 20}, {120, 20}, {120, 100}}));
    q.end[0].sides = ANY;
    q.end[1] = boxed(LEFT, 100, 0, 140, 40);
    CHECK(goes(&q, 2, (const int64_t[][2]){{40, 20}, {100, 20}}));
    /* Between two bare points, the first piece level. */
    q = (litryn_route_request){.end = {bare(0, 0), bare(0, 0)}, .runs = true, .run = {30, 20}};
    CHECK(goes(&q, 3, (const int64_t[][2]){{0, 0}, {30, 0}, {30, 20}}));
    q.run[1] = 0;
    CHECK(goes(&q, 2, (const int64_t[][2]){{0, 0}, {30, 0}}));
    /* One place has no way, and a place out of reach is a limit. */
    int64_t at[LITRYN_ROUTE_POINTS][2];
    size_t made = 0;
    q.run[0] = 0;
    CHECK(litryn_line_route(&q, at, &made) == LITRYN_ERROR_INVALID_ARGUMENT && !made);
    q.run[0] = INT64_MAX;
    CHECK(litryn_line_route(&q, at, &made) == LITRYN_ERROR_LIMIT && !made);
    return true;
}

/* Whether the piece between two places runs inside a box. */
static bool runs_inside(const int64_t a[2], const int64_t b[2], const int64_t box[4])
{
    const int64_t low[2] = {a[0] < b[0] ? a[0] : b[0], a[1] < b[1] ? a[1] : b[1]};
    const int64_t high[2] = {a[0] < b[0] ? b[0] : a[0], a[1] < b[1] ? b[1] : a[1]};
    return high[0] > box[0] && low[0] < box[2] && high[1] > box[1] && low[1] < box[3];
}

/* Every pair of sides of boxes that stand apart: pieces level and upright by turns, out of the one
 * side and in by the other, round both boxes, and the same number of pieces from the other end. */
static bool any_two_boxes(void)
{
    static const int64_t out[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    srand(7);
    for (size_t trial = 0; trial < 4000; ++trial)
    {
        int64_t box[2][4];
        bool apart = false;
        while (!apart)
        {
            for (size_t k = 0; k < 2; ++k)
            {
                box[k][0] = rand() % 400;
                box[k][1] = rand() % 400;
                box[k][2] = box[k][0] + 20 + rand() % 100;
                box[k][3] = box[k][1] + 20 + rand() % 100;
            }
            apart = box[0][2] + 2 < box[1][0] || box[1][2] + 2 < box[0][0] ||
                    box[0][3] + 2 < box[1][1] || box[1][3] + 2 < box[0][1];
        }
        const unsigned side[2] = {(unsigned)(trial % 4), (unsigned)(trial / 4 % 4)};
        litryn_route_request q = {0};
        for (size_t k = 0; k < 2; ++k)
        {
            q.end[k] = boxed(1u << side[k], box[k][0], box[k][1], box[k][2], box[k][3]);
        }
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const size_t first = box[0][axis] < box[1][axis] ? 0 : 1;
            q.crosses[axis] = box[first][axis + 2] < box[1 - first][axis];
            q.cross[axis] = (box[first][axis + 2] + box[1 - first][axis]) / 2;
            const int64_t far =
                box[0][axis + 2] > box[1][axis + 2] ? box[0][axis + 2] : box[1][axis + 2];
            q.round[axis] = box[first][axis] - 5;
            q.round[axis + 2] = far + 5;
        }
        int64_t at[LITRYN_ROUTE_POINTS][2];
        size_t count = 0;
        CHECK(litryn_line_route(&q, at, &count) == LITRYN_OK);
        CHECK(count >= 2 && count <= LITRYN_ROUTE_POINTS);
        for (size_t i = 0; i + 1 < count; ++i)
        {
            const int64_t way[2] = {at[i + 1][0] - at[i][0], at[i + 1][1] - at[i][1]};
            CHECK((way[0] == 0) != (way[1] == 0));
            CHECK(!i || (way[0] == 0) != (at[i][0] == at[i - 1][0]));
            CHECK(!runs_inside(at[i], at[i + 1], box[0]));
            CHECK(!runs_inside(at[i], at[i + 1], box[1]));
            CHECK(i || way[0] * out[side[0]][0] + way[1] * out[side[0]][1] > 0);
            CHECK(i + 2 < count || way[0] * out[side[1]][0] + way[1] * out[side[1]][1] < 0);
        }
        CHECK(!memcmp(at[0], q.end[0].at[side[0]], sizeof(at[0])));
        CHECK(!memcmp(at[count - 1], q.end[1].at[side[1]], sizeof(at[0])));
        /* Turns have the sides' parity, and one is enough where each end lies ahead of the other.
         */
        const bool across = ((side[0] ^ side[1]) & 1u) != 0;
        CHECK((count % 2 == 1) == across);
        const int64_t apart_by[2] = {at[count - 1][0] - at[0][0], at[count - 1][1] - at[0][1]};
        const int64_t ahead = apart_by[0] * out[side[0]][0] + apart_by[1] * out[side[0]][1];
        const int64_t before = -apart_by[0] * out[side[1]][0] - apart_by[1] * out[side[1]][1];
        CHECK(!across || (count == 3) == (ahead > 0 && before > 0));
        const litryn_route_end swapped = q.end[0];
        q.end[0] = q.end[1];
        q.end[1] = swapped;
        size_t back = 0;
        CHECK(litryn_line_route(&q, at, &back) == LITRYN_OK && back == count);
    }
    return true;
}

/* Boxes over one another leave no way round: it goes through rather than not at all. */
static bool boxes_over_one_another(void)
{
    litryn_route_request q = {.end = {boxed(RIGHT, 0, 0, 100, 100), boxed(LEFT, 50, 20, 150, 90)},
                              .round = {-5, -5, 155, 105}};
    int64_t at[LITRYN_ROUTE_POINTS][2];
    size_t count = 0;
    CHECK(litryn_line_route(&q, at, &count) == LITRYN_OK && count >= 2);
    CHECK(at[0][0] == 100 && at[0][1] == 50 && at[count - 1][0] == 50 && at[count - 1][1] == 55);
    return true;
}

int main(void)
{
    return agreed_ways() && any_two_boxes() && boxes_over_one_another() ? 0 : 1;
}
