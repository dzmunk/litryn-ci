#include "native_edit.h"
#include "native_inspection_packet.h"
#include "test.h"
#include "test_page_boxes.h"
#undef CHECK
#include <inttypes.h>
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

/* Hand-authored final geometry: LTR, RTL, mixed, wrap/page continuation,
 * uneven columns, tied/overlapping and zero-width placements, adjacent target.
 * Expected answers below scan these records directly; no owner/index reads. */
static const litryn_native_edit_cell cells[] = {{.target = 0,
                                                 .page = 0,
                                                 .line = 0,
                                                 .cluster = 0,
                                                 .start = 0,
                                                 .length = 1,
                                                 .left = 10,
                                                 .top = 0,
                                                 .right = 30,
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
                                                 .left = 50,
                                                 .top = 0,
                                                 .right = 90,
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
                                                 .line = 1,
                                                 .cluster = 2,
                                                 .start = 2,
                                                 .length = 1,
                                                 .left = 5,
                                                 .top = 10,
                                                 .right = 28,
                                                 .bottom = 20,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 0,
                                                 .line = 1,
                                                 .cluster = 3,
                                                 .start = 3,
                                                 .length = 1,
                                                 .left = 80,
                                                 .top = 10,
                                                 .right = 90,
                                                 .bottom = 20,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 1,
                                                 .line = 2,
                                                 .cluster = 4,
                                                 .start = 4,
                                                 .length = 1,
                                                 .left = 12,
                                                 .top = 0,
                                                 .right = 45,
                                                 .bottom = 10,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 1,
                                                 .line = 2,
                                                 .cluster = 5,
                                                 .start = 5,
                                                 .length = 1,
                                                 .left = 70,
                                                 .top = 0,
                                                 .right = 90,
                                                 .bottom = 10,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 1,
                                                 .line = 3,
                                                 .cluster = 6,
                                                 .start = 8,
                                                 .length = 1,
                                                 .left = 0,
                                                 .top = 10,
                                                 .right = 10,
                                                 .bottom = 20,
                                                 .rtl = true,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 1,
                                                 .line = 3,
                                                 .cluster = 7,
                                                 .start = 7,
                                                 .length = 1,
                                                 .left = 10,
                                                 .top = 10,
                                                 .right = 20,
                                                 .bottom = 20,
                                                 .rtl = true,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 1,
                                                 .line = 3,
                                                 .cluster = 8,
                                                 .start = 6,
                                                 .length = 1,
                                                 .left = 20,
                                                 .top = 10,
                                                 .right = 30,
                                                 .bottom = 20,
                                                 .rtl = true,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 4,
                                                 .cluster = 9,
                                                 .start = 9,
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
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 4,
                                                 .cluster = 10,
                                                 .start = 11,
                                                 .length = 1,
                                                 .left = 10,
                                                 .top = 0,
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
                                                 .page = 2,
                                                 .line = 4,
                                                 .cluster = 11,
                                                 .start = 10,
                                                 .length = 1,
                                                 .left = 20,
                                                 .top = 0,
                                                 .right = 30,
                                                 .bottom = 10,
                                                 .rtl = true,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 4,
                                                 .cluster = 12,
                                                 .start = 12,
                                                 .length = 1,
                                                 .left = 30,
                                                 .top = 0,
                                                 .right = 40,
                                                 .bottom = 10,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 1,
                                                 .page = 2,
                                                 .line = 4,
                                                 .cluster = 13,
                                                 .start = 0,
                                                 .length = 1,
                                                 .left = 40,
                                                 .top = 0,
                                                 .right = 50,
                                                 .bottom = 10,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 5,
                                                 .cluster = 14,
                                                 .start = 13,
                                                 .length = 1,
                                                 .left = -10,
                                                 .top = 10,
                                                 .right = 10,
                                                 .bottom = 20,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 5,
                                                 .cluster = 15,
                                                 .start = 14,
                                                 .length = 1,
                                                 .left = 0,
                                                 .top = 10,
                                                 .right = 20,
                                                 .bottom = 20,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 5,
                                                 .cluster = 16,
                                                 .start = 15,
                                                 .length = 1,
                                                 .left = 20,
                                                 .top = 10,
                                                 .right = 20,
                                                 .bottom = 20,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 2,
                                                 .line = 6,
                                                 .cluster = 17,
                                                 .start = 16,
                                                 .length = 1,
                                                 .left = 0,
                                                 .top = 20,
                                                 .right = 0,
                                                 .bottom = 30,
                                                 .rtl = false,
                                                 .suppressed = true,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0},
                                                {.target = 0,
                                                 .page = 3,
                                                 .line = 7,
                                                 .cluster = 18,
                                                 .start = 17,
                                                 .length = 1,
                                                 .left = INT64_MIN,
                                                 .top = 0,
                                                 .right = INT64_MAX,
                                                 .bottom = 10,
                                                 .rtl = false,
                                                 .suppressed = false,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                                 .singleton_right = false,
                                                 .navigation_group = 0,
                                                 .logical_before_word = 0,
                                                 .logical_after_word = 0}};
static const litryn_inspection_identity identity = {1, 2, 3, 4, 5, 100};

static litryn_native_edit_stop edge(size_t id)
{
    const litryn_native_edit_cell *c = &cells[id / 2];
    bool after = (id % 2 != 0) != c->rtl;
    return (litryn_native_edit_stop){.target = c->target,
                                     .page = c->page,
                                     .line = c->line,
                                     .cluster = c->cluster,
                                     .logical = c->start + (after ? c->length : 0),
                                     .id = id,
                                     .x = id % 2 ? c->right : c->left,
                                     .top = c->top,
                                     .bottom = c->bottom,
                                     .after = after};
}

/* Rank by counting earlier placements. Deliberately quadratic oracle, no sort,
 * binary search, navigation map, source text, or native query helper. */
static size_t rank(litryn_native_edit_stop s)
{
    size_t result = 0;
    for (size_t i = 0; i < 2 * sizeof(cells) / sizeof(*cells); ++i)
    {
        if (cells[i / 2].suppressed)
            continue;
        litryn_native_edit_stop p = edge(i);
        if (p.target == s.target &&
            (p.line < s.line ||
             (p.line == s.line &&
              (p.x < s.x || (p.x == s.x && (p.cluster < s.cluster ||
                                            (p.cluster == s.cluster && i % 2 < s.id % 2)))))))
            ++result;
    }
    return result;
}

/* One logical boundary is one caret position; co-located pairs resolve to the
 * logical-end placement. Exhaustive rank scans, independent of the indexes. */
static bool at_rank(size_t target, size_t r, litryn_native_edit_stop *out)
{
    for (size_t i = 0; i < 2 * sizeof(cells) / sizeof(*cells); ++i)
    {
        if (cells[i / 2].suppressed)
            continue;
        litryn_native_edit_stop b = edge(i);
        if (b.target == target && rank(b) == r)
        {
            *out = b;
            return true;
        }
    }
    return false;
}

static bool one_boundary(litryn_native_edit_stop a, litryn_native_edit_stop b)
{
    return a.target == b.target && a.logical == b.logical && a.after != b.after;
}

static bool co_located_pair(litryn_native_edit_stop a, litryn_native_edit_stop b)
{
    return one_boundary(a, b) && a.line == b.line && a.x == b.x;
}

static litryn_native_edit_hit oracle(size_t id, unsigned direction, litryn_i64 x)
{
    litryn_native_edit_hit h = {0};
    litryn_native_edit_stop a = edge(id);
    size_t r = rank(a);
    if (direction < 2)
    {
        const bool next = direction == 1;
        litryn_native_edit_stop b;
        if ((!next && r == 0) || !at_rank(a.target, next ? r + 1 : r - 1, &b))
            return h;
        if (one_boundary(a, b))
        {
            r = next ? r + 1 : r - 1;
            if ((!next && r == 0) || !at_rank(a.target, next ? r + 1 : r - 1, &b))
                return h;
        }
        const size_t br = rank(b);
        litryn_native_edit_stop p;
        if (!b.after && (next || br != 0) && at_rank(a.target, next ? br + 1 : br - 1, &p) &&
            co_located_pair(b, p))
            b = p;
        /* Right onto a soft line end stands at the next line's start (downstream). */
        else if (next && b.after && at_rank(a.target, br + 1, &p) && one_boundary(b, p) &&
                 p.line != b.line)
            b = p;
        return (litryn_native_edit_hit){.outcome = LITRYN_NATIVE_EDIT_CARET, .stop = b};
    }
    size_t line = SIZE_MAX;
    for (size_t i = 0; i < sizeof(cells) / sizeof(*cells); ++i)
    {
        const litryn_native_edit_cell *c = &cells[i];
        if (c->suppressed || c->target != a.target)
            continue;
        if (direction == 2 && c->line < a.line && (line == SIZE_MAX || c->line > line))
            line = c->line;
        if (direction == 3 && c->line > a.line && (line == SIZE_MAX || c->line < line))
            line = c->line;
    }
    litryn_u64 best = UINT64_MAX;
    bool have = false;
    for (size_t i = 0; i < 2 * sizeof(cells) / sizeof(*cells); ++i)
    {
        if (cells[i / 2].suppressed)
            continue;
        litryn_native_edit_stop b = edge(i);
        if (b.target != a.target)
            continue;
        if (direction < 2)
        {
            size_t br = rank(b);
            if ((direction == 0 && br + 1 == r) || (direction == 1 && br == r + 1))
                h = (litryn_native_edit_hit){.outcome = LITRYN_NATIVE_EDIT_CARET, .stop = b};
        }
        else if (b.line == line)
        {
            litryn_u64 distance =
                b.x < x ? (litryn_u64)x - (litryn_u64)b.x : (litryn_u64)b.x - (litryn_u64)x;
            if (!have || distance < best)
            {
                have = true;
                best = distance;
                h.outcome = LITRYN_NATIVE_EDIT_CARET;
                h.stop = b;
            }
            else if (distance == best && co_located_pair(b, h.stop))
            {
                if (b.after)
                    h.stop = b;
            }
            else if (distance == best &&
                     (h.stop.logical != b.logical || h.stop.after != b.after || h.stop.x != b.x))
                h.outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
        }
    }
    if (h.outcome != LITRYN_NATIVE_EDIT_CARET)
        h.stop = (litryn_native_edit_stop){0};
    return h;
}

#include "test_blank_navigation.h"

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--blank-navigation"))
        return blank_navigation(argv[2], argv[3]);
    CHECK(blank_navigation(NULL, NULL) == 0);
    const size_t n = sizeof(cells) / sizeof(*cells);
    litryn_page_box boxes_d[4];
    test_page_boxes(boxes_d, 4);
    const litryn_native_edit_descriptors d = {identity, 2,       4,     8,    n,   cells,
                                              n,        boxes_d, false, NULL, NULL};
    const litryn_native_edit_limits limits = {2,      2 * n, n,     1000000, 100000, n,
                                              100000, 10000, 10000, 10000,   false,  false};
    test_allocator_state allocations = {0};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, limits, &v) ==
          LITRYN_OK);
    size_t sites = allocations.attempts;
    size_t moves = 0;
    const litryn_i64 columns[] = {
        INT64_MIN, INT64_MIN + 1, -20,      -1, 0, 5, 10, 12, 20, 28, 30, 45, 50, 70,
        80,        INT64_MAX - 1, INT64_MAX};
    FILE *output = NULL;
    if (argc == 3)
    {
        output = fopen(argv[2], "w");
        CHECK(output);
    }
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (cells[i / 2].suppressed)
            continue;
        for (unsigned direction = 0; direction < 4; ++direction)
            for (size_t j = 0; j < sizeof(columns) / sizeof(*columns); ++j)
            {
                litryn_native_edit_hit actual;
                /* Both targets share one group: the group oracle covers Text/Text
                 * crossing and adjacent-line vertical movement. Within a target the
                 * local horizontal oracle independently agrees. */
                litryn_native_edit_hit expected = blank_oracle(cells, n, i, direction, columns[j]);
                const litryn_native_edit_hit local = oracle(i, direction, columns[j]);
                CHECK(direction >= 2 || local.outcome != LITRYN_NATIVE_EDIT_CARET ||
                      (expected.outcome == LITRYN_NATIVE_EDIT_CARET &&
                       expected.stop.id == local.stop.id));
                CHECK(litryn_native_edit_move(v, identity, i,
                                              (litryn_native_edit_direction)direction, columns[j],
                                              &actual) == LITRYN_OK);
                CHECK(actual.outcome == expected.outcome && actual.stop.id == expected.stop.id);
                CHECK(actual.stop.target == expected.stop.target &&
                      actual.stop.page == expected.stop.page &&
                      actual.stop.line == expected.stop.line && actual.stop.x == expected.stop.x &&
                      actual.stop.logical == expected.stop.logical &&
                      actual.stop.after == expected.stop.after);
                if (output)
                    CHECK(fprintf(output,
                                  "%zu %u %" PRId64 " %u %zu %zu %zu %zu %" PRId64 " %zu %u %zu\n",
                                  i, direction, columns[j], (unsigned)actual.outcome,
                                  actual.stop.id, actual.stop.target, actual.stop.page,
                                  actual.stop.line, actual.stop.x, actual.stop.logical,
                                  actual.stop.after ? 1u : 0u, actual.visits) > 0);
                ++moves;
            }
    }
    if (output)
        CHECK(fclose(output) == 0);
    CHECK(allocations.attempts == sites);
    litryn_native_edit_hit h;
    litryn_native_edit_hit logical;
    CHECK(litryn_native_edit_move(v, identity, 13, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK);
    CHECK(litryn_native_edit_adjacent(v, identity, 13, true, &logical) == LITRYN_OK);
    /* Visual Right is not logical adjacency in mixed-direction text. */
    CHECK(h.stop.id == 16 && h.stop.logical == 7 && logical.stop.logical == 9);
    /* One press crosses one character: the co-located other affinity of the
     * current boundary is not a separate stop. */
    CHECK(litryn_native_edit_move(v, identity, 3, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.stop.id == 5 && h.stop.logical == edge(3).logical + 1 && h.stop.after);
    /* At a soft wrap (cell 1 ends line 0 where cell 2 starts line 1, one logical boundary):
     * Right onto it stands at the next line's start, where typing appears; Left from there onto
     * it stays there and the next Left leaves it; End gives the line end's place, Home the next
     * line's start. */
    CHECK(litryn_native_edit_move(v, identity, 2, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.stop.id == 4 && h.stop.line == 1 && h.stop.logical == 2);
    CHECK(litryn_native_edit_move(v, identity, 5, LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
          h.stop.id == 4);
    CHECK(litryn_native_edit_move(v, identity, 4, LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
          h.stop.id == 2);
    CHECK(litryn_native_edit_line_edge(v, identity, 2, true, &h) == LITRYN_OK && h.stop.id == 3 &&
          h.stop.line == 0);
    CHECK(litryn_native_edit_line_edge(v, identity, 5, false, &h) == LITRYN_OK && h.stop.id == 4);
    CHECK(litryn_native_edit_move(v, identity, 3, LITRYN_NATIVE_EDIT_DOWN, 54, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_AMBIGUOUS);
    CHECK(litryn_native_edit_move(v, identity, 2, LITRYN_NATIVE_EDIT_DOWN, 50, &h) == LITRYN_OK &&
          h.stop.x == 28);
    size_t middle = h.stop.id;
    CHECK(litryn_native_edit_move(v, identity, middle, LITRYN_NATIVE_EDIT_DOWN, 50, &h) ==
              LITRYN_OK &&
          h.stop.x == 45);
    CHECK(litryn_native_edit_move(v, identity, middle, LITRYN_NATIVE_EDIT_DOWN, 28, &h) ==
              LITRYN_OK &&
          h.stop.x == 12);
    /* The end of one Text continues into the next Text of the same group. */
    CHECK(litryn_native_edit_move(v, identity, 27, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.target != edge(27).target);
    /* No invisible cycles or invisible steps: every horizontal step increases
     * rank and reaches a different logical boundary or placement. */
    size_t cursor = 0;
    size_t steps = 0;
    while (true)
    {
        CHECK(litryn_native_edit_move(v, identity, cursor, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
              LITRYN_OK);
        if (h.outcome == LITRYN_NATIVE_EDIT_NONE)
            break;
        CHECK(h.outcome == LITRYN_NATIVE_EDIT_CARET &&
              (h.stop.target != edge(cursor).target ||
               (rank(h.stop) > rank(edge(cursor)) && !one_boundary(h.stop, edge(cursor)))) &&
              !(h.stop.logical == edge(cursor).logical && h.stop.x == edge(cursor).x &&
                h.stop.line == edge(cursor).line));
        cursor = h.stop.id;
        CHECK(++steps < 2 * n);
    }
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        test_allocator_state a = {.fail_on_attempt = fail};
        litryn_native_edit *candidate = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&a), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == v && !a.live_count && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&a), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!a.live_count && !a.metadata_error);
    }
    for (unsigned axis = 0; axis < 3; ++axis)
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_native_edit_limits l = limits;
            if (axis == 0)
                l.storage_bytes = litryn_native_edit_storage(v) - 1 + delta;
            if (axis == 1)
                l.construction_visits = litryn_native_edit_construction(v) - 1 + delta;
            if (axis == 2)
                l.stops = 2 * n - 1 + delta;
            litryn_native_edit *candidate = v;
            litryn_result r =
                litryn_native_edit_create(test_allocator_make(&allocations), &d, l, &candidate);
            CHECK(r == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (delta)
                litryn_native_edit_destroy(candidate);
            else
                CHECK(candidate == v);
        }
    for (unsigned direction = 0; direction < 4; ++direction)
    {
        CHECK(litryn_native_edit_move(v, identity, 5, (litryn_native_edit_direction)direction, 50,
                                      &h) == LITRYN_OK);
        size_t visits = h.visits;
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_native_edit_limits l = limits;
            l.visits = visits - 1 + delta;
            litryn_native_edit *candidate = NULL;
            CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &d, l, &candidate) ==
                  LITRYN_OK);
            litryn_native_edit_hit result = {.visits = 999};
            litryn_native_edit_hit before = result;
            CHECK(litryn_native_edit_move(candidate, identity, 5,
                                          (litryn_native_edit_direction)direction, 50,
                                          &result) == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (!delta)
                CHECK(!memcmp(&result, &before, sizeof(result)));
            litryn_native_edit_destroy(candidate);
        }
    }
    litryn_inspection_identity stale = identity;
    stale.frame++;
    h.visits = 999;
    CHECK(litryn_native_edit_move(v, stale, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          h.visits == 999);
    CHECK(litryn_native_edit_move(v, identity, 34, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          h.visits == 999);
    CHECK(litryn_native_edit_move(v, identity, 0, (litryn_native_edit_direction)99, 0, &h) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          h.visits == 999);
    /* Equivalent same-affinity duplicate cells cannot occur: logical intervals
     * must not overlap. Existing IDs therefore require no canonicalization. */
    litryn_native_edit_cell duplicate[2] = {cells[0], cells[0]};
    duplicate[1].cluster = 1;
    litryn_native_edit_descriptors dd = d;
    dd.cells = duplicate;
    dd.count = 2;
    litryn_native_edit *candidate = v;
    CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &dd, limits, &candidate) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          candidate == v);
    if (argc == 3)
    {
        litryn_inspection_region regions[sizeof(cells) / sizeof(*cells)];
        size_t contributors[sizeof(cells) / sizeof(*cells)] = {0};
        size_t count = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const litryn_native_edit_cell *c = &cells[i];
            if (c->suppressed)
                continue;
            regions[count] = (litryn_inspection_region){.left = c->left,
                                                        .top = c->top,
                                                        .right = c->right,
                                                        .bottom = c->bottom,
                                                        .page = (litryn_u32)(c->page),
                                                        .line = (litryn_u32)(c->line),
                                                        .cluster = c->cluster,
                                                        .first_contributor = (litryn_u32)(count),
                                                        .contributor_count = 1,
                                                        .kind = LITRYN_INSPECTION_CELL,
                                                        .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                                        .edit_target = c->target};
            if (c->left == c->right)
            {
                regions[count].left--;
                regions[count].right++;
                regions[count].kind = LITRYN_INSPECTION_OUTLINE;
            }
            ++count;
        }
        litryn_inspection_component component = {SIZE_MAX, 1};
        litryn_inspection_descriptors desc = {.identity = identity,
                                              .pages = 4,
                                              .lines = 8,
                                              .clusters = n,
                                              .components = &component,
                                              .component_count = 1,
                                              .regions = regions,
                                              .region_count = count,
                                              .contributors = contributors,
                                              .contributor_count = count,
                                              .edit_target_count = 2,
                                              .page_boxes = d.page_boxes};
        litryn_native_inspection *inspection = NULL;
        CHECK(
            litryn_native_inspection_create(
                test_allocator_make(&allocations), &desc,
                (litryn_inspection_limits){1000, 1000000, 10, 100000, 1000, 1000, false, false, 0},
                &inspection) == LITRYN_OK);
        litryn_vector packet = {0};
        CHECK(litryn_native_inspection_encode(test_allocator_make(&allocations), inspection, v,
                                              1000000, &packet) == LITRYN_OK);
        FILE *file = fopen(argv[1], "wb");
        CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
              fclose(file) == 0);
        litryn_vector_destroy(&packet);
        litryn_native_inspection_destroy(inspection);
    }
    for (size_t width = 1; width <= 32768; width *= 32)
    {
        litryn_native_edit_cell *many = NULL;
        CHECK(litryn_allocate(test_allocator_make(&allocations), 2 * width * sizeof(*many),
                              _Alignof(litryn_native_edit_cell), (void **)&many) == LITRYN_OK);
        for (size_t i = 0; i < 2 * width; ++i)
        {
            many[i] = (litryn_native_edit_cell){.target = 0,
                                                .page = (litryn_u32)(i / width),
                                                .line = (litryn_u32)(i / width),
                                                .cluster = i,
                                                .start = i,
                                                .length = 1,
                                                .left = (litryn_i64)(i % width) * 20,
                                                .right = (litryn_i64)(i % width) * 20 + 10,
                                                .bottom = 10};
        }
        litryn_page_box boxes_md[2];
        test_page_boxes(boxes_md, 2);
        litryn_native_edit_descriptors md = {identity,  1,        2,     2,    2 * width, many,
                                             2 * width, boxes_md, false, NULL, NULL};
        litryn_native_edit_limits ml = {1,       4 * width, 2 * width, 64000000,
                                        2000000, 2 * width, 64000000,  10000,
                                        10000,   10000,     false,     false};
        litryn_native_edit *large = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &md, ml, &large) ==
              LITRYN_OK);
        size_t before = allocations.attempts;
        /* A step within a line reads two records; onto a line's end, one more to stand at the
         * next line's start (one cell a line here, so a wrap after the first). */
        CHECK(litryn_native_edit_move(large, identity, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
                  LITRYN_OK &&
              h.visits == (width == 1 ? 3u : 2u) && h.stop.logical == 1 &&
              h.stop.line == (width == 1 ? 1u : 0u));
        CHECK(litryn_native_edit_move(large, identity, 0, LITRYN_NATIVE_EDIT_DOWN, 0, &h) ==
                  LITRYN_OK &&
              h.stop.id == 2 * width && h.visits <= 22);
        CHECK(before == allocations.attempts);
        printf("navigation cells/line=%zu horizontal=2 vertical=%zu index bytes=%zu query "
               "allocations=0\n",
               width, h.visits, litryn_native_edit_navigation_storage(large));
        litryn_native_edit_destroy(large);
        /* Independent cross-line growth fixture: one blank, then a wide Text
         * target. Nearest entry remains indexed; every query is allocation-free. */
        many[0] = (litryn_native_edit_cell){.target = 0,
                                            .navigation_group = 0,
                                            .cluster = SIZE_MAX,
                                            .right = 10,
                                            .bottom = 10,
                                            .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
        for (size_t i = 1; i < 2 * width; ++i)
        {
            many[i] = (litryn_native_edit_cell){.target = 1,
                                                .navigation_group = 0,
                                                .page = 1,
                                                .line = 1,
                                                .cluster = i,
                                                .start = i - 1,
                                                .length = 1,
                                                .left = (litryn_i64)(i - 1) * 20,
                                                .right = (litryn_i64)(i - 1) * 20 + 10,
                                                .bottom = 10};
        }
        boxes_md[0].paper_width = boxes_md[0].body_right = 10;
        md.targets = 2;
        ml.targets = 2;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocations), &md, ml, &large) ==
              LITRYN_OK);
        before = allocations.attempts;
        CHECK(litryn_native_edit_move(large, identity, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
                  LITRYN_OK &&
              h.stop.id == 2 && h.visits == 4);
        CHECK(litryn_native_edit_move(large, identity, 0, LITRYN_NATIVE_EDIT_DOWN, 0, &h) ==
                  LITRYN_OK &&
              h.stop.id == 2 && h.visits <= 26);
        CHECK(before == allocations.attempts);
        printf("blank cross navigation destination cells=%zu horizontal=4 vertical=%zu index "
               "bytes=%zu query allocations=0\n",
               2 * width - 1, h.visits, litryn_native_edit_navigation_storage(large));
        litryn_native_edit_destroy(large);
        litryn_deallocate(test_allocator_make(&allocations), many, 2 * width * sizeof(*many),
                          _Alignof(litryn_native_edit_cell));
    }
    printf("navigation oracle moves=%zu allocations=%zu records=%zu index bytes=%zu coincident "
           "traversal=%zu\n",
           moves, sites, litryn_native_edit_navigation_records(v),
           litryn_native_edit_navigation_storage(v), steps);
    litryn_native_edit_destroy(v);
    CHECK(!allocations.live_count && !allocations.metadata_error);
    return 0;
}
