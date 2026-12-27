#include "test_page_boxes.h"
#ifndef LITRYN_TEST_NATIVE_BLANK_H
#define LITRYN_TEST_NATIVE_BLANK_H

/* Independent empty-block query oracle: no text, source, font or layout owner. */
static int blank_queries(const char *filename)
{
    const litryn_inspection_identity identity = {9, 8, 7, 6, 5, 4};
    litryn_native_edit_cell cells[3];
    litryn_inspection_region regions[5];
    size_t contributors[5] = {0};
    for (size_t i = 0; i < 5; ++i)
    {
        regions[i] =
            (litryn_inspection_region){.left = 0,
                                       .right = 100,
                                       .top = (litryn_i64)(i % 2) * 20,
                                       .bottom = (litryn_i64)(i % 2) * 20 + 10,
                                       .page = (litryn_u32)(i / 2),
                                       .line = (litryn_u32)(i),
                                       .cluster = SIZE_MAX,
                                       .first_contributor = (litryn_u32)(i),
                                       .contributor_count = 1,
                                       .kind = LITRYN_INSPECTION_BLANK,
                                       .edit_state = i < 3    ? LITRYN_INSPECTION_EDIT_TARGET
                                                     : i == 3 ? LITRYN_INSPECTION_EDIT_READONLY
                                                              : LITRYN_INSPECTION_EDIT_REPEATED,
                                       .edit_target = i < 3 ? i : 0};
        if (i < 3)
            cells[i] = (litryn_native_edit_cell){.target = i,
                                                 .navigation_group = i,
                                                 .page = (litryn_u32)(i / 2),
                                                 .line = (litryn_u32)(i),
                                                 .cluster = SIZE_MAX,
                                                 .start = 0,
                                                 .left = 0,
                                                 .right = 100,
                                                 .top = regions[i].top,
                                                 .bottom = regions[i].bottom,
                                                 .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
    }
    litryn_page_box boxes_d[3];
    test_page_boxes(boxes_d, 3);
    const litryn_native_edit_descriptors d = {identity, 3,       3,     5,    0,    cells,
                                              3,        boxes_d, false, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {3,     6, 3, 100000, 1000,  3,
                                              10000, 3, 3, 10000,  false, false};
    test_allocator_state memory = {0};
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &edit) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &d, limits, edit, identity));
    const size_t sites = memory.attempts;
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        test_allocator_state allocation = {.fail_on_attempt = fail};
        litryn_native_edit *candidate = edit;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocation), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == edit && !allocation.live_count);
        allocation.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&allocation), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!allocation.live_count && !allocation.metadata_error);
    }
    for (unsigned axis = 0; axis < 2; ++axis)
        for (size_t bound = 2; bound <= 4; ++bound)
        {
            litryn_native_edit_limits limited = limits;
            if (axis)
                limited.singleton_stops = bound;
            else
                limited.blank_cells = bound;
            litryn_native_edit *candidate = edit;
            const litryn_result status =
                litryn_native_edit_create(test_allocator_make(&memory), &d, limited, &candidate);
            if (bound < 3)
                CHECK(status == LITRYN_ERROR_LIMIT && candidate == edit);
            else
            {
                CHECK(status == LITRYN_OK);
                litryn_native_edit_destroy(candidate);
            }
        }
    const size_t before = memory.attempts;
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_native_edit_stop stop = {.id = 999};
        CHECK(litryn_native_edit_stop_get(edit, identity, 2 * i + 1, &stop) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              stop.id == 999);
        for (litryn_i64 x = 0; x < 100; ++x)
        {
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_frame_point(edit, identity, i, SIZE_MAX, cells[i].page, x,
                                                 cells[i].top + 1, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2 * i &&
                  hit.stop.x == 0 && !hit.stop.after);
        }
        for (unsigned direction = 0; direction < 4; ++direction)
        {
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_move(edit, identity, 2 * i,
                                          (litryn_native_edit_direction)direction, INT64_MIN,
                                          &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_NONE);
            CHECK(litryn_native_edit_adjacent(edit, identity, 2 * i, direction != 0, &hit) ==
                      LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_NONE);
        }
        size_t held[1];
        size_t scratch[1];
        size_t count = 77;
        size_t work = 99;
        CHECK(litryn_native_edit_range(edit, identity, 2 * i, 2 * i,
                                       (litryn_inspection_scratch){scratch, 1}, held, 1, &count,
                                       &work) == LITRYN_OK &&
              count == 0);
        count = 77;
        CHECK(litryn_native_edit_range(edit, identity, 2 * i, 2 * ((i + 1) % 3),
                                       (litryn_inspection_scratch){scratch, 1}, held, 1, &count,
                                       &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
              count == 77);
    }
    CHECK(memory.attempts == before);
    const litryn_inspection_component component = {SIZE_MAX, 1};
    const litryn_inspection_descriptors description = {
        identity,     3, 5,       0,
        &component,   1, regions, 5,
        contributors, 5, 3,       .page_boxes = d.page_boxes};
    const litryn_inspection_limits il = {100, 100000, 10, 10000, 100, 100, false, false, 0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_inspection *decoded = NULL;
    litryn_native_edit *de = NULL;
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &description, il,
                                          &inspection) == LITRYN_OK);
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), inspection, edit, 100000,
                                          &packet) == LITRYN_OK);
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          100000, il, &decoded, &de) == LITRYN_OK);
    if (filename)
    {
        FILE *file = fopen(filename, "wb");
        CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
              fclose(file) == 0);
    }
    const size_t cell = 136 + 3 * 64 + 16 + 5 * 104 + 5 * 8;
    const size_t corrupt[] = {3,         152 + 3 * 64 + 48, 152 + 3 * 64 + 72, cell,     cell + 8,
                              cell + 16, cell + 24,         cell + 40,         cell + 80};
    for (size_t i = 0; i < sizeof(corrupt) / sizeof(corrupt[0]); ++i)
    {
        unsigned char *bytes = packet.data;
        unsigned char saved = bytes[corrupt[i]];
        bytes[corrupt[i]] ^= 1u;
        litryn_native_inspection *candidate = decoded;
        litryn_native_edit *ce = de;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), bytes, packet.length,
                                              100000, il, &candidate, &ce) != LITRYN_OK &&
              candidate == decoded && ce == de);
        bytes[corrupt[i]] = saved;
    }
    /* A blank's left is where its caret stands, anywhere in its line's box and nowhere outside. */
    for (size_t i = 0; i < 2; ++i)
    {
        unsigned char *bytes = packet.data;
        const size_t at = cell + 48 + (i ? 7 : 0);
        const unsigned char saved = bytes[at];
        bytes[at] = i ? 0x80 : 101;
        litryn_native_inspection *candidate = decoded;
        litryn_native_edit *ce = de;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), bytes, packet.length,
                                              100000, il, &candidate, &ce) != LITRYN_OK &&
              candidate == decoded && ce == de);
        bytes[at] = saved;
    }
    litryn_native_edit_destroy(de);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(inspection);
    litryn_native_edit_destroy(edit);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("blank query oracle: 300 points, 12 moves, zero query allocations; %zu constructor "
           "allocation sites retried\n",
           sites);
    return 0;
}

#endif
