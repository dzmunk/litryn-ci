#include "native_edit.h"
#include "native_inspection_packet.h"
#include "test.h"
#include "test_page_boxes.h"
#undef CHECK
#include <stdio.h>
#include <string.h>
#define CHECK(x) \
    do \
    { \
        if (!(x)) \
        { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            return 1; \
        } \
    } while (0)

#include "test_native_answers.h"
#include "test_native_blank.h"
#include "test_native_cross_range.h"
#include "test_native_frames.h"
#include "test_native_gap.h"
#include "test_native_word.h"

/* litryn_native_edit_target_place at every position up to `logicals` of every target, against all
 * the stops read in turn: one standing there, on the side asked for where any has it. */
static int every_place(const litryn_native_edit *v, litryn_inspection_identity id, size_t targets,
                       size_t logicals)
{
    litryn_native_edit_view shape;
    CHECK(litryn_native_edit_get(v, &shape) == LITRYN_OK);
    for (size_t at = 0; at < targets * logicals * 2; ++at)
    {
        const size_t target = at / (logicals * 2);
        const size_t logical = at / 2 % logicals;
        const bool after = at % 2 != 0;
        bool any = false;
        bool sided = false;
        litryn_native_edit_stop stop;
        for (size_t i = 0; i < 2 * shape.count; ++i)
        {
            if (litryn_native_edit_stop_get(v, id, i, &stop) == LITRYN_OK &&
                stop.target == target && stop.logical == logical)
            {
                any = true;
                sided = sided || stop.after == after;
            }
        }
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_target_place(v, id, target, logical, after, &h) == LITRYN_OK &&
              (h.outcome == LITRYN_NATIVE_EDIT_CARET) == any);
        CHECK(!any || (h.stop.target == target && h.stop.logical == logical &&
                       h.stop.after == (sided ? after : !after)));
    }
    return 0;
}

/* Text on both sides of a wrap: a row's two stretches are consecutive lines
 * sharing one band. A vertical step passes the row's other stretch and takes the nearest
 * placement in any stretch of the next row. Lines 0 (x 0 to 20) and 1 (x 60 to 80) share the band
 * 0 to 10; line 2 spans x 0 to 80 below them. */
static int row_queries(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};

    static const struct
    {
        litryn_u32 line;
        litryn_i64 left, top;
    } at[] = {{0, 0, 0},  {0, 10, 0},  {1, 60, 0},  {1, 70, 0},
              {2, 0, 10}, {2, 20, 10}, {2, 40, 10}, {2, 60, 10}};

    litryn_native_edit_cell cells[8];
    for (size_t i = 0; i < 8; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = 0,
                                             .page = 0,
                                             .line = at[i].line,
                                             .cluster = i,
                                             .start = 2 * i,
                                             .length = 2,
                                             .left = at[i].left,
                                             .top = at[i].top,
                                             .right = at[i].left + (at[i].line == 2 ? 20 : 10),
                                             .bottom = at[i].top + 10,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
    }
    litryn_page_box boxes[1];
    test_page_boxes(boxes, 1);
    const litryn_native_edit_descriptors d = {id,    1,     1,    3,    8,    cells, 8,
                                              boxes, false, NULL, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    test_allocator_state allocations = {0};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
          LITRYN_OK);
    litryn_native_edit_hit h;
    /* Down from the left stretch: past the right one, to the row below near x 5. */
    CHECK(litryn_native_edit_move(v, id, 0, LITRYN_NATIVE_EDIT_DOWN, 5, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 2 && h.stop.x == 0);
    /* Down from the right stretch: to the row below near x 65. */
    CHECK(litryn_native_edit_move(v, id, 4, LITRYN_NATIVE_EDIT_DOWN, 65, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 2 && h.stop.x == 60);
    /* Up from below: the nearest stretch of the row above, the right one near x 78, the left
     * one near x 3 (a tie between two placements would be ambiguous). */
    CHECK(litryn_native_edit_move(v, id, 14, LITRYN_NATIVE_EDIT_UP, 78, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 1 && h.stop.x == 80);
    CHECK(litryn_native_edit_move(v, id, 8, LITRYN_NATIVE_EDIT_UP, 3, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 0 && h.stop.x == 0);
    /* Up from either stretch of the first row: nothing above it, not the stretch beside it. */
    CHECK(litryn_native_edit_move(v, id, 4, LITRYN_NATIVE_EDIT_UP, 65, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_NONE);
    CHECK(litryn_native_edit_move(v, id, 0, LITRYN_NATIVE_EDIT_UP, 5, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_NONE);
    /* Right from the left stretch's end crosses the gap into the right stretch. */
    CHECK(litryn_native_edit_move(v, id, 3, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 1);
    litryn_native_edit_destroy(v);
    CHECK(!allocations.live_count);
    puts("PASS rows: a vertical step passes a row's other stretch, takes the nearest of the next");
    return 0;
}

/* Home and End (litryn_native_edit_line_edge): the first and last caret positions of a stop's
 * line. row_queries' lines 0 and 1 meet at a soft wrap (logical 4 is cell 1's end on line 0 and
 * cell 2's start on line 1): End stays on line 0 there and Home on line 1, each idempotent; a
 * stretch beside a wrap is a line of its own; a right-to-left line starts at its right edge. */
static int line_edges(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};

    static const struct
    {
        litryn_u32 line;
        litryn_i64 left, top;
    } at[] = {{0, 0, 0},  {0, 10, 0},  {1, 60, 0},  {1, 70, 0},
              {2, 0, 10}, {2, 20, 10}, {2, 40, 10}, {2, 60, 10}};

    litryn_native_edit_cell cells[8];
    for (size_t i = 0; i < 8; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = 0,
                                             .page = 0,
                                             .line = at[i].line,
                                             .cluster = i,
                                             .start = 2 * i,
                                             .length = 2,
                                             .left = at[i].left,
                                             .top = at[i].top,
                                             .right = at[i].left + (at[i].line == 2 ? 20 : 10),
                                             .bottom = at[i].top + 10,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
    }
    litryn_page_box boxes[1];
    test_page_boxes(boxes, 1);
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};

    static const struct
    {
        size_t from;
        bool end;
        size_t to;
        litryn_u32 line;
        litryn_i64 x;
    } moves[] = {{0, true, 3, 0, 20},  {3, true, 3, 0, 20},  {2, false, 0, 0, 0},
                 {0, false, 0, 0, 0},  {4, false, 4, 1, 60}, {7, false, 4, 1, 60},
                 {4, true, 7, 1, 80},  {7, true, 7, 1, 80},  {11, false, 8, 2, 0},
                 {8, true, 15, 2, 80}, {15, true, 15, 2, 80}};

    test_allocator_state allocations = {0};
    {
        const litryn_native_edit_descriptors d = {id,    1,     1,    3,    8,    cells, 8,
                                                  boxes, false, NULL, NULL, NULL, NULL};
        litryn_native_edit *v = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
              LITRYN_OK);
        for (size_t k = 0; k < sizeof(moves) / sizeof(moves[0]); ++k)
        {
            litryn_native_edit_hit h;
            CHECK(litryn_native_edit_line_edge(v, id, moves[k].from, moves[k].end, &h) ==
                      LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == moves[k].to &&
                  h.stop.line == moves[k].line && h.stop.x == moves[k].x &&
                  h.stop.after == (moves[k].to % 2 != 0) && h.visits > 0);
        }
        litryn_native_edit_destroy(v);
    }
    {
        /* One right-to-left line: logical 0 to 6 placed from x 60 down to 0. */
        for (size_t i = 0; i < 3; ++i)
        {
            cells[i] = (litryn_native_edit_cell){.target = 0,
                                                 .page = 0,
                                                 .line = 0,
                                                 .cluster = i,
                                                 .start = 2 * i,
                                                 .length = 2,
                                                 .left = 40 - 20 * (litryn_i64)i,
                                                 .top = 0,
                                                 .right = 60 - 20 * (litryn_i64)i,
                                                 .bottom = 10,
                                                 .rtl = true,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
        }
        const litryn_native_edit_descriptors d = {id,    1,     1,    1,    3,    cells, 3,
                                                  boxes, false, NULL, NULL, NULL, NULL};
        litryn_native_edit *v = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
              LITRYN_OK);
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_line_edge(v, id, 2, false, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 1 && h.stop.logical == 0 &&
              h.stop.x == 60 && !h.stop.after);
        CHECK(litryn_native_edit_line_edge(v, id, 1, true, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 4 && h.stop.logical == 6 &&
              h.stop.x == 0 && h.stop.after);
        litryn_native_edit_destroy(v);
    }
    {
        /* One physical line: a Text (cells 0 and 1, x 0 to 40), an inline picture of its own
         * target in it (cell 2, x 40 to 60) and the Text's next target after it (cell 3, x 60 to
         * 80); then a stretch beside a wrap at the same height, a line of its own (cell 4, line
         * 1, x 100 to 120). End from anywhere on the first line lands after cell 3 and Home
         * before cell 0, from the picture too; the stretch keeps its own edges. */
        static const struct
        {
            size_t target, line;
            litryn_i64 left, right;
        } line[] = {
            {0, 0, 0, 20}, {0, 0, 20, 40}, {1, 0, 40, 60}, {2, 0, 60, 80}, {3, 1, 100, 120}};

        for (size_t i = 0; i < 5; ++i)
        {
            cells[i] = (litryn_native_edit_cell){.target = line[i].target,
                                                 .page = 0,
                                                 .line = (litryn_u32)line[i].line,
                                                 .cluster = i,
                                                 .start = 2 * i,
                                                 .length = 2,
                                                 .left = line[i].left,
                                                 .top = 0,
                                                 .right = line[i].right,
                                                 .bottom = 10,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
        }
        const litryn_native_edit_descriptors d = {id,    4,     1,    2,    5,    cells, 5,
                                                  boxes, false, NULL, NULL, NULL, NULL};
        litryn_native_edit *v = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
              LITRYN_OK);

        static const struct
        {
            size_t from;
            bool end;
            size_t to;
        } edges[] = {{0, true, 7},  {3, true, 7},  {4, true, 7},  {5, false, 0}, {4, false, 0},
                     {7, false, 0}, {6, false, 0}, {1, false, 0}, {8, true, 9},  {9, false, 8}};

        for (size_t k = 0; k < sizeof(edges) / sizeof(edges[0]); ++k)
        {
            litryn_native_edit_hit h;
            CHECK(litryn_native_edit_line_edge(v, id, edges[k].from, edges[k].end, &h) ==
                      LITRYN_OK &&
                  h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == edges[k].to &&
                  h.stop.after == (edges[k].to % 2 != 0));
        }
        litryn_native_edit_destroy(v);
        /* The picture first: cell 0 its own target, the Text cells 1 and 2 after it. */
        for (size_t i = 0; i < 3; ++i)
        {
            cells[i].target = i ? 1 : 0;
            cells[i].left = 20 * (litryn_i64)i;
            cells[i].right = 20 * (litryn_i64)i + 20;
        }
        const litryn_native_edit_descriptors first = {id,    2,     1,    1,    3,    cells, 3,
                                                      boxes, false, NULL, NULL, NULL, NULL};
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &first, limits, &v) ==
              LITRYN_OK);
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_line_edge(v, id, 3, false, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 0 && !h.stop.after);
        CHECK(litryn_native_edit_line_edge(v, id, 0, true, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 5 && h.stop.after);
        litryn_native_edit_destroy(v);
    }
    CHECK(!allocations.live_count);
    puts("PASS line edges: Home and End at a soft wrap stay on their line, a stretch is a line, "
         "a right-to-left line starts at its right edge, an inline picture at a line's start, "
         "middle or end is in its line and a stretch beside it is not");
    return 0;
}

/* A formula broken over three lines (litryn_native_edit_cell.continuation): "ab" (target 0) on
 * line 0, the formula (target 1, logical 2 to 8) from x 20 on line 0 through line 1 to x 30 on line
 * 2, "c" (target 2) after it. Its start stop is its opening continuation's left, its end its own
 * cell's right, and it has no other; arrows, points and Delete/Backspace reach them; the flags
 * anywhere else are refused. */
static int broken_formula_stops(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};

    static const struct
    {
        litryn_u32 target, line, start, length;
        litryn_i64 left, right;
        bool continuation, continued, opening;
    } at[] = {{0, 0, 0, 1, 0, 10, false, false, false}, {0, 0, 1, 1, 10, 20, false, false, false},
              {1, 0, 2, 6, 20, 100, true, false, true}, {1, 1, 2, 6, 0, 100, true, false, false},
              {1, 2, 2, 6, 0, 30, false, true, false},  {2, 2, 8, 1, 30, 40, false, false, false}};

    litryn_native_edit_cell cells[6];
    for (size_t i = 0; i < 6; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = at[i].target,
                                             .line = at[i].line,
                                             .cluster = i,
                                             .start = at[i].start,
                                             .length = at[i].length,
                                             .left = at[i].left,
                                             .top = 10 * (litryn_i64)at[i].line,
                                             .right = at[i].right,
                                             .bottom = 10 * (litryn_i64)at[i].line + 10,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                             .continuation = at[i].continuation,
                                             .continued = at[i].continued,
                                             .opening = at[i].opening};
    }
    litryn_page_box boxes[1];
    test_page_boxes(boxes, 1);
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    test_allocator_state allocations = {0};
    const litryn_allocator a = test_allocator_make(&allocations);
    litryn_native_edit_descriptors d = {id,    3,     1,    3,    6,    cells, 6,
                                        boxes, false, NULL, NULL, NULL, NULL};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(a, &d, limits, &v) == LITRYN_OK);
    litryn_native_edit_stop stop;
    CHECK(litryn_native_edit_stop_get(v, id, 4, &stop) == LITRYN_OK && stop.logical == 2 &&
          !stop.after && stop.line == 0 && stop.x == 20);
    CHECK(litryn_native_edit_stop_get(v, id, 9, &stop) == LITRYN_OK && stop.logical == 8 &&
          stop.after && stop.line == 2 && stop.x == 30);
    CHECK(every_place(v, id, 3, 10) == 0);
    static const size_t none[] = {5, 6, 7, 8};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(litryn_native_edit_stop_get(v, id, none[i], &stop) != LITRYN_OK);
    }
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_move(v, id, 9, LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 4);
    CHECK(litryn_native_edit_move(v, id, 4, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 9);
    /* From "ab"'s end, the boundary the formula's start shares: past it to its end, two lines
     * down. */
    CHECK(litryn_native_edit_move(v, id, 3, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 8);
    /* From "c"'s start, the boundary its end shares: past it to its start, two lines up. */
    CHECK(litryn_native_edit_move(v, id, 10, LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 4);

    static const struct
    {
        litryn_i64 x, y;
        size_t stop;
    } points[] = {{25, 5, 4}, {95, 5, 9}, {5, 15, 4}, {95, 15, 9}, {5, 25, 4}, {25, 25, 9}};

    for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); ++i)
    {
        CHECK(litryn_native_edit_frame_point(v, id, 1, SIZE_MAX, 0, points[i].x, points[i].y, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == points[i].stop);
    }
    CHECK(litryn_native_edit_adjacent(v, id, 9, false, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 4);
    CHECK(litryn_native_edit_adjacent(v, id, 4, true, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 9);
    litryn_native_edit_destroy(v);
    /* Refused: an opening cell that is no continuation, a continuation that is continued, a
     * continued cell right to left or with a word edge before it. */
    for (unsigned k = 0; k < 4; ++k)
    {
        litryn_native_edit_cell wrong[6];
        memcpy(wrong, cells, sizeof(wrong));
        if (k == 0)
        {
            wrong[4].opening = true;
        }
        else if (k == 1)
        {
            wrong[3].continued = true;
        }
        else if (k == 2)
        {
            wrong[4].rtl = true;
        }
        else
        {
            wrong[4].logical_before_word = LITRYN_NATIVE_WORD_START;
        }
        d.cells = wrong;
        CHECK(litryn_native_edit_create(a, &d, limits, &v) != LITRYN_OK);
    }
    CHECK(!allocations.live_count);
    puts("PASS a broken formula: its start stop where it starts, its end where it ends, none "
         "between; arrows, points and Delete/Backspace reach them; misplaced flags refused");
    return 0;
}

/* A grapheme of several cells (litryn_native_edit_cell.joined_before): "x" (target 0), then a
 * grapheme whose base ends target 0 and whose mark opens target 1, shaped as one cluster, so the
 * two pieces share cluster 1. No stop stands at the junction; Delete from before the grapheme and
 * Backspace from after it reach its far edge in the other text; Right steps over it whole. The
 * index refuses a lone joined half, a partner on another line, a word edge at a junction and a
 * shared cluster that is no piece of another text. */
static int joined_cells(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_native_edit_cell cells[3];
    for (size_t i = 0; i < 3; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = i == 2 ? 1 : 0,
                                             .page = 0,
                                             .line = 0,
                                             .cluster = i ? 1 : 0,
                                             .start = i,
                                             .length = 1,
                                             .left = 10 * (litryn_i64)i,
                                             .top = 0,
                                             .right = 10 * (litryn_i64)i + 10,
                                             .bottom = 10,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
    }
    cells[1].joined_after = true;
    cells[2].joined_before = true;
    litryn_page_box boxes[1];
    test_page_boxes(boxes, 1);
    const litryn_native_edit_descriptors d = {id,    2,     1,    1,    2,    cells, 3,
                                              boxes, false, NULL, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    test_allocator_state allocations = {0};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
          LITRYN_OK);
    CHECK(litryn_native_edit_has_stop(&cells[1], false) &&
          !litryn_native_edit_has_stop(&cells[1], true));
    CHECK(!litryn_native_edit_has_stop(&cells[2], false) &&
          litryn_native_edit_has_stop(&cells[2], true));
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_adjacent(v, id, 1, true, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 5 && h.stop.target == 1);
    CHECK(litryn_native_edit_adjacent(v, id, 5, false, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 2 && h.stop.target == 0);
    CHECK(litryn_native_edit_move(v, id, 2, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 5);
    CHECK(litryn_native_edit_move(v, id, 5, LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 2);
    litryn_native_edit_destroy(v);
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_native_edit_cell bad[3] = {cells[0], cells[1], cells[2]};
        if (k == 0)
        {
            bad[2].joined_before = false; /* A lone joined half. */
        }
        else if (k == 1)
        {
            bad[2].line = 1; /* Its partner on another line. */
            bad[2].left = 0;
            bad[2].right = 10;
            bad[2].top = 10;
            bad[2].bottom = 20;
        }
        else if (k == 2)
        {
            bad[1].logical_after_word = 2; /* A word edge at the junction. */
        }
        else
        {
            bad[2].target = 0; /* A shared cluster in one text. */
        }
        const litryn_native_edit_descriptors e = {id,    2,     1,    2,    2,    bad, 3,
                                                  boxes, false, NULL, NULL, NULL, NULL};
        v = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &e, limits, &v) !=
                  LITRYN_OK &&
              !v);
    }
    CHECK(!allocations.live_count);
    puts("PASS joined cells: a grapheme across texts has no stop at its junction, keys and arrows "
         "step over it whole, and a lone, distant, word-edged or one-text piece is refused");
    return 0;
}

/* A cluster of three letters, a cell each (litryn_cluster_cut), left to right and right to left:
 * every stop, key, arrow and point answers as for three letters of a cluster each. Refused: a gap
 * between two of them, their order against their direction, a cluster met again after another. */
static int cluster_parts(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    litryn_page_box page;
    test_page_boxes(&page, 1);
    test_allocator_state allocations = {0};
    const litryn_allocator a = test_allocator_make(&allocations);
    for (size_t rtl = 0; rtl < 2; ++rtl)
    {
        litryn_native_edit *v[2] = {NULL, NULL};
        litryn_native_edit_cell cells[3];
        for (size_t own = 0; own < 2; ++own)
        {
            for (size_t i = 0; i < 3; ++i)
            {
                cells[i] = (litryn_native_edit_cell){.cluster = own ? i : 0,
                                                     .start = rtl ? 2 - i : i,
                                                     .length = 1,
                                                     .left = 10 * (litryn_i64)i,
                                                     .right = 10 * (litryn_i64)i + 10,
                                                     .bottom = 10,
                                                     .rtl = rtl,
                                                     .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
            }
            const litryn_native_edit_descriptors d = {id,    1,     1,    1,    3,    cells, 3,
                                                      &page, false, NULL, NULL, NULL, NULL};
            CHECK(litryn_native_edit_create(a, &d, limits, &v[own]) == LITRYN_OK);
        }
        for (size_t ask = 0; ask < 6 * 4 + 30; ++ask)
        {
            litryn_native_edit_hit hits[2];
            for (size_t own = 0; own < 2; ++own)
            {
                const size_t stop = ask / 4;
                const size_t way = ask % 4;
                CHECK((ask >= 24
                           ? litryn_native_edit_frame_point(v[own], id, 0, SIZE_MAX, 0,
                                                            (litryn_i64)ask - 24, 5, &hits[own])
                       : way < 2 ? litryn_native_edit_adjacent(v[own], id, stop, way, &hits[own])
                                 : litryn_native_edit_move(v[own], id, stop,
                                                           way == 2 ? LITRYN_NATIVE_EDIT_LEFT
                                                                    : LITRYN_NATIVE_EDIT_RIGHT,
                                                           0, &hits[own])) == LITRYN_OK);
            }
            CHECK(hits[0].outcome == hits[1].outcome && hits[0].stop.id == hits[1].stop.id &&
                  hits[0].stop.logical == hits[1].stop.logical && hits[0].stop.x == hits[1].stop.x);
        }
        litryn_native_edit_destroy(v[0]);
        litryn_native_edit_destroy(v[1]);
        for (size_t fault = 0; fault < 3; ++fault)
        {
            litryn_native_edit_cell bad[3] = {cells[0], cells[1], cells[2]};
            bad[1].cluster = fault == 2;
            bad[2].cluster = 0;
            bad[rtl ? 0 : 2].start += !fault;
            for (size_t i = 0; i < 3; ++i)
            {
                bad[i].rtl = fault == 1 ? !rtl : rtl;
            }
            const litryn_native_edit_descriptors d = {id,    1,     1,    1,    3,    bad, 3,
                                                      &page, false, NULL, NULL, NULL, NULL};
            litryn_native_edit *none = NULL;
            CHECK(litryn_native_edit_create(a, &d, limits, &none) != LITRYN_OK && !none);
        }
    }
    CHECK(!allocations.live_count);
    puts("PASS a cluster of several letters: each has its stops, keys and points as with a cluster "
         "of its own; a gap, a wrong order or a cluster met again is refused");
    return 0;
}

/* A moved line's cells as a range of another index's segment (litryn_native_edit_segment_range):
 * two ranges of one segment join into the range of both, and a line moved up onto a page of its
 * own whose line box is a column is assembled unread while the column holds its cells' height,
 * else read and refused. */
static int moved_ranges(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_page_box page;
    test_page_boxes(&page, 1);
    const litryn_line_box lines[2] = {{0, 0, 100, 20, 0, 0, 0}, {0, 20, 100, 40, 0, 1, 1}};
    litryn_native_edit_cell cells[4];
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_i64 top = i < 2 ? 0 : 20;
        cells[i] = (litryn_native_edit_cell){.target = i / 2,
                                             .page = 0,
                                             .line = (litryn_u32)(i / 2),
                                             .cluster = i,
                                             .start = 2 * i,
                                             .length = 2,
                                             .left = 10 * (litryn_i64)(i % 2),
                                             .top = top,
                                             .right = 10 * (litryn_i64)(i % 2) + 10,
                                             .bottom = top + 20,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                             .navigation_group = i / 2};
    }
    const litryn_native_edit_descriptors d = {id,    2,    1,     2,    4,    cells, 4,
                                              &page, true, lines, NULL, NULL, NULL};
    litryn_native_edit_limits bare = {10,    20,    20,    100000, 10000, 10000,
                                      10000, 10000, 10000, true,   true};
    litryn_native_edit *old = NULL;
    CHECK(litryn_native_edit_create(litryn_allocator_system(), &d, bare, &old) == LITRYN_OK);
    litryn_native_edit_segment g;
    CHECK(litryn_native_edit_segment_get(old, 0, &g) == LITRYN_OK && g.count == 4);
    litryn_native_edit_segment first = litryn_native_edit_segment_range(&g, 0, 2);
    const litryn_native_edit_segment second = litryn_native_edit_segment_range(&g, 2, 4);
    const litryn_native_edit_segment both = litryn_native_edit_segment_range(&g, 0, 4);
    CHECK(!litryn_native_edit_segment_join(&first, &first));
    CHECK(litryn_native_edit_segment_join(&first, &second) && first.count == 4 &&
          first.first == both.first);
    litryn_native_edit_extent room;
    const litryn_native_edit_extent *const e = litryn_native_edit_segment_extent(&both, &room);
    CHECK(e != &room && e->min_line == 0 && e->max_line == 1 && e->max_target == 1 &&
          e->last_cluster == 3 && e->top == 0 && e->bottom == 40);
    CHECK(litryn_native_edit_segment_extent(&second, &room) == &room && room.min_line == 1 &&
          room.max_line == 1 && room.min_target == 1 && room.first_cluster == 2 && room.top == 20 &&
          room.bottom == 40);
    for (unsigned fault = 0; fault < 2; ++fault)
    {
        /* The second line alone, moved up 20 onto line 0 of a page of one line: every number
         * less the first line's (unsigned), its positions by the offset. */
        litryn_native_edit_segment one = second;
        one.target -= 1;
        one.line -= 1;
        one.cluster -= 2;
        one.start -= 4;
        one.navigation_group -= 1;
        one.y = -20;
        const litryn_line_box column = {0, fault ? 5 : 0, 100, 100, 0, 0, 0};
        litryn_native_edit_descriptors moved = {id,    1,    1,       1,    2,    NULL, 2,
                                                &page, true, &column, NULL, NULL, NULL};
        const litryn_native_edit_part part = {one, old, 0};
        litryn_native_edit *u = NULL;
        const litryn_result made = litryn_native_edit_assemble_pages(
            litryn_allocator_system(), NULL, &moved, &part, 1, bare, &u);
        if (fault)
        {
            CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && !u);
            continue;
        }
        litryn_native_edit_view v;
        CHECK(made == LITRYN_OK && litryn_native_edit_get(u, &v) == LITRYN_OK && !v.checked_cells &&
              v.count == 2);
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_native_edit_cell c;
            CHECK(litryn_native_edit_read_cell(u, i, &c) == LITRYN_OK && c.target == 0 &&
                  c.line == 0 && c.cluster == i && c.start == 2 * i && c.top == 0 &&
                  c.bottom == 20 && c.left == cells[2 + i].left && c.navigation_group == 0);
        }
        litryn_native_edit_destroy(u);
    }
    litryn_native_edit_destroy(old);
    puts("PASS moved ranges: joined ranges are the range of both, a moved line's range assembled "
         "unread within its column, refused past it");
    return 0;
}

/* Lines of cells taken as parts of an index that keeps small ones together, each part moved from
 * where another index has it: the cells, their bends, stops and lines are those of an index made of
 * them whole, in few segments. */
static int parts_put_together(void)
{
    enum
    {
        LINES = 60,
        CELLS = 8 * LINES
    };

    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    static litryn_native_edit_cell cells[CELLS];
    static litryn_native_edit_cell was[CELLS];
    static litryn_native_edit_bend bends[CELLS];
    static litryn_native_edit_source sources[2 * CELLS];
    static litryn_native_edit_part parts[LINES];
    litryn_page_box page;
    test_page_boxes(&page, 1);
    const litryn_native_edit_limits bare = {1000,   2000,   2000,   1u << 22, 1u << 20, 1u << 20,
                                            100000, 100000, 100000, true,     true};
    uint32_t state = 7;
#define NEXT(n) (state = state * 1664525u + 1013904223u, (state >> 8) % (n))
    for (size_t round = 0; round < 40; ++round)
    {
        /* Line by line, some from right to left, some bent, some with a cell of another height. */
        size_t count = 0;
        size_t start = 10;
        for (size_t l = 0; l < LINES; ++l)
        {
            const size_t n = 1 + NEXT(8);
            const bool rtl = !NEXT(5);
            const bool bent = !NEXT(9);
            for (size_t i = 0; i < n; ++i, ++count)
            {
                const size_t at = start + 2 * (rtl ? n - 1 - i : i);
                const bool tall = !bent && !NEXT(11) && i;
                cells[count] = (litryn_native_edit_cell){.target = 3 + l / 7,
                                                         .line = (litryn_u32)l,
                                                         .cluster = count,
                                                         .start = at,
                                                         .length = 2,
                                                         .left = 10 * (litryn_i64)i,
                                                         .top = 20 * (litryn_i64)l - tall,
                                                         .right = 10 * (litryn_i64)i + 10,
                                                         .bottom = 20 * (litryn_i64)l + 20,
                                                         .rtl = rtl,
                                                         .bent = bent,
                                                         .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                         .navigation_group = 1 + l / 20};
                bends[count] = (litryn_native_edit_bend){.place = {(litryn_i64)count, 1}};
                sources[2 * count] = (litryn_native_edit_source){NEXT(6) ? 5 + at : SIZE_MAX,
                                                                 LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                sources[2 * count + 1] = (litryn_native_edit_source){
                    7 + at, NEXT(2) ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                    : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
            }
            start += 2 * n;
        }
        test_allocator_state t = {0};
        const litryn_allocator a = test_allocator_make(&t);
        litryn_native_edit_descriptors d = {.identity = id,
                                            .targets = 100,
                                            .pages = 1,
                                            .lines = LINES,
                                            .clusters = CELLS,
                                            .cells = cells,
                                            .count = count,
                                            .page_boxes = &page,
                                            .bends = bends,
                                            .sources = sources};
        litryn_native_edit *whole = NULL;
        CHECK(litryn_native_edit_create(a, &d, bare, &whole) == LITRYN_OK);
        /* The parts: runs of lines, each made where its numbers and place were others. */
        litryn_record_ids ids = {0};
        const litryn_record_store records = {a, &ids};
        size_t made = 0;
        for (size_t first = 0; first < count; ++made)
        {
            const size_t past = cells[first].line + 1 + NEXT(12);
            size_t end = first;
            while (end < count && cells[end].line < past)
            {
                was[end] = cells[end];
                was[end].target += 9 * made;
                was[end].line += (litryn_u32)(4 * made);
                was[end].cluster += 5 * made;
                was[end].start += 100 * made;
                was[end].navigation_group += made;
                ++end;
            }
            litryn_native_edit_segment *const g = &parts[made].segment;
            parts[made] = (litryn_native_edit_part){.from = SIZE_MAX};
            CHECK(litryn_native_edit_chunk_build(a, was + first, bends + first, sources + 2 * first,
                                                 end - first, g) == LITRYN_OK &&
                  litryn_native_edit_chunk_number(g->chunk, &ids, NULL, 0) == LITRYN_OK);
            g->first_cell = first;
            g->target -= 9 * made;
            g->line -= 4 * made;
            g->cluster -= 5 * made;
            g->start -= 100 * made;
            g->navigation_group -= made;
            first = end;
        }
        d.cells = NULL;
        d.bends = NULL;
        d.sources = NULL;
        litryn_native_edit *joined = NULL;
        const size_t before = t.attempts;
        CHECK(litryn_native_edit_assemble_pages(a, &records, &d, parts, made, bare, &joined) ==
              LITRYN_OK);
        size_t segments = 0;
        const litryn_native_edit_segment *const g = litryn_native_edit_segments(joined, &segments);
        CHECK(segments == 1 && g->count == count && g->chunk->line_count == LINES);
        const size_t taken = t.attempts - before;
        for (size_t fail = 1; round < 2 && fail <= taken; ++fail)
        {
            const size_t live = t.live_count;
            litryn_native_edit *none = NULL;
            t.fail_on_attempt = t.attempts + fail;
            CHECK(litryn_native_edit_assemble_pages(a, &records, &d, parts, made, bare, &none) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  !none && t.live_count == live);
        }
        t.fail_on_attempt = 0;
        size_t near = 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_native_edit_cell x;
            litryn_native_edit_cell y;
            CHECK(litryn_native_edit_read_cell(whole, i, &x) == LITRYN_OK &&
                  litryn_native_edit_read_cell(joined, i, &y) == LITRYN_OK);
            CHECK(x.target == y.target && x.line == y.line && x.cluster == y.cluster &&
                  x.start == y.start && x.length == y.length && x.left == y.left &&
                  x.right == y.right && x.top == y.top && x.bottom == y.bottom &&
                  x.navigation_group == y.navigation_group && x.rtl == y.rtl && x.bent == y.bent);
            litryn_native_edit_bend e;
            CHECK(!x.bent || (litryn_native_edit_bend_get(joined, i, &e) == LITRYN_OK &&
                              e.place[0] == (litryn_i64)i));
            for (unsigned right = 0; right < 2; ++right)
            {
                const litryn_native_edit_source at = litryn_native_edit_segment_source(g, i, right);
                CHECK(at.position == sources[2 * i + right].position &&
                      (at.position == SIZE_MAX || at.affinity == sources[2 * i + right].affinity));
            }
        }
        /* A line's measure, its name that of the part it came in, and the order by target. */
        size_t held = 0;
        const litryn_native_edit_segment *const w = litryn_native_edit_segments(whole, &held);
        CHECK(held == 1);
        for (size_t at = 0; at < count;)
        {
            litryn_native_edit_line_measure x;
            litryn_native_edit_line_measure y;
            CHECK(litryn_native_edit_segment_line_measure(w, at, &x) &&
                  litryn_native_edit_segment_line_measure(g, at, &y));
            CHECK(x.end == y.end && x.bends == y.bends && x.left == y.left && x.top == y.top &&
                  x.right == y.right && x.bottom == y.bottom && x.min_cluster == y.min_cluster &&
                  x.min_target == y.min_target && x.min_group == y.min_group &&
                  x.min_start == y.min_start && y.name);
            while (near + 1 < made && parts[near + 1].segment.first_cell <= at)
            {
                ++near;
            }
            litryn_native_edit_line_measure z;
            const litryn_native_edit_segment *const part = &parts[near].segment;
            CHECK(litryn_native_edit_segment_line_measure(part, at - part->first_cell, &z) &&
                  z.name == y.name);
            at = x.end;
        }
        const litryn_native_edit_extent *const p = &w->chunk->extent;
        const litryn_native_edit_extent *const q = &g->chunk->extent;
        CHECK(p->min_line == q->min_line && p->max_line == q->max_line &&
              p->min_target == q->min_target && p->max_target == q->max_target &&
              p->min_group == q->min_group && p->max_group == q->max_group &&
              p->min_start == q->min_start && p->max_start == q->max_start &&
              p->first_cluster == q->first_cluster && p->last_cluster == q->last_cluster &&
              p->words == q->words && p->bent == q->bent && p->top == q->top &&
              p->bottom == q->bottom && w->chunk->run_count == g->chunk->run_count &&
              w->chunk->own_count == g->chunk->own_count);
        for (size_t target = 0; target < 14; ++target)
        {
            size_t first[2];
            size_t n[2];
            litryn_native_edit_target_cells(whole, target, &first[0], &n[0]);
            litryn_native_edit_target_cells(joined, target, &first[1], &n[1]);
            CHECK(first[0] == first[1] && n[0] == n[1]);
            for (size_t i = first[0]; i < first[0] + n[0]; ++i)
            {
                CHECK(litryn_native_edit_target_cell(whole, i) ==
                      litryn_native_edit_target_cell(joined, i));
            }
        }
        for (size_t k = 0; k < made; ++k)
        {
            litryn_native_edit_chunk_release(parts[k].segment.chunk);
        }
        litryn_native_edit_destroy(joined);
        litryn_native_edit_destroy(whole);
        CHECK(!t.live_count && !t.metadata_error);
    }
#undef NEXT
    puts(
        "PASS small parts put together: cells, bends, sources, lines and order as of an index made "
        "whole, each line with its name");
    return 0;
}

/* The line of a gap and that of an empty paragraph's caret, moved up onto a page of one line: with
 * its box moved as far, or another that holds it and has the same sides, it is assembled unread,
 * with one of other sides read, and refused where the cell does not reach them. */
static int moved_places(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_page_box page;
    test_page_boxes(&page, 1);
    const litryn_line_box lines[3] = {
        {0, 0, 100, 20, 0, 0, 0}, {0, 20, 100, 40, 0, 1, 1}, {0, 40, 100, 60, 0, 2, 2}};
    litryn_native_edit_cell cells[3];
    for (size_t i = 0; i < 3; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = i,
                                             .line = (litryn_u32)i,
                                             .cluster = i ? SIZE_MAX : 0,
                                             .start = 2,
                                             .left = 0,
                                             .top = 20 * (litryn_i64)i,
                                             .right = 100,
                                             .bottom = 20 * (litryn_i64)i + 20,
                                             .kind = i == 1 ? LITRYN_NATIVE_EDIT_VACANT_GAP
                                                            : LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
    }
    cells[0].kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER;
    cells[0].start = 0;
    cells[0].length = 2;
    const litryn_native_edit_descriptors d = {.identity = id,
                                              .targets = 3,
                                              .pages = 1,
                                              .lines = 3,
                                              .clusters = 1,
                                              .cells = cells,
                                              .count = 3,
                                              .page_boxes = &page,
                                              .framed = true,
                                              .line_boxes = lines};
    const litryn_native_edit_limits bare = {10,    20,    20,    100000, 10000, 10000,
                                            10000, 10000, 10000, true,   true};
    litryn_native_edit *old = NULL;
    CHECK(litryn_native_edit_create(litryn_allocator_system(), &d, bare, &old) == LITRYN_OK);
    litryn_native_edit_segment g;
    CHECK(litryn_native_edit_segment_get(old, 0, &g) == LITRYN_OK && g.count == 3);
    for (size_t k = 1; k < 3; ++k)
    {
        litryn_native_edit_segment one = litryn_native_edit_segment_range(&g, k, k + 1);
        one.first_cell = 0;
        one.target -= k;
        one.line -= k;
        one.y = -20 * (litryn_i64)k;
        for (unsigned fault = 0; fault < 4; ++fault)
        {
            const litryn_line_box box = {.left = fault == 3 ? -10 : 0,
                                         .right = fault == 2 ? 90 : 100,
                                         .bottom = fault == 1 ? 30 : 20};
            const litryn_native_edit_descriptors moved = {.identity = id,
                                                          .targets = 1,
                                                          .pages = 1,
                                                          .lines = 1,
                                                          .clusters = 1,
                                                          .count = 1,
                                                          .page_boxes = &page,
                                                          .framed = true,
                                                          .line_boxes = &box};
            const litryn_native_edit_part part = {one, old, 0};
            litryn_native_edit *u = NULL;
            const litryn_result made = litryn_native_edit_assemble_pages(
                litryn_allocator_system(), NULL, &moved, &part, 1, bare, &u);
            CHECK(made == (fault == 2 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
            litryn_native_edit_view v;
            litryn_native_edit_cell c;
            CHECK(fault == 2 ||
                  (litryn_native_edit_get(u, &v) == LITRYN_OK && v.checked_cells == fault / 3 &&
                   v.blanks + v.gaps == 1 && litryn_native_edit_read_cell(u, 0, &c) == LITRYN_OK &&
                   !c.top && c.bottom == 20 && c.right == 100));
            litryn_native_edit_destroy(u);
        }
    }
    litryn_native_edit_destroy(old);
    puts("PASS a gap's line and an empty paragraph's, moved between the same sides, are assembled "
         "unread; one between others is read, and refused where it does not reach them");
    return 0;
}

/* A line written from right to left and one with a gap after its words are painted in another order
 * than the text's: a caret in them, and a range over both, is found by target all the same, in an
 * index made whole, in one put together of ranges of its lines, and never of a part of such a
 * line. */
static int lines_of_another_order(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_page_box page;
    test_page_boxes(&page, 1);
    const litryn_line_box lines[2] = {{0, 0, 100, 20, 0, 0, 0}, {0, 20, 100, 40, 0, 1, 1}};
    litryn_native_edit_cell cells[7];
    /* Four letters from the right, then three of another text round a gap at 20, itself last. */
    for (size_t i = 0; i < 7; ++i)
    {
        const bool second = i >= 4;
        const size_t k = second ? i - 4 : i;
        cells[i] = (litryn_native_edit_cell){.target = second ? 1 + 2 * k : 0,
                                             .line = second,
                                             .cluster = i,
                                             .start = second ? 8 + 2 * k : 6 - 2 * k,
                                             .length = 2,
                                             .left = 20 * (litryn_i64)k,
                                             .top = second ? 20 : 0,
                                             .right = 20 * (litryn_i64)k + 20,
                                             .bottom = second ? 40 : 20,
                                             .rtl = !second,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
    }
    cells[6].target = 2;
    cells[6].cluster = SIZE_MAX;
    cells[6].start = 10;
    cells[6].length = 0;
    cells[6].left = cells[6].right = 20;
    cells[6].kind = LITRYN_NATIVE_EDIT_VACANT_GAP;
    const litryn_native_edit_descriptors d = {.identity = id,
                                              .targets = 4,
                                              .pages = 1,
                                              .lines = 2,
                                              .clusters = 6,
                                              .cells = cells,
                                              .count = 7,
                                              .page_boxes = &page,
                                              .framed = true,
                                              .line_boxes = lines};
    const litryn_native_edit_limits bare = {10,    20,    20,    100000, 10000, 10000,
                                            10000, 10000, 10000, true,   true};
    litryn_native_edit *whole = NULL;
    CHECK(litryn_native_edit_create(litryn_allocator_system(), &d, bare, &whole) == LITRYN_OK);
    litryn_native_edit_segment g;
    CHECK(litryn_native_edit_segment_get(whole, 0, &g) == LITRYN_OK && g.count == 7 &&
          g.chunk->places);
    static const litryn_u32 places[7] = {3, 2, 1, 0, 4, 6, 5};
    CHECK(!memcmp(g.chunk->places, places, sizeof(places)));
    litryn_native_edit_part parts[2] = {{litryn_native_edit_segment_range(&g, 0, 4), whole, 0},
                                        {litryn_native_edit_segment_range(&g, 4, 7), whole, 0}};
    parts[1].segment.first_cell = 4;
    CHECK(litryn_native_edit_segment_holds(&parts[0].segment, 0, 0) &&
          !litryn_native_edit_segment_holds(&parts[0].segment, 1, 9) &&
          litryn_native_edit_segment_holds(&parts[1].segment, 2, 2) &&
          !litryn_native_edit_segment_holds(&parts[1].segment, 0, 0) &&
          !litryn_native_edit_segment_holds(&parts[1].segment, 6, 9));
    litryn_native_edit_descriptors again = d;
    again.cells = NULL;
    litryn_native_edit *cut = NULL;
    CHECK(litryn_native_edit_assemble_pages(litryn_allocator_system(), NULL, &again, parts, 2, bare,
                                            &cut) == LITRYN_OK);
    for (size_t k = 0; k < 2; ++k)
    {
        /* The caret before each cell's text. */
        const litryn_native_edit *const v = k ? cut : whole;
        for (size_t i = 0; i < 7; ++i)
        {
            const litryn_native_edit_cell *const c = &cells[i];
            litryn_native_edit_hit at;
            CHECK(litryn_native_edit_target_place(v, id, c->target, c->start, false, &at) ==
                      LITRYN_OK &&
                  at.outcome == LITRYN_NATIVE_EDIT_CARET && at.stop.target == c->target &&
                  at.stop.logical == c->start && at.stop.line == c->line &&
                  at.stop.x == (c->rtl ? c->right : c->left));
        }
    }
    litryn_native_edit_destroy(cut);
    parts[0].segment = litryn_native_edit_segment_range(&g, 0, 3);
    parts[1].segment = litryn_native_edit_segment_range(&g, 3, 7);
    parts[1].segment.first_cell = 3;
    cut = NULL;
    CHECK(litryn_native_edit_assemble_pages(litryn_allocator_system(), NULL, &again, parts, 2, bare,
                                            &cut) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !cut);
    litryn_native_edit_destroy(whole);
    puts("PASS lines painted in another order than the text's: read by target in an index made "
         "whole and in one put together of its lines; a part of such a line is refused");
    return 0;
}

/* Rows (litryn_page_rows) take a page's runs in page order: runs past their room, on an earlier
 * page or of a box without extent, and ends that leave a reading order taken twice or none, are
 * refused; a page of no line stands where the next one starts. */
static int rows_of_lines(void)
{
    const litryn_allocator a = litryn_allocator_system();
    /* A page of three runs (orders 3 and 4, then 0, then 1 in another frame), a page of no line,
     * one of one run, and a last one of none. */
    const litryn_line_box lines[5] = {{0, 0, 100, 20, 0, 3, 5},
                                      {0, 20, 100, 40, 0, 4, 5},
                                      {0, 40, 100, 60, 0, 0, 5},
                                      {0, 60, 100, 80, 0, 1, 6},
                                      {0, 0, 100, 20, 2, 2, 5}};
    litryn_page_rows *r = NULL;
    CHECK(litryn_page_rows_make(a, lines, 5, 4, &r) == LITRYN_OK);
    CHECK(r->page_count == 4 && r->line_count == 5 && r->run_count == 4 &&
          r->pages[0].run_count == 3 && r->pages[0].count == 4 && r->pages[1].count == 0 &&
          r->pages[1].first_line == 4 && r->pages[2].first_line == 4 &&
          r->pages[2].run_count == 1 && r->pages[3].first_line == 5 && !r->pages[3].run_count);
    CHECK(r->pages[0].runs == r->runs && r->pages[1].runs == r->runs + 3 &&
          r->pages[2].runs == r->runs + 3 && r->pages[3].runs == r->runs + 4);
    size_t hint = 0;
    for (size_t l = 0; l < 5; ++l)
    {
        CHECK(litryn_line_box_equal(litryn_page_rows_box(r, l, &hint, NULL), lines[l]) &&
              hint == lines[l].page);
    }
    /* The same boxes elsewhere, whatever orders and frames they are given. */
    const litryn_line_run *runs = r->runs;
    CHECK(litryn_page_line_boxes_runs(runs->chunk) == 3 && runs[3].chunk != runs->chunk);
    litryn_page_rows *other = NULL;
    CHECK(litryn_page_rows_create(a, 2, 2, &other) == LITRYN_OK &&
          litryn_page_rows_add(other, 1, &runs[1], 6, 2, 9) == LITRYN_OK &&
          litryn_page_rows_add(other, 1, &runs[0], 7, 0, 8) == LITRYN_OK);
    CHECK(litryn_page_rows_add(other, 1, &runs[2], 0, 3, 8) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_page_rows_end(other) == LITRYN_OK && other->line_count == 3 &&
          !other->pages[0].first_line && other->pages[0].runs == other->runs &&
          other->runs[0].text == 6 && other->runs[1].text == 7 && other->runs[0].order == 2 &&
          other->runs[0].frame == 9);
    CHECK(litryn_page_lines_same_boxes(&other->pages[1], 1, &r->pages[0], 0, 2) &&
          litryn_page_lines_same_boxes(&other->pages[1], 0, &r->pages[0], 2, 1) &&
          !litryn_page_lines_same_boxes(&other->pages[1], 0, &r->pages[0], 2, 2) &&
          !litryn_page_lines_same_boxes(&other->pages[1], 2, &r->pages[0], 1, 2));
    litryn_page_rows_drop(other);
    for (unsigned fault = 0; fault < 6; ++fault)
    {
        CHECK(litryn_page_rows_create(a, 3, 4, &other) == LITRYN_OK &&
              litryn_page_rows_add(other, 1, &runs[0], 0, fault == 4 ? 1 : 0, 0) == LITRYN_OK);
        const litryn_line_run none = {.chunk = runs->chunk, .boxes = runs->boxes};
        const litryn_result added =
            litryn_page_rows_add(other,
                                 fault == 0   ? 0
                                 : fault == 1 ? 3
                                              : 2,
                                 fault == 2 ? &none : &runs[1], 0, fault == 3 ? 1 : 2, 0);
        CHECK(added == (fault < 3 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
        CHECK(fault < 3 || litryn_page_rows_end(other) ==
                               (fault < 5 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
        litryn_page_rows_drop(other);
    }
    litryn_page_rows_drop(r);
    /* A box without extent, a page out of order or past them, an order taken twice. */
    for (unsigned fault = 0; fault < 4; ++fault)
    {
        litryn_line_box bad[5];
        memcpy(bad, lines, sizeof(bad));
        bad[fault == 1 ? 4 : 2].page = fault == 1 ? 4 : fault == 2 ? 1 : 0;
        bad[1].bottom = fault ? bad[1].bottom : bad[1].top;
        bad[3].order = fault == 3 ? 2 : 1;
        r = NULL;
        CHECK(litryn_page_rows_make(a, bad, 5, 4, &r) == LITRYN_ERROR_INVALID_ARGUMENT && !r);
    }
    /* A note's lines are a run of their own, though read right after the text's in one frame, and
     * the cells on them a chunk of their own. */
    const litryn_page_line_boxes *chunk = NULL;
    litryn_line_box *boxes = NULL;
    CHECK(litryn_page_line_boxes_create(a, 3, &chunk, &boxes) == LITRYN_OK);
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_i64 top = 20 * (litryn_i64)i;
        boxes[i] = (litryn_line_box){
            0, top, 100, top + 20, i ? LITRYN_PAGE_FLOW_NOTES : LITRYN_PAGE_FLOW_TEXT, i, 5};
    }
    CHECK(litryn_page_line_boxes_runs(chunk) == 2);
    CHECK(litryn_page_rows_create(a, 1, 2, &r) == LITRYN_OK);
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_line_run run = litryn_page_line_boxes_run(chunk, k);
        CHECK(run.count == k + 1 && run.flow == k &&
              litryn_page_rows_add(r, 0, &run, 0, k, 5) == LITRYN_OK && r->runs[k].flow == k);
    }
    CHECK(litryn_page_rows_end(r) == LITRYN_OK);
    static const litryn_native_edit_cell cells[4] = {
        {.line = 0}, {.line = 0}, {.line = 1}, {.line = 2}};
    CHECK(litryn_native_edit_chunk_end(r, cells, 0, 4) == 2 &&
          litryn_native_edit_chunk_end(r, cells, 2, 4) == 4 &&
          litryn_native_edit_chunk_end(NULL, cells, 0, 4) == 4);
    litryn_page_rows_drop(r);
    litryn_page_line_boxes_drop(chunk);
    puts("PASS rows of lines: runs in page order, each reading order once and each box with an "
         "extent, else refused; a page of no line stands where the next one starts; a note's lines "
         "are a run of their own");
    return 0;
}

/* Descriptors that give their lines as rows: the index holds them, neither copied nor compared,
 * answers as it does from the same boxes given one by one, and refuses lines given both ways and
 * rows of other pages or lines. */
static int given_rows(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_page_box pages[2];
    test_page_boxes(pages, 2);
    const litryn_line_box lines[3] = {
        {0, 0, 100, 20, 0, 0, 0}, {0, 20, 100, 40, 0, 1, 0}, {0, 0, 100, 20, 1, 2, 0}};
    litryn_native_edit_cell cells[3];
    for (size_t i = 0; i < 3; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = 0,
                                             .page = i < 2 ? 0 : 1,
                                             .line = (litryn_u32)i,
                                             .cluster = i,
                                             .start = i,
                                             .length = 1,
                                             .left = 0,
                                             .top = lines[i].top,
                                             .right = 10,
                                             .bottom = lines[i].bottom,
                                             .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                             .navigation_group = 0};
    }
    const litryn_allocator a = litryn_allocator_system();
    litryn_page_rows *rows = NULL;
    CHECK(litryn_page_rows_make(a, lines, 3, 2, &rows) == LITRYN_OK);
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    litryn_native_edit_descriptors flat = {.identity = id,
                                           .targets = 1,
                                           .pages = 2,
                                           .lines = 3,
                                           .clusters = 3,
                                           .cells = cells,
                                           .count = 3,
                                           .page_boxes = pages,
                                           .framed = true,
                                           .line_boxes = lines};
    litryn_native_edit_descriptors held = flat;
    held.line_boxes = NULL;
    held.rows = rows;
    litryn_native_edit *from_boxes = NULL;
    litryn_native_edit *from_rows = NULL;
    CHECK(litryn_native_edit_create(a, &flat, limits, &from_boxes) == LITRYN_OK);
    CHECK(litryn_native_edit_create(a, &held, limits, &from_rows) == LITRYN_OK);
    litryn_native_edit_view x;
    litryn_native_edit_view y;
    CHECK(litryn_native_edit_get(from_boxes, &x) == LITRYN_OK &&
          litryn_native_edit_get(from_rows, &y) == LITRYN_OK);
    CHECK(y.rows == rows && rows->references == 2 && x.rows && x.rows != rows && !y.box_walks);
    for (size_t l = 0; l < 3; ++l)
    {
        size_t p = 0;
        size_t q = 0;
        litryn_line_box bx;
        litryn_line_box by;
        CHECK(litryn_native_edit_line_box(from_boxes, l, &p, &bx) == LITRYN_OK &&
              litryn_native_edit_line_box(from_rows, l, &q, &by) == LITRYN_OK &&
              litryn_line_box_equal(bx, by) && litryn_line_box_equal(by, lines[l]));
    }
    /* Clicks at each line of each page, on and beside the cells. */
    for (size_t page = 0; page < 2; ++page)
    {
        for (litryn_i64 y0 = 5; y0 < 40; y0 += 20)
        {
            for (litryn_i64 x0 = 1; x0 < 40; x0 += 13)
            {
                litryn_native_edit_hit hx;
                litryn_native_edit_hit hy;
                CHECK(litryn_native_edit_frame_point(from_boxes, id, 0, SIZE_MAX, page, x0, y0,
                                                     &hx) == LITRYN_OK &&
                      litryn_native_edit_frame_point(from_rows, id, 0, SIZE_MAX, page, x0, y0,
                                                     &hy) == LITRYN_OK &&
                      hx.outcome == hy.outcome && hx.stop.line == hy.stop.line &&
                      hx.stop.x == hy.stop.x && hx.stop.logical == hy.stop.logical);
            }
        }
    }
    litryn_native_edit_destroy(from_rows);
    litryn_native_edit_destroy(from_boxes);
    CHECK(rows->references == 1);
    /* Both ways at once; rows of one page more, or of one line fewer. */
    litryn_native_edit_descriptors both = held;
    both.line_boxes = lines;
    litryn_native_edit *refused = NULL;
    CHECK(litryn_native_edit_create(a, &both, limits, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused);
    for (unsigned fault = 0; fault < 2; ++fault)
    {
        litryn_page_rows *other = NULL;
        CHECK(litryn_page_rows_make(a, lines, fault ? 2 : 3, fault ? 2 : 3, &other) == LITRYN_OK);
        litryn_native_edit_descriptors misfit = held;
        misfit.rows = other;
        CHECK(litryn_native_edit_create(a, &misfit, limits, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused && other->references == 1);
        litryn_page_rows_drop(other);
    }
    litryn_page_rows_drop(rows);
    puts("PASS given rows: the index holds them uncopied and answers as from the same boxes; both "
         "ways, and rows of other pages or lines, refused");
    return 0;
}

/* A chunk keeps each line's top and bottom once, the first of its cells' there, and a cell whose
 * own differ apart: every cell, and every cell of a range of them, reads back the box it was
 * built from. */
static int chunk_bands(void)
{
    const litryn_native_edit_cell base = {
        .page = 3, .length = 1, .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER, .cluster = SIZE_MAX};
    litryn_native_edit_cell cells[6];
    /* Line 4: a taller cell between two of the line's band; line 5 holds none; line 6 starts with
     * its own band and then one apart; line 7 one cell. */
    const litryn_i64 box[6][5] = {{4, 0, 0, 10, 20},  {4, 10, -5, 20, 25}, {4, 20, 0, 30, 20},
                                  {6, 0, 40, 10, 60}, {6, 10, 40, 20, 61}, {7, 0, 70, 5, 90}};
    for (size_t i = 0; i < 6; ++i)
    {
        cells[i] = base;
        cells[i].line = (litryn_u32)box[i][0];
        cells[i].start = i;
        cells[i].left = box[i][1];
        cells[i].top = box[i][2];
        cells[i].right = box[i][3];
        cells[i].bottom = box[i][4];
    }
    litryn_native_edit_segment g;
    CHECK(litryn_native_edit_chunk_build(litryn_allocator_system(), cells, NULL, NULL, 6, &g) ==
          LITRYN_OK);
    CHECK(g.chunk->own_count == 2);
    for (size_t first = 0; first < 6; ++first)
    {
        const litryn_native_edit_segment r =
            first ? litryn_native_edit_segment_range(&g, first, 6) : g;
        CHECK(r.count == 6 - first);
        for (size_t i = 0; i < r.count; ++i)
        {
            const litryn_native_edit_cell c = litryn_native_edit_segment_cell(&r, i);
            const litryn_native_edit_cell *k = &cells[first + i];
            CHECK(c.line == k->line && c.left == k->left && c.top == k->top &&
                  c.right == k->right && c.bottom == k->bottom && c.start == k->start);
        }
    }
    litryn_native_edit_chunk_release(g.chunk);
    /* Refuse the relative line ordinal or the table size before allocating even
     * scratch. The largest fitting ordinal need not fit a 32-bit address space. */
    cells[0].line = 0;
    cells[1].line = UINT32_MAX;
    test_allocator_state limited = {.fail_on_attempt = 1};
    CHECK(litryn_native_edit_chunk_build(test_allocator_make(&limited), cells, NULL, NULL, 2, &g) ==
              LITRYN_ERROR_LIMIT &&
          !limited.attempts);
#if SIZE_MAX <= UINT32_MAX
    cells[1].line = UINT32_MAX - 1;
    CHECK(litryn_native_edit_chunk_build(test_allocator_make(&limited), cells, NULL, NULL, 2, &g) ==
              LITRYN_ERROR_LIMIT &&
          !limited.attempts);
#endif
    puts("PASS chunk bands: a line's top and bottom kept once, a cell's own apart, read back "
         "exactly from a chunk and its ranges");
    return 0;
}

/* A soft hyphen alone on its line has stops for its two source bytes, while the hyphen painted
 * there is generated. Its region has no target or contributors and must match its cell there. */
static int generated_hyphen_packet(void)
{
    const litryn_inspection_identity id = {9, 8, 7, 6, 5, 2};
    litryn_page_box pages[2];
    test_page_boxes(pages, 2);
    const litryn_inspection_limits il = {100, 100000, 10000, 100, 100, false, false, 0};
    const litryn_native_edit_limits el = {100, 1000, 1000, 1000000, 10000, 100000,
                                          100, 100,  100,  false,   false};
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    const litryn_native_edit_cell cell = {
        .length = 2, .right = 10, .bottom = 10, .paragraph_start = true};
    const litryn_native_edit_descriptors e = {id,    1,     2,    1,    1,    &cell, 1,
                                              pages, false, NULL, NULL, NULL, NULL};
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_edit_create(a, &e, el, &edit) == LITRYN_OK);
    const size_t contributor = 0;
    for (unsigned fault = 0; fault < 5; ++fault)
    {
        const litryn_inspection_region region = {.page = fault == 1 ? 1u : 0u,
                                                 .right = fault == 2 ? 11 : 10,
                                                 .bottom = 10,
                                                 .contributor_count = fault == 4 ? 1u : 0u,
                                                 .kind = LITRYN_INSPECTION_CELL,
                                                 .ordinary = true,
                                                 .layout_generated = true,
                                                 .edit_state = fault == 3
                                                                   ? LITRYN_INSPECTION_EDIT_READONLY
                                                                   : LITRYN_INSPECTION_EDIT_NONE};
        const litryn_inspection_descriptors d = {.identity = id,
                                                 .pages = 2,
                                                 .lines = 1,
                                                 .clusters = 1,
                                                 .component_count = region.contributor_count,
                                                 .regions = &region,
                                                 .region_count = 1,
                                                 .contributors = &contributor,
                                                 .contributor_count = region.contributor_count,
                                                 .edit_target_count = 1,
                                                 .page_boxes = pages};
        litryn_native_inspection *view = NULL;
        CHECK(litryn_native_inspection_create(a, &d, il, &view) == LITRYN_OK);
        litryn_vector packet = {0};
        CHECK(litryn_native_inspection_encode(a, view, edit, 100000, &packet) == LITRYN_OK);
        litryn_native_edit *decoded_edit = edit;
        litryn_native_inspection *decoded = view;
        const litryn_result r = litryn_native_inspection_decode(
            a, packet.data, packet.length, 100000, il, &decoded, &decoded_edit);
        if (fault)
        {
            CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && decoded == view && decoded_edit == edit);
        }
        else
        {
            CHECK(r == LITRYN_OK);
            litryn_native_edit_destroy(decoded_edit);
            litryn_native_inspection_destroy(decoded);
        }
        litryn_vector_destroy(&packet);
        litryn_native_inspection_destroy(view);
    }
    litryn_native_edit_destroy(edit);
    CHECK(!memory.live_count && !memory.metadata_error);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(generated_hyphen_packet() == 0);
    CHECK(broken_formula_stops() == 0);
    CHECK(joined_cells() == 0);
    CHECK(cluster_parts() == 0);
    CHECK(row_queries() == 0);
    CHECK(line_edges() == 0);
    CHECK(hardline_queries() == 0);
    CHECK(frame_queries(argc == 3 && !strcmp(argv[1], "--frame-packet") ? argv[2] : NULL) == 0);
    CHECK(coinciding_frames() == 0);
    CHECK(word_oracle(argc == 4 && !strcmp(argv[1], "--word") ? argv[2] : NULL,
                      argc == 4 && !strcmp(argv[1], "--word") ? argv[3] : NULL) == 0);
    CHECK(highlight_locality() == 0);
    CHECK(ranges_stand() == 0);
    CHECK(cross_range_oracle(argc == 4 && !strcmp(argv[1], "--cross-range") ? argv[2] : NULL,
                             argc == 4 && !strcmp(argv[1], "--cross-range") ? argv[3] : NULL) == 0);
    CHECK(gap_queries(argc == 3 && !strcmp(argv[1], "--gap-packet") ? argv[2] : NULL) == 0);
    CHECK(gaps_beside_texts() == 0);
    CHECK(blank_queries(argc == 3 && !strcmp(argv[1], "--blank-packet") ? argv[2] : NULL) == 0);
    CHECK(moved_ranges() == 0);
    CHECK(parts_put_together() == 0);
    CHECK(moved_places() == 0);
    CHECK(lines_of_another_order() == 0);
    CHECK(chunk_bands() == 0);
    CHECK(rows_of_lines() == 0);
    CHECK(given_rows() == 0);
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    const litryn_native_edit_cell cells[] = {{.target = 0,
                                              .page = 0,
                                              .line = 0,
                                              .cluster = 0,
                                              .start = 0,
                                              .length = 2,
                                              .left = -20,
                                              .top = -10,
                                              .right = 0,
                                              .bottom = 10,
                                              .rtl = false,
                                              .suppressed = false,
                                              .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                              .singleton_right = false,
                                              .navigation_group = 0,
                                              .logical_before_word = 0,
                                              .logical_after_word = 0},
                                             {.target = 0,
                                              .page = 0,
                                              .line = 0,
                                              .cluster = 1,
                                              .start = 4,
                                              .length = 2,
                                              .left = 0,
                                              .top = -10,
                                              .right = 20,
                                              .bottom = 10,
                                              .rtl = true,
                                              .suppressed = false,
                                              .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                              .singleton_right = false,
                                              .navigation_group = 0,
                                              .logical_before_word = 0,
                                              .logical_after_word = 0},
                                             {.target = 0,
                                              .page = 0,
                                              .line = 0,
                                              .cluster = 2,
                                              .start = 2,
                                              .length = 2,
                                              .left = 20,
                                              .top = -10,
                                              .right = 40,
                                              .bottom = 10,
                                              .rtl = true,
                                              .suppressed = false,
                                              .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                              .singleton_right = false,
                                              .navigation_group = 0,
                                              .logical_before_word = 0,
                                              .logical_after_word = 0},
                                             {.target = 0,
                                              .page = 1,
                                              .line = 1,
                                              .cluster = 3,
                                              .start = 6,
                                              .length = 2,
                                              .left = 0,
                                              .top = 0,
                                              .right = 20,
                                              .bottom = 20,
                                              .rtl = false,
                                              .suppressed = false,
                                              .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                              .singleton_right = false,
                                              .navigation_group = 0,
                                              .logical_before_word = 0,
                                              .logical_after_word = 0},
                                             {.target = 1,
                                              .page = 1,
                                              .line = 2,
                                              .cluster = 4,
                                              .start = 8,
                                              .length = 2,
                                              .left = 0,
                                              .top = 20,
                                              .right = 0,
                                              .bottom = 40,
                                              .rtl = false,
                                              .suppressed = false,
                                              .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                              .singleton_right = false,
                                              .navigation_group = 1,
                                              .logical_before_word = 0,
                                              .logical_after_word = 0}};
    litryn_page_box boxes_d[2];
    test_page_boxes(boxes_d, 2);
    const litryn_native_edit_descriptors d = {id,      2,     2,    3,    5,    cells, 5,
                                              boxes_d, false, NULL, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {10,    20,    20,    100000, 10000, 10000,
                                              10000, 10000, 10000, false,  false};
    test_allocator_state allocations = {0};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
          LITRYN_OK);
    {
        /* Without movement indexes: every locating answer is the same, movement refuses. */
        litryn_native_edit_limits located = limits;
        located.without_movement = true;
        test_allocator_state located_memory = {0};
        litryn_native_edit *u = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&located_memory), &d, located, &u) ==
              LITRYN_OK);
        for (size_t i = 1; i <= located_memory.attempts; ++i)
        {
            test_allocator_state fail = {.fail_on_attempt = i};
            litryn_native_edit *candidate = u;
            CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, located, &candidate) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate == u && !fail.live_count);
        }
        CHECK(litryn_native_edit_storage(u) < litryn_native_edit_storage(v) &&
              !litryn_native_edit_navigation_storage(u) && !litryn_native_edit_word_storage(u) &&
              litryn_native_edit_navigation_storage(v));
        for (size_t page = 0; page < 2; ++page)
            for (litryn_i64 y = -12; y < 42; ++y)
                for (litryn_i64 x = -22; x < 42; ++x)
                {
                    const size_t target = page == 1 && y >= 20 ? 1 : 0;
                    litryn_native_edit_hit a = {0}, b = {0};
                    CHECK(litryn_native_edit_frame_point(v, id, target, SIZE_MAX, page, x, y, &a) ==
                              LITRYN_OK &&
                          litryn_native_edit_frame_point(u, id, target, SIZE_MAX, page, x, y, &b) ==
                              LITRYN_OK &&
                          a.outcome == b.outcome && a.stop.id == b.stop.id);
                }
        for (size_t stop = 0; stop < 10; ++stop)
        {
            litryn_native_edit_stop a, b;
            CHECK(litryn_native_edit_stop_get(v, id, stop, &a) ==
                  litryn_native_edit_stop_get(u, id, stop, &b));
            for (unsigned next = 0; next < 2; ++next)
            {
                litryn_native_edit_hit x = {0}, y = {0};
                CHECK(litryn_native_edit_adjacent(v, id, stop, next, &x) ==
                          litryn_native_edit_adjacent(u, id, stop, next, &y) &&
                      x.outcome == y.outcome && x.stop.id == y.stop.id);
            }
            for (size_t end = 0; end < 10; ++end)
            {
                CHECK(test_highlights_equal(v, u, id, stop, end));
            }
        }
        litryn_native_edit_hit refused = {0};
        CHECK(litryn_native_edit_move(u, id, 1, LITRYN_NATIVE_EDIT_RIGHT, 0, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_native_edit_word_move(u, id, 1, LITRYN_NATIVE_EDIT_WORD_FORWARD, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_native_edit_move(v, id, 1, LITRYN_NATIVE_EDIT_RIGHT, 0, &refused) ==
              LITRYN_OK);
        litryn_native_edit_destroy(u);
        CHECK(!located_memory.live_count);
    }
    size_t ordered_storage[2];
    for (unsigned sorted = 0; sorted < 2; ++sorted)
    {
        /* Without movement and points, stops, adjacency and ranges (across targets too) answer as
         * the full index does. Cells that stand in both orders already (the second pass: the same
         * cells sorted) store none; cells that do not (the first) store theirs. */
        litryn_native_edit_cell in_order[5] = {cells[0], cells[2], cells[1], cells[3], cells[4]};
        for (size_t i = 0; i < 5; ++i)
        {
            in_order[i].cluster = i; /* Clusters stay in cell order. */
        }
        litryn_native_edit_descriptors e = d;
        if (sorted)
        {
            e.cells = in_order;
        }
        litryn_native_edit *full = NULL;
        CHECK(litryn_native_edit_create(litryn_allocator_system(), &e, limits, &full) == LITRYN_OK);
        litryn_native_edit_limits bare = limits;
        bare.without_movement = bare.without_points = true;
        test_allocator_state t = {0};
        litryn_native_edit *u = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&t), &e, bare, &u) == LITRYN_OK);
        {
            litryn_native_edit_limits kept = limits;
            kept.without_points = true;
            litryn_native_edit *w = NULL;
            CHECK(litryn_native_edit_create(litryn_allocator_system(), &e, kept, &w) == LITRYN_OK);
            ordered_storage[sorted] = litryn_native_edit_storage(w) -
                                      litryn_native_edit_navigation_storage(w) -
                                      litryn_native_edit_word_storage(w);
            CHECK(litryn_native_edit_storage(u) == ordered_storage[sorted]);
            litryn_native_edit_destroy(w);
        }
        for (size_t i = 1; i <= t.attempts; ++i)
        {
            test_allocator_state fail = {.fail_on_attempt = i};
            litryn_native_edit *candidate = u;
            CHECK(litryn_native_edit_create(test_allocator_make(&fail), &e, bare, &candidate) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate == u && !fail.live_count);
        }
        for (size_t stop = 0; stop < 10; ++stop)
        {
            litryn_native_edit_stop sa, sb;
            CHECK(litryn_native_edit_stop_get(full, id, stop, &sa) ==
                  litryn_native_edit_stop_get(u, id, stop, &sb));
            for (unsigned next = 0; next < 2; ++next)
            {
                litryn_native_edit_hit x = {0}, y = {0};
                CHECK(litryn_native_edit_adjacent(full, id, stop, next, &x) ==
                          litryn_native_edit_adjacent(u, id, stop, next, &y) &&
                      x.outcome == y.outcome && x.stop.id == y.stop.id);
            }
            for (size_t end = 0; end < 10; ++end)
            {
                CHECK(test_highlights_equal(full, u, id, stop, end));
            }
        }
        litryn_native_edit_destroy(u);
        litryn_native_edit_destroy(full);
        CHECK(!t.live_count);
    }
    CHECK(ordered_storage[1] < ordered_storage[0]);
    for (unsigned sorted = 0; sorted < 8; ++sorted)
    {
        /* From page chunks alone (litryn_native_edit_assemble_pages): every page kept from an
         * index, the first made anew, and none kept; each answers as the full index does, its cells
         * in order or not, under every allocation failure. The cells of a page kept are not read,
         * whatever order they stand in, but of one whose page box is another now. */
        litryn_native_edit_cell in_order[5] = {cells[0], cells[2], cells[1], cells[3], cells[4]};
        for (size_t i = 0; i < 5; ++i)
        {
            in_order[i].cluster = i;
        }
        litryn_native_edit_descriptors e = d;
        if (sorted)
        {
            e.cells = in_order;
        }
        if (sorted == 4)
        {
            /* The body on each page precedes its notes in paint order.
             * The two bodies and two notes are one logical group with an
             * absent target between the body and note targets. */
            e.targets = 5;
            const size_t targets[] = {0, 0, 3, 1, 4};
            const size_t starts[] = {0, 2, 6, 4, 8};
            for (size_t i = 0; i < 5; ++i)
            {
                in_order[i].target = targets[i];
                in_order[i].start = starts[i];
                in_order[i].navigation_group = 0;
            }
        }
        else if (sorted == 5)
        {
            /* An empty line between two others, whose target comes after all of the text's. */
            e.targets = 3;
            e.lines = 5;
            in_order[1] = (litryn_native_edit_cell){.kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                                    .target = 2,
                                                    .cluster = SIZE_MAX,
                                                    .start = 3,
                                                    .top = 10,
                                                    .right = boxes_d[0].body_right,
                                                    .bottom = 20};
            for (size_t i = 0; i < 5; ++i)
            {
                in_order[i].line = (litryn_u32)i;
            }
        }
        else if (sorted == 6)
        {
            /* A formula broken over the pages: its piece on the first, painted before its own cell
             * on the second, stands behind that by target. */
            in_order[2] = (litryn_native_edit_cell){.kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                    .cluster = 2,
                                                    .start = in_order[3].start,
                                                    .length = in_order[3].length,
                                                    .left = 40,
                                                    .top = in_order[1].top,
                                                    .right = 60,
                                                    .bottom = in_order[1].bottom,
                                                    .continuation = true};
        }
        else if (sorted == 2 || sorted == 3)
        {
            /* The first page's story follows the second's two targets, with
             * one empty target between, in both orders or by target alone. */
            e.targets = 4;
            for (size_t i = 0; i < 3; ++i)
            {
                in_order[i].target = 3;
                in_order[i].navigation_group = sorted == 2 ? 2 : 0;
            }
        }
        litryn_native_edit_limits bare = limits;
        bare.without_movement = bare.without_points = true;
        litryn_native_edit *full = NULL;
        litryn_native_edit *base = NULL;
        CHECK(litryn_native_edit_create(litryn_allocator_system(), &e, bare, &base) == LITRYN_OK);
        litryn_page_box other[2] = {boxes_d[0], boxes_d[1]};
        other[0].overfull = true;
        e.page_boxes = sorted == 7 ? other : boxes_d;
        CHECK(litryn_native_edit_create(litryn_allocator_system(), &e, limits, &full) == LITRYN_OK);
        litryn_native_edit_view bv;
        CHECK(litryn_native_edit_get(base, &bv) == LITRYN_OK && bv.segment_count == 2);
        litryn_native_edit_segment segs[2];
        CHECK(litryn_native_edit_segment_get(base, 0, &segs[0]) == LITRYN_OK &&
              litryn_native_edit_segment_get(base, 1, &segs[1]) == LITRYN_OK);
        litryn_native_edit_descriptors bare_d = e;
        bare_d.cells = NULL;
        for (size_t f = 0; f < 3; ++f)
        {
            test_allocator_state t = {0};
            litryn_native_edit *u = NULL;
            /* Both kept, the second alone, none. */
            const litryn_native_edit_part parts[2] = {{segs[0], f ? NULL : base, 0},
                                                      {segs[1], f == 2 ? NULL : base, 1}};
            CHECK(litryn_native_edit_assemble_pages(test_allocator_make(&t), NULL, &bare_d, parts,
                                                    2, bare, &u) == LITRYN_OK);
            litryn_native_edit_view view;
            CHECK(litryn_native_edit_get(u, &view) == LITRYN_OK);
            CHECK(view.checked_cells == (f == 2 ? 5u : f == 1 || sorted == 7 ? 3u : 0u));
            for (size_t i = 1; i <= t.attempts; ++i)
            {
                test_allocator_state fail = {.fail_on_attempt = i};
                litryn_native_edit *candidate = u;
                CHECK(litryn_native_edit_assemble_pages(test_allocator_make(&fail), NULL, &bare_d,
                                                        parts, 2, bare,
                                                        &candidate) == LITRYN_ERROR_OUT_OF_MEMORY &&
                      candidate == u && !fail.live_count);
            }
            for (size_t i = 0; i < 5; ++i)
            {
                litryn_native_edit_cell x, y;
                CHECK(litryn_native_edit_read_cell(full, i, &x) == LITRYN_OK &&
                      litryn_native_edit_read_cell(u, i, &y) == LITRYN_OK && x.target == y.target &&
                      x.start == y.start && x.page == y.page && x.line == y.line &&
                      x.cluster == y.cluster && x.left == y.left);
            }
            for (size_t stop = 0; stop < 10; ++stop)
            {
                litryn_native_edit_stop sa, sb;
                CHECK(litryn_native_edit_stop_get(full, id, stop, &sa) ==
                      litryn_native_edit_stop_get(u, id, stop, &sb));
                for (unsigned next = 0; next < 2; ++next)
                {
                    litryn_native_edit_hit x = {0}, y = {0};
                    CHECK(litryn_native_edit_adjacent(full, id, stop, next, &x) ==
                              litryn_native_edit_adjacent(u, id, stop, next, &y) &&
                          x.outcome == y.outcome && x.stop.id == y.stop.id);
                }
                for (size_t end = 0; end < 10; ++end)
                {
                    CHECK(litryn_native_edit_same_text(full, stop, end) ==
                          litryn_native_edit_same_text(u, stop, end));
                    CHECK(test_highlights_equal(full, u, id, stop, end));
                }
            }
            /* Prepared, its points, moves and word moves are the full index's: they are sized by
             * its cells and word edges, which assembly counts. */
            CHECK(litryn_native_edit_prepare(u, true, true) == LITRYN_OK);
            CHECK(!prepared_answers(full, u, id));
            litryn_native_edit_destroy(u);
            CHECK(!t.live_count);
        }
        litryn_native_edit_destroy(base);
        litryn_native_edit_destroy(full);
    }
    {
        /* Without the bounding tree: ranges, adjacency and stops answer the same, points refuse
         * and the tree's storage is gone. */
        litryn_native_edit_limits pointless = limits;
        pointless.without_points = true;
        test_allocator_state t = {0};
        litryn_native_edit *u = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&t), &d, pointless, &u) == LITRYN_OK);
        for (size_t i = 1; i <= t.attempts; ++i)
        {
            test_allocator_state fail = {.fail_on_attempt = i};
            litryn_native_edit *candidate = u;
            CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, pointless,
                                            &candidate) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate == u && !fail.live_count);
        }
        CHECK(litryn_native_edit_storage(u) < litryn_native_edit_storage(v));
        litryn_native_edit_hit refused = {0};
        CHECK(litryn_native_edit_frame_point(u, id, 0, SIZE_MAX, 0, 0, 0, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_native_edit_frame_point(u, id, 0, SIZE_MAX, 0, 0, 0, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t stop = 0; stop < 10; ++stop)
        {
            litryn_native_edit_stop a, b;
            CHECK(litryn_native_edit_stop_get(v, id, stop, &a) ==
                  litryn_native_edit_stop_get(u, id, stop, &b));
            for (unsigned next = 0; next < 2; ++next)
            {
                litryn_native_edit_hit x = {0}, y = {0};
                CHECK(litryn_native_edit_adjacent(v, id, stop, next, &x) ==
                          litryn_native_edit_adjacent(u, id, stop, next, &y) &&
                      x.outcome == y.outcome && x.stop.id == y.stop.id);
            }
            for (size_t end = 0; end < 10; ++end)
            {
                CHECK(test_highlights_equal(v, u, id, stop, end));
            }
        }
        litryn_native_edit_destroy(u);
        CHECK(!t.live_count);
    }
    for (size_t page = 0; page < 2; ++page)
        for (litryn_i64 y = -12; y < 42; ++y)
            for (litryn_i64 x = -22; x < 42; ++x)
            {
                size_t target = page == 1 && y >= 20 ? 1 : 0;
                litryn_native_edit_hit h;
                CHECK(litryn_native_edit_frame_point(v, id, target, SIZE_MAX, page, x, y, &h) ==
                      LITRYN_OK);
                litryn_native_edit_outcome expected = LITRYN_NATIVE_EDIT_NONE;
                size_t stop = 0;
                for (size_t i = 0; i < 5; ++i)
                {
                    const litryn_native_edit_cell *c = &cells[i];
                    if (c->page != page || c->target != target || y < c->top || y >= c->bottom ||
                        x < c->left || x > c->right || (x == c->right && c->right != c->left))
                        continue;
                    litryn_i64 dl = x - c->left;
                    litryn_i64 dr = c->right - x;
                    if (dl == dr)
                        expected = LITRYN_NATIVE_EDIT_AMBIGUOUS;
                    else
                    {
                        expected = LITRYN_NATIVE_EDIT_CARET;
                        stop = 2 * i + (dl > dr ? 1u : 0u);
                    }
                }
                CHECK(h.outcome == expected);
                if (expected == LITRYN_NATIVE_EDIT_CARET)
                    CHECK(h.stop.id == stop);
            }
    litryn_native_edit_stop stop;
    CHECK(litryn_native_edit_stop_get(v, id, 2, &stop) == LITRYN_OK && stop.logical == 6 &&
          stop.after);
    CHECK(litryn_native_edit_stop_get(v, id, 3, &stop) == LITRYN_OK && stop.logical == 4 &&
          !stop.after);
    CHECK(litryn_native_edit_stop_get(v, id, 6, &stop) == LITRYN_OK && stop.logical == 6 &&
          !stop.after && stop.page == 1);
    litryn_native_edit_view shape;
    CHECK(litryn_native_edit_get(v, &shape) == LITRYN_OK &&
          every_place(v, id, shape.targets, 24) == 0);
    size_t work = 99;
    CHECK(test_highlight_is(v, id, 0, 7, (const size_t[]){0, 1, 2, 3}, 4) &&
          test_highlight_is(v, id, 7, 0, (const size_t[]){0, 1, 2, 3}, 4));
    CHECK(litryn_native_edit_range_stands(v, id, 0, 8, &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          work == 99);
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_adjacent(v, id, 1, true, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 4);
    CHECK(litryn_native_edit_adjacent(v, id, 6, false, &h) == LITRYN_OK && h.stop.logical == 4);
    litryn_inspection_identity wrong = id;
    wrong.frame++;
    CHECK(litryn_native_edit_stop_get(v, wrong, 0, &stop) == LITRYN_ERROR_INVALID_ARGUMENT);
    size_t attempts = allocations.attempts;
    for (size_t i = 1; i <= attempts; ++i)
    {
        test_allocator_state fail = {.fail_on_attempt = i};
        litryn_native_edit *candidate = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == v && !fail.live_count);
        fail.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, limits, &candidate) ==
              LITRYN_OK);
        CHECK(litryn_native_edit_stop_get(candidate, id, 2, &stop) == LITRYN_OK &&
              stop.logical == 6);
        litryn_native_edit_destroy(candidate);
        CHECK(!fail.live_count && !fail.metadata_error);
    }
    /* Independent overlap, suppressed wrap gap and per-axis limit witnesses. */
    litryn_native_edit_cell overlap[] = {{.target = 0,
                                          .page = 0,
                                          .line = 0,
                                          .cluster = 0,
                                          .start = 0,
                                          .length = 1,
                                          .left = -10,
                                          .top = 0,
                                          .right = 10,
                                          .bottom = 10,
                                          .rtl = false,
                                          .suppressed = false,
                                          .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                          .singleton_right = false,
                                          .navigation_group = 0,
                                          .logical_before_word = 0,
                                          .logical_after_word = 0},
                                         {.target = 0,
                                          .page = 0,
                                          .line = 0,
                                          .cluster = 1,
                                          .start = 1,
                                          .length = 1,
                                          .left = -5,
                                          .top = 0,
                                          .right = 15,
                                          .bottom = 10,
                                          .rtl = true,
                                          .suppressed = false,
                                          .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                          .singleton_right = false,
                                          .navigation_group = 0,
                                          .logical_before_word = 0,
                                          .logical_after_word = 0},
                                         {.target = 0,
                                          .page = 0,
                                          .line = 0,
                                          .cluster = 2,
                                          .start = 2,
                                          .length = 1,
                                          .left = 15,
                                          .top = 0,
                                          .right = 15,
                                          .bottom = 10,
                                          .rtl = false,
                                          .suppressed = true,
                                          .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                          .singleton_right = false,
                                          .navigation_group = 0,
                                          .logical_before_word = 0,
                                          .logical_after_word = 0},
                                         {.target = 0,
                                          .page = 1,
                                          .line = 1,
                                          .cluster = 3,
                                          .start = 3,
                                          .length = 1,
                                          .left = -10,
                                          .top = 0,
                                          .right = 0,
                                          .bottom = 10,
                                          .rtl = false,
                                          .suppressed = false,
                                          .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                          .singleton_right = false,
                                          .navigation_group = 0,
                                          .logical_before_word = 0,
                                          .logical_after_word = 0}};
    litryn_page_box boxes_od[2];
    test_page_boxes(boxes_od, 2);
    litryn_native_edit_descriptors od = {id,       1,     2,    2,    4,    overlap, 4,
                                         boxes_od, false, NULL, NULL, NULL, NULL};
    litryn_native_edit *ov = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &od, limits, &ov) ==
          LITRYN_OK);
    CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, 0, -4, 5, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_AMBIGUOUS);
    CHECK(litryn_native_edit_stop_get(ov, id, 4, &stop) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(test_highlight_is(ov, id, 0, 7, (const size_t[]){0, 1, 3}, 3));
    CHECK(litryn_native_edit_adjacent(ov, id, 2, true, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 3 &&
          h.stop.id == 6); /* skip suppressed source group to an actual edge */
    litryn_native_edit_destroy(ov);
    litryn_native_edit_cell extreme = {.target = 0,
                                       .page = 0,
                                       .line = 0,
                                       .cluster = 0,
                                       .start = 0,
                                       .length = 1,
                                       .left = INT64_MIN,
                                       .top = INT64_MIN,
                                       .right = INT64_MAX,
                                       .bottom = INT64_MAX,
                                       .rtl = false,
                                       .suppressed = false,
                                       .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                       .singleton_right = false,
                                       .navigation_group = 0,
                                       .logical_before_word = 0,
                                       .logical_after_word = 0};
    litryn_page_box boxes_ed[1];
    test_page_boxes(boxes_ed, 1);
    litryn_native_edit_descriptors ed = {id,       1,     1,    1,    1,    &extreme, 1,
                                         boxes_ed, false, NULL, NULL, NULL, NULL};
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &ed, limits, &ov) ==
          LITRYN_OK);
    CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, 0, -1, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 0);
    CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, 0, 0, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 1);
    CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, 0, INT64_MAX, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_NONE);
    litryn_native_edit_destroy(ov);
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_native_edit_limits tight = limits;
            if (axis == 0)
                tight.targets = 1 + delta;
            if (axis == 1)
                tight.stops = 9 + delta;
            if (axis == 2)
                tight.records = 4 + delta;
            ov = v;
            litryn_result r =
                litryn_native_edit_create(test_allocator_make(&allocations), &d, tight, &ov);
            CHECK(r == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (delta)
                litryn_native_edit_destroy(ov);
            else
                CHECK(ov == v);
        }
    }
    size_t storage = litryn_native_edit_storage(v);
    for (size_t delta = 0; delta < 3; ++delta)
    {
        litryn_native_edit_limits bytes = limits;
        bytes.storage_bytes = storage - 1 + delta;
        ov = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, bytes, &ov) ==
              (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
        if (delta)
            litryn_native_edit_destroy(ov);
        else
            CHECK(ov == v);
    }
    size_t construction = litryn_native_edit_construction(v);
    for (size_t delta = 0; delta < 3; ++delta)
    {
        litryn_native_edit_limits visits = limits;
        visits.construction_visits = construction - 1 + delta;
        ov = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, visits, &ov) ==
              (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
        if (delta)
            litryn_native_edit_destroy(ov);
        else
            CHECK(ov == v);
    }
    litryn_native_edit_limits tight = limits;
    tight.visits = 1;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, tight, &ov) ==
          LITRYN_OK);
    h.visits = 999;
    CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, 0, -15, 0, &h) ==
              LITRYN_ERROR_LIMIT &&
          h.visits == 999);
    litryn_native_edit_destroy(ov);
    for (size_t pages = 1; pages <= 1024; pages *= 32)
    {
        litryn_native_edit_cell *many = NULL;
        CHECK(litryn_allocate(test_allocator_make(&allocations), pages * sizeof(*many),
                              _Alignof(litryn_native_edit_cell), (void **)&many) == LITRYN_OK);
        for (size_t i = 0; i < pages; ++i)
        {
            many[i] = (litryn_native_edit_cell){.target = 0,
                                                .page = (litryn_u32)(i),
                                                .line = (litryn_u32)(i),
                                                .cluster = i,
                                                .start = i,
                                                .length = 1,
                                                .left = 0,
                                                .top = 0,
                                                .right = 10,
                                                .bottom = 10,
                                                .rtl = false,
                                                .suppressed = false,
                                                .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                .singleton_right = false,
                                                .navigation_group = 0,
                                                .logical_before_word = 0,
                                                .logical_after_word = 0};
        }
        litryn_page_box boxes_md[1024];
        test_page_boxes(boxes_md, pages);
        litryn_native_edit_descriptors md = {id,       1,     pages, pages, pages, many, pages,
                                             boxes_md, false, NULL,  NULL,  NULL,  NULL};
        litryn_native_edit_limits ml = {1,     2048,  1024,  1000000, 100000, 400000,
                                        10000, 10000, 10000, false,   false};
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &md, ml, &ov) ==
              LITRYN_OK);
        size_t before = allocations.attempts;
        /* At most a path down the point index, whose leaves hold 16 cells each (64 at 1024
         * pages), and the cells of one leaf. */
        CHECK(litryn_native_edit_frame_point(ov, id, 0, SIZE_MAX, pages - 1, 2, 2, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == (pages - 1) * 2 &&
              h.visits <= 29);
        CHECK(litryn_native_edit_range_stands(ov, id, (pages - 1) * 2, (pages - 1) * 2 + 1,
                                              &work) == LITRYN_OK &&
              work <= 12 && allocations.attempts == before);
        litryn_native_edit_hit movement;
        /* One cell a page: Right reaches its line's end and, with a page after it, reads one
         * record more to stand at that page's line start. */
        CHECK(litryn_native_edit_move(ov, id, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &movement) ==
                  LITRYN_OK &&
              movement.visits == (pages > 1 ? 3u : 2u) &&
              movement.stop.page == (pages > 1 ? 1u : 0u));
        CHECK(litryn_native_edit_move(ov, id, 0, LITRYN_NATIVE_EDIT_DOWN, 0, &movement) ==
                  LITRYN_OK &&
              movement.visits <= 6);
        CHECK(allocations.attempts == before);
        printf("navigation pages=%zu horizontal=2 vertical=%zu index bytes=%zu\n", pages,
               movement.visits, litryn_native_edit_navigation_storage(ov));
        printf("native edit locality pages=%zu point=%zu range=%zu query allocations=0\n", pages,
               h.visits, work);
        litryn_native_edit_destroy(ov);
        litryn_deallocate(test_allocator_make(&allocations), many, pages * sizeof(*many),
                          _Alignof(litryn_native_edit_cell));
    }
    {
        litryn_inspection_region regions[5];
        size_t contributors[5] = {0};
        for (size_t i = 0; i < 5; ++i)
        {
            const litryn_native_edit_cell *c = &cells[i];
            regions[i] = (litryn_inspection_region){.left = c->left,
                                                    .right = c->right,
                                                    .top = c->top,
                                                    .bottom = c->bottom,
                                                    .page = (litryn_u32)(c->page),
                                                    .line = (litryn_u32)(c->line),
                                                    .cluster = c->cluster,
                                                    .first_contributor = (litryn_u32)(i),
                                                    .contributor_count = 1,
                                                    .kind = LITRYN_INSPECTION_CELL,
                                                    .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                                    .edit_target = c->target};
            if (c->left == c->right)
            {
                regions[i].left--;
                regions[i].right++;
                regions[i].kind = LITRYN_INSPECTION_OUTLINE;
            }
        }
        litryn_inspection_descriptors description = {.identity = id,
                                                     .pages = 2,
                                                     .lines = 3,
                                                     .clusters = 5,
                                                     .component_count = 1,
                                                     .regions = regions,
                                                     .region_count = 5,
                                                     .contributors = contributors,
                                                     .contributor_count = 5,
                                                     .edit_target_count = 2,
                                                     .page_boxes = d.page_boxes};
        litryn_native_inspection *inspection = NULL;
        CHECK(litryn_native_inspection_create(
                  test_allocator_make(&allocations), &description,
                  (litryn_inspection_limits){100, 100000, 10000, 100, 100, false, false, 0},
                  &inspection) == LITRYN_OK);
        litryn_vector packet = {0};
        CHECK(litryn_native_inspection_encode(test_allocator_make(&allocations), inspection, v,
                                              100000, &packet) == LITRYN_OK);
        if (argc == 3 && !strcmp(argv[1], "--packet"))
        {
            FILE *file = fopen(argv[2], "wb");
            CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
                  fclose(file) == 0);
        }
        litryn_native_inspection *decoded = NULL;
        litryn_native_edit *decoded_edit = NULL;
        CHECK(litryn_native_inspection_decode(
                  test_allocator_make(&allocations), packet.data, packet.length, 100000,
                  (litryn_inspection_limits){100, 100000, 10000, 100, 100, false, false, 0},
                  &decoded, &decoded_edit) == LITRYN_OK);
        CHECK(test_highlight_is(decoded_edit, id, 0, 7, (const size_t[]){0, 1, 2, 3}, 4));
        size_t decode_sites = allocations.attempts;
        litryn_native_inspection *again = NULL;
        litryn_native_edit *again_edit = NULL;
        CHECK(litryn_native_inspection_decode(
                  test_allocator_make(&allocations), packet.data, packet.length, 100000,
                  (litryn_inspection_limits){100, 100000, 10000, 100, 100, false, false, 0}, &again,
                  &again_edit) == LITRYN_OK);
        decode_sites = allocations.attempts - decode_sites;
        litryn_native_edit_destroy(again_edit);
        litryn_native_inspection_destroy(again);
        for (size_t fail = 1; fail <= decode_sites; ++fail)
        {
            test_allocator_state fm = {.fail_on_attempt = fail};
            again = decoded;
            again_edit = decoded_edit;
            CHECK(litryn_native_inspection_decode(
                      test_allocator_make(&fm), packet.data, packet.length, 100000,
                      (litryn_inspection_limits){100, 100000, 10000, 100, 100, false, false, 0},
                      &again, &again_edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  again == decoded && again_edit == decoded_edit && !fm.live_count &&
                  !fm.metadata_error);
            fm.fail_on_attempt = 0;
            CHECK(litryn_native_inspection_decode(
                      test_allocator_make(&fm), packet.data, packet.length, 100000,
                      (litryn_inspection_limits){100, 100000, 10000, 100, 100, false, false, 0},
                      &again, &again_edit) == LITRYN_OK);
            CHECK(litryn_native_edit_stop_get(again_edit, id, 2, &stop) == LITRYN_OK &&
                  stop.logical == 6);
            litryn_native_edit_destroy(again_edit);
            litryn_native_inspection_destroy(again);
            CHECK(!fm.live_count && !fm.metadata_error);
        }
        litryn_native_edit_destroy(decoded_edit);
        litryn_native_inspection_destroy(decoded);
        litryn_vector_destroy(&packet);
        litryn_native_inspection_destroy(inspection);
    }
    CHECK(!deferred_index(test_allocator_make(&allocations), &d, limits, v, id));
    litryn_native_edit_destroy(v);
    CHECK(!allocations.live_count && !allocations.metadata_error);
    printf("native edit: 6912 exhaustive points; bidi/range/adjacency; %zu allocation sites\n",
           attempts);
    return 0;
}
