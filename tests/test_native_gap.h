#include "test_page_boxes.h"
#ifndef LITRYN_TEST_NATIVE_GAP_H
#define LITRYN_TEST_NATIVE_GAP_H
#include "test_native_highlight.h"

/* Independent singleton oracle: left, right, relocation-only, and later-page
 * placements, each a text of its own as an input given no words is. Geometry carries neither
 * authored nodes nor source positions. */
static int gap_queries(const char *filename)
{
    const litryn_inspection_identity id = {9, 8, 7, 6, 5, 4};
    litryn_native_edit_cell cells[4];
    litryn_inspection_region regions[5];
    size_t contributors[5] = {0};
    size_t region_count = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.target = i,
                                             .navigation_group = i,
                                             .page = (litryn_u32)(i / 2),
                                             .line = (litryn_u32)(i),
                                             .cluster = SIZE_MAX,
                                             .start = 10,
                                             .left = i == 1 ? 0 : 20,
                                             .right = i == 1   ? 20
                                                      : i == 2 ? 20
                                                               : 100,
                                             .top = (litryn_i64)(i % 2) * 20,
                                             .bottom = (litryn_i64)(i % 2) * 20 + 10,
                                             .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                             .singleton_right = i == 1};
        /* The relocation-only row still has a real text line, but no GAP region. */
        regions[region_count] = (litryn_inspection_region){
            .left = i == 2 ? 0 : cells[i].left,
            .right = i == 2 ? 20 : cells[i].right,
            .top = (litryn_i64)(i % 2) * 20,
            .bottom = (litryn_i64)(i % 2) * 20 + 10,
            .page = (litryn_u32)(i / 2),
            .line = (litryn_u32)(i),
            .cluster = i == 2 ? 0 : SIZE_MAX,
            .first_contributor = (litryn_u32)(region_count),
            .contributor_count = 1,
            .kind = i == 2 ? LITRYN_INSPECTION_CELL : LITRYN_INSPECTION_GAP,
            .edit_state = i == 2 ? LITRYN_INSPECTION_EDIT_NONE : LITRYN_INSPECTION_EDIT_TARGET,
            .edit_target = i == 2 ? 0 : i};
        ++region_count;
    }
    litryn_page_box boxes_d[2];
    test_page_boxes(boxes_d, 2);
    const litryn_native_edit_descriptors d = {id,      4,     2,    4,    1,    cells, 4,
                                              boxes_d, false, NULL, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {4, 8, 4, 100000, 1000, 10000, 4, 4, 4, false, false};
    test_allocator_state memory = {0};
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &edit) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &d, limits, edit, id));
    const size_t sites = memory.attempts;
    for (size_t site = 1; site <= sites; ++site)
    {
        test_allocator_state fail = {.fail_on_attempt = site};
        litryn_native_edit *candidate = edit;
        CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == edit && !fail.live_count);
        fail.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&fail), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!fail.live_count && !fail.metadata_error);
    }
    for (unsigned axis = 0; axis < 2; ++axis)
        for (size_t cap = 3; cap <= 5; ++cap)
        {
            litryn_native_edit_limits l = limits;
            if (axis)
                l.singleton_stops = cap;
            else
                l.gap_cells = cap;
            litryn_native_edit *candidate = edit;
            litryn_result status =
                litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate);
            if (cap < 4)
                CHECK(status == LITRYN_ERROR_LIMIT && candidate == edit);
            else
            {
                CHECK(status == LITRYN_OK);
                litryn_native_edit_destroy(candidate);
            }
        }
    const size_t before = memory.attempts;
    for (size_t i = 0; i < 4; ++i)
    {
        size_t stop = 2 * i + (i == 1 ? 1 : 0);
        litryn_native_edit_stop value = {.id = 999};
        CHECK(litryn_native_edit_stop_get(edit, id, stop ^ 1u, &value) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              value.id == 999);
        CHECK(litryn_native_edit_stop_get(edit, id, stop, &value) == LITRYN_OK && value.x == 20 &&
              value.logical == 10 && !value.after && value.cluster == SIZE_MAX);
        for (litryn_i64 x = cells[i].left; x <= cells[i].right; ++x)
        {
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_frame_point(edit, id, i, SIZE_MAX, cells[i].page, x,
                                                 cells[i].top + 5, &hit) == LITRYN_OK);
            if (hit.outcome != (i == 2 || x == cells[i].right ? LITRYN_NATIVE_EDIT_NONE
                                                              : LITRYN_NATIVE_EDIT_CARET))
                fprintf(stderr, "gap point i=%zu x=%lld outcome=%d\n", i, (long long)x,
                        hit.outcome);
            CHECK(hit.outcome == (i == 2 || x == cells[i].right ? LITRYN_NATIVE_EDIT_NONE
                                                                : LITRYN_NATIVE_EDIT_CARET));
            if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
                CHECK(hit.stop.id == stop && hit.stop.x == 20);
        }
        for (unsigned direction = 0; direction < 4; ++direction)
        {
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_move(edit, id, stop, (litryn_native_edit_direction)direction,
                                          INT64_MAX, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_NONE);
            CHECK(litryn_native_edit_adjacent(edit, id, stop, direction != 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_NONE);
        }
        size_t work;
        CHECK(test_highlight_is(edit, id, stop, stop, NULL, 0));
        CHECK(litryn_native_edit_range_stands(edit, id, stop,
                                              2 * ((i + 1) % 4) + ((i + 1) % 4 == 1 ? 1 : 0),
                                              &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(memory.attempts == before);
    const litryn_inspection_descriptors desc = {id,
                                                2,
                                                4,
                                                1,
                                                1,
                                                regions,
                                                region_count,
                                                contributors,
                                                region_count,
                                                4,
                                                .page_boxes = d.page_boxes};
    const litryn_inspection_limits il = {100, 100000, 10000, 100, 100, false, false, 0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_inspection *decoded = NULL;
    litryn_native_edit *de = NULL;
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &desc, il, &inspection) ==
          LITRYN_OK);
    size_t encode_start = memory.attempts;
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), inspection, edit, 100000,
                                          &packet) == LITRYN_OK);
    size_t encode_sites = memory.attempts - encode_start;
    size_t decode_start = memory.attempts;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          100000, il, &decoded, &de) == LITRYN_OK);
    const size_t decode_sites = memory.attempts - decode_start;
    for (size_t site = 1; site <= encode_sites; ++site)
    {
        test_allocator_state fail = {.fail_on_attempt = site};
        litryn_vector candidate = packet;
        CHECK(litryn_native_inspection_encode(test_allocator_make(&fail), inspection, edit, 100000,
                                              &candidate) == LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate.data == packet.data && !fail.live_count);
        fail.fail_on_attempt = 0;
        CHECK(litryn_native_inspection_encode(test_allocator_make(&fail), inspection, edit, 100000,
                                              &candidate) == LITRYN_OK);
        litryn_vector_destroy(&candidate);
        CHECK(!fail.live_count && !fail.metadata_error);
    }
    for (size_t site = 1; site <= decode_sites; ++site)
    {
        test_allocator_state fail = {.fail_on_attempt = site};
        litryn_native_inspection *candidate = decoded;
        litryn_native_edit *candidate_edit = de;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&fail), packet.data,
                                              packet.length, 100000, il, &candidate,
                                              &candidate_edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == decoded && candidate_edit == de && !fail.live_count);
        fail.fail_on_attempt = 0;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&fail), packet.data,
                                              packet.length, 100000, il, &candidate,
                                              &candidate_edit) == LITRYN_OK);
        litryn_native_inspection_destroy(candidate);
        litryn_native_edit_destroy(candidate_edit);
        CHECK(!fail.live_count && !fail.metadata_error);
    }
    printf("vacant packet allocation failure/retry sites: encode=%zu decode=%zu\n", encode_sites,
           decode_sites);
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_native_edit_stop value;
        CHECK(litryn_native_edit_stop_get(de, id, 2 * i + (i == 1 ? 1 : 0), &value) == LITRYN_OK &&
              value.x == 20 && !value.after);
    }
    if (filename)
    {
        FILE *f = fopen(filename, "wb");
        CHECK(f && fwrite(packet.data, 1, packet.length, f) == packet.length && fclose(f) == 0);
    }
    litryn_native_edit_destroy(de);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(inspection);
    litryn_native_edit_destroy(edit);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("vacant native singletons: 4 placements; %zu allocation failure/retry sites; zero query "
           "allocations\n",
           sites);
    return 0;
}

/* A line of three texts with gaps between them, each numbered where it stands: one between the
 * first two and two between the others. The texts' cells come first in the line. */
static int gaps_beside_texts(void)
{
    const litryn_inspection_identity id = {9, 8, 7, 6, 5, 4};

    /* The text's own words are the last group, after the three inputs that hold nothing. */
    const struct
    {
        size_t target, group, start;
        bool gap;
    } line[] = {{0, 3, 0, false}, {0, 3, 1, false}, {2, 3, 2, false}, {5, 3, 3, false},
                {1, 0, 2, true},  {3, 1, 3, true},  {4, 2, 3, true}};

    enum
    {
        CELLS = sizeof(line) / sizeof(*line)
    };

    litryn_native_edit_cell cells[CELLS];
    for (size_t i = 0; i < CELLS; ++i)
    {
        const litryn_i64 left = (litryn_i64)line[i].start * 10;
        cells[i] = (litryn_native_edit_cell){.target = line[i].target,
                                             .navigation_group = line[i].group,
                                             .cluster = line[i].gap ? SIZE_MAX : i,
                                             .start = line[i].start,
                                             .length = !line[i].gap,
                                             .left = left,
                                             .right = left + (line[i].gap ? 0 : 10),
                                             .bottom = 10,
                                             .kind = line[i].gap ? LITRYN_NATIVE_EDIT_VACANT_GAP
                                                                 : LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                             .singleton_right = line[i].gap};
    }
    litryn_page_box box;
    test_page_boxes(&box, 1);
    const litryn_native_edit_descriptors d = {id,   6,     1,    1,    4,    cells, CELLS,
                                              &box, false, NULL, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {CELLS, 2 * CELLS, CELLS, 100000, 1000, 10000,
                                              CELLS, CELLS,     CELLS, false,  false};
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_edit_create(litryn_allocator_system(), &d, limits, &edit) == LITRYN_OK);
    /* The other text's stop at a place where two meet, whatever gaps stand there. */
    for (size_t i = 0; i < 3; ++i)
    {
        const size_t end = 2 * i + 1;
        const size_t start = end + 1;
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_beside(edit, id, end, true, &hit) == LITRYN_OK);
        CHECK(i ? hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == start
                : hit.outcome == LITRYN_NATIVE_EDIT_NONE);
        CHECK(litryn_native_edit_beside(edit, id, start, false, &hit) == LITRYN_OK);
        CHECK(i ? hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == end
                : hit.outcome == LITRYN_NATIVE_EDIT_NONE);
    }
    /* From one place to the next in reading order and back: the texts' stops, eight of four cells,
     * one after the other, since at a gap's place a text's comes first. */
    litryn_native_edit_stop at;
    CHECK(litryn_native_edit_stop_get(edit, id, 0, &at) == LITRYN_OK);
    for (size_t i = 0; i < 14; ++i)
    {
        const bool next = i < 7;
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_stop_beside(edit, id, &at, 0, 6, next, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == (next ? i + 1 : 13 - i));
        at = hit.stop;
    }
    litryn_native_edit_destroy(edit);
    puts("PASS texts meet past the gaps between them");
    return 0;
}
#endif
