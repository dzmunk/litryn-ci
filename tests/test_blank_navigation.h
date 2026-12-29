#include "test_page_boxes.h"
#ifndef LITRYN_TEST_BLANK_NAVIGATION_H
#define LITRYN_TEST_BLANK_NAVIGATION_H

#include "test_native_move_oracle.h"

static int blank_navigation(const char *packet_path, const char *moves_path)
{
    const struct row
    {
        size_t target, group, line, start;
        litryn_i64 left, right;
        litryn_native_edit_cell_kind kind;
        bool rtl, suppressed;
    } rows[] = {

#define T(t, g, l, s, a, b, r, z) {t, g, l, s, a, b, LITRYN_NATIVE_EDIT_TEXT_CLUSTER, r, z}
#define B(t, g, l) {t, g, l, 0, 0, 100, LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH, false, false}
#define H(t, g, l, s) {t, g, l, s, 0, 100, LITRYN_NATIVE_EDIT_HARDLINE, false, false}
        T(0, 0, 0, 0, 10, 30, false, false),
        T(0, 0, 0, 1, 30, 50, false, false),
        B(1, 0, 1),
        B(2, 0, 2),
        T(3, 0, 3, 0, 5, 28, false, false),
        T(4, 0, 3, 1, 45, 80, false, false),
        B(5, 1, 4),
        T(6, 1, 5, 0, 0, 30, true, false),
        B(7, 1, 6),
        T(8, 2, 7, 0, 0, 10, false, false),
        B(9, 3, 8),
        T(10, 4, 9, 0, 0, 10, false, false),
        T(11, 4, 10, 0, 0, 10, false, false),
        B(12, 4, 12),
        B(13, 5, 13),
        T(14, 5, 14, 0, -20, 20, false, false),
        T(15, 6, 16, 0, 0, 10, false, false),
        B(16, 6, 17),
        T(15, 6, 18, 1, 0, 10, false, false),
        {17, 7, 19, 0, 10, 20, LITRYN_NATIVE_EDIT_VACANT_GAP, false, false},
        T(18, 8, 20, 0, 0, 0, false, true),
        B(19, 8, 21),
        T(20, 8, 22, 0, 0, 0, false, false),
        T(21, 9, 23, 0, INT64_MIN, INT64_MAX, false, false),
        B(22, 9, 24),
        T(23, 9, 25, 0, INT64_MIN, INT64_MAX, true, false),
        /* A text whose lines notes and a command's words stand between. */
        T(24, 10, 26, 0, 0, 10, false, false),
        T(25, 11, 27, 0, 0, 10, false, false),
        T(26, 10, 28, 1, 5, 15, false, false),
        T(26, 10, 28, 2, 15, 25, false, false),
        B(27, 12, 29),
        T(28, 12, 30, 0, 0, 20, false, false),
        B(29, 10, 31),
        T(30, 11, 32, 1, 5, 25, false, false),
        T(26, 10, 33, 3, 0, 10, false, false),
        /* A paragraph with empty lines, which end one Text and begin another. */
        T(31, 13, 34, 0, 0, 30, false, false),
        H(31, 13, 35, 1),
        H(31, 13, 36, 2),
        T(32, 13, 37, 2, 10, 40, false, false),
        H(33, 13, 38, 3),
        T(33, 13, 39, 3, 0, 10, false, false)
#undef T
#undef B
#undef H
    };
    const size_t n = sizeof(rows) / sizeof(*rows);
    litryn_native_edit_cell c[sizeof(rows) / sizeof(*rows)];
    for (size_t i = 0; i < n; ++i)
    {
        c[i] = (litryn_native_edit_cell){
            .target = rows[i].target,
            .navigation_group = rows[i].group,
            .page = (litryn_u32)(rows[i].line / 2),
            .line = (litryn_u32)(rows[i].line),
            .cluster = rows[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ? i : SIZE_MAX,
            .start = rows[i].start,
            .length = rows[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ? 1 : 0,
            .left = rows[i].left,
            .right = rows[i].right,
            .top = (litryn_i64)(rows[i].line % 2) * 20,
            .bottom = (litryn_i64)(rows[i].line % 2) * 20 + 10,
            .kind = rows[i].kind,
            .rtl = rows[i].rtl,
            .suppressed = rows[i].suppressed};
    }
    litryn_page_box boxes_d[20];
    test_page_boxes(boxes_d, 20);
    boxes_d[9].paper_width = boxes_d[9].body_right = 20;
    litryn_native_edit_descriptors d = {.identity = {1, 2, 3, 4, 5, 100},
                                        .targets = 34,
                                        .pages = 20,
                                        .lines = 40,
                                        .clusters = n,
                                        .cells = c,
                                        .count = n,
                                        .page_boxes = boxes_d};
    litryn_native_edit_limits limits = {34, 2 * n, n, 1000000, 10000, 1000000,
                                        n,  n,     n, false,   false};
    test_allocator_state a = {0};
    litryn_native_edit *v = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&a), &d, limits, &v) == LITRYN_OK);
    size_t allocations = a.attempts;
    size_t moves = 0;
    size_t crossings = 0;
    size_t max_work = 0;
    FILE *output = moves_path ? fopen(moves_path, "w") : NULL;
    CHECK(!moves_path || output);
    const litryn_i64 columns[] = {INT64_MIN, -20, 0, 10, 20, 30, 50, 70, INT64_MAX};
    for (size_t i = 0; i < 2 * n; ++i)
    {
        if (!blank_valid(c, i))
            continue;
        for (unsigned direction = 0; direction < 4; ++direction)
            for (size_t x = 0; x < sizeof(columns) / sizeof(*columns); ++x)
            {
                litryn_native_edit_hit h;
                litryn_native_edit_hit expected = blank_oracle(c, n, i, direction, columns[x]);
                CHECK(litryn_native_edit_move(v, d.identity, i,
                                              (litryn_native_edit_direction)direction, columns[x],
                                              &h) == LITRYN_OK);
                CHECK(h.outcome == expected.outcome && h.stop.id == expected.stop.id &&
                      h.stop.target == expected.stop.target && h.stop.page == expected.stop.page &&
                      h.stop.line == expected.stop.line && h.stop.x == expected.stop.x &&
                      h.stop.logical == expected.stop.logical &&
                      h.stop.after == expected.stop.after);
                if (h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.target != c[i / 2].target)
                {
                    ++crossings;
                    if (direction < 2)
                    {
                        size_t from = blank_rank(c, n, i, true);
                        size_t to = blank_rank(c, n, h.stop.id, true);
                        /* One group rank, or two when the neighboring Text edge
                         * at the same logical boundary is skipped. */
                        const size_t step = direction ? to - from : from - to;
                        CHECK((direction ? to > from : from > to) && (step == 1 || step == 2));
                        if (step == 2)
                            CHECK(c[i / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                                  c[h.stop.id / 2].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER);
                    }
                }
                if (h.visits > max_work)
                    max_work = h.visits;
                if (output)
                    CHECK(fprintf(output,
                                  "%zu %u %" PRId64 " %u %zu %zu %zu %zu %" PRId64 " %zu %u %zu\n",
                                  i, direction, columns[x], (unsigned)h.outcome, h.stop.id,
                                  h.stop.target, h.stop.page, h.stop.line, h.stop.x, h.stop.logical,
                                  h.stop.after ? 1u : 0u, h.visits) > 0);
                ++moves;
            }
    }
    if (output)
        CHECK(fclose(output) == 0);
    CHECK(a.attempts == allocations && crossings);
    for (size_t fail = 1; fail <= allocations; ++fail)
    {
        test_allocator_state f = {.fail_on_attempt = fail};
        litryn_native_edit *candidate = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&f), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == v && !f.live_count);
        f.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&f), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!f.live_count && !f.metadata_error);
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
                l.visits = max_work - 1 + delta;
            litryn_native_edit *candidate = v;
            litryn_result r = litryn_native_edit_create(test_allocator_make(&a), &d, l, &candidate);
            CHECK(r == (!delta && axis < 2 ? LITRYN_ERROR_LIMIT : LITRYN_OK));
            if (r == LITRYN_OK)
            {
                if (axis == 2)
                {
                    bool failed = false;
                    for (size_t i = 0; i < 2 * n; ++i)
                        if (blank_valid(c, i))
                            for (unsigned direction = 0; direction < 4; ++direction)
                                for (size_t x = 0; x < sizeof(columns) / sizeof(*columns); ++x)
                                {
                                    litryn_native_edit_hit h = {.visits = 999};
                                    litryn_native_edit_hit before = h;
                                    r = litryn_native_edit_move(
                                        candidate, d.identity, i,
                                        (litryn_native_edit_direction)direction, columns[x], &h);
                                    if (r != LITRYN_OK)
                                    {
                                        CHECK(!delta && r == LITRYN_ERROR_LIMIT &&
                                              !memcmp(&h, &before, sizeof(h)));
                                        failed = true;
                                    }
                                }
                    CHECK(failed == !delta);
                }
                litryn_native_edit_destroy(candidate);
            }
            else
                CHECK(candidate == v);
        }
    for (unsigned invalid = 0; invalid < 2; ++invalid)
    {
        size_t saved = c[1].navigation_group;
        c[1].navigation_group = invalid ? SIZE_MAX : 99;
        litryn_native_edit *candidate = v;
        CHECK(litryn_native_edit_create(test_allocator_make(&a), &d, limits, &candidate) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              candidate == v);
        c[1].navigation_group = saved;
    }
    if (packet_path)
    {
        litryn_inspection_region regions[sizeof(rows) / sizeof(*rows)];
        size_t contributors[sizeof(rows) / sizeof(*rows)] = {0};
        size_t count = 0;
        for (size_t i = 0; i < n; ++i)
        {
            if (c[i].suppressed)
                continue;
            regions[count] = (litryn_inspection_region){
                .left = c[i].left,
                .right = c[i].right,
                .top = c[i].top,
                .bottom = c[i].bottom,
                .page = (litryn_u32)(c[i].page),
                .line = (litryn_u32)(c[i].line),
                .cluster = c[i].cluster,
                .first_contributor = (litryn_u32)(count),
                .contributor_count = 1,
                .kind = c[i].kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ? LITRYN_INSPECTION_CELL
                        : c[i].kind == LITRYN_NATIVE_EDIT_VACANT_GAP ? LITRYN_INSPECTION_GAP
                                                                     : LITRYN_INSPECTION_BLANK,
                .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                .edit_target = c[i].target};
            if (c[i].left == c[i].right)
            {
                --regions[count].left;
                ++regions[count].right;
                regions[count].kind = LITRYN_INSPECTION_OUTLINE;
            }
            ++count;
        }
        litryn_inspection_component component = {SIZE_MAX, 1};
        litryn_inspection_descriptors inspection = {.identity = d.identity,
                                                    .pages = d.pages,
                                                    .lines = d.lines,
                                                    .clusters = n,
                                                    .components = &component,
                                                    .component_count = 1,
                                                    .regions = regions,
                                                    .region_count = count,
                                                    .contributors = contributors,
                                                    .contributor_count = count,
                                                    .edit_target_count = d.targets,
                                                    .page_boxes = d.page_boxes};
        litryn_native_inspection *owner = NULL;
        litryn_vector packet = {0};
        CHECK(
            litryn_native_inspection_create(
                test_allocator_make(&a), &inspection,
                (litryn_inspection_limits){1000, 1000000, 10, 100000, 1000, 1000, false, false, 0},
                &owner) == LITRYN_OK);
        CHECK(litryn_native_inspection_encode(test_allocator_make(&a), owner, v, 1000000,
                                              &packet) == LITRYN_OK);
        FILE *file = fopen(packet_path, "wb");
        CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
              fclose(file) == 0);
        litryn_vector_destroy(&packet);
        litryn_native_inspection_destroy(owner);
    }
    printf("blank navigation oracle: %zu moves, %zu crossings, %zu allocations retried; "
           "storage=%zu navigation=%zu construction=%zu max visits=%zu; query allocations=0\n",
           moves, crossings, allocations, litryn_native_edit_storage(v),
           litryn_native_edit_navigation_storage(v), litryn_native_edit_construction(v), max_work);
    litryn_native_edit_destroy(v);
    CHECK(!a.live_count && !a.metadata_error);
    return 0;
}
#endif
