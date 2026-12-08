#ifndef LITRYN_TEST_NATIVE_FRAMES_H
#define LITRYN_TEST_NATIVE_FRAMES_H

/* Independently authored geometry: paint order is page-major, story order is
 * page 1's two lines, page 0's text then blank. Columns cross page body margins. */
static int frame_queries(const char *packet_path)
{
    const litryn_inspection_identity id = {7, 8, 9, 10, 11, 3};
    litryn_page_box pages[] = {{100, 100, 20, 20, 80, 80, 60, true, false, false},
                               {200, 100, 20, 20, 180, 80, 60, true, false, false}};
    litryn_line_box boxes[] = {{50, 10, 75, 30, 0, 2, 0},
                               {50, 10, 75, 30, 0, 3, 0},
                               {100, 10, 140, 50, 1, 0, 1},
                               {100, 10, 140, 50, 1, 1, 1}};
    litryn_native_edit_cell cells[] = {{.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 0,
                                        .start = 2,
                                        .length = 1,
                                        .left = 50,
                                        .top = 10,
                                        .right = 60,
                                        .bottom = 20},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = SIZE_MAX,
                                        .start = 3,
                                        .left = 50,
                                        .top = 20,
                                        .right = 75,
                                        .bottom = 30,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH},
                                       {.target = 0,
                                        .page = 1,
                                        .line = 2,
                                        .cluster = 1,
                                        .start = 0,
                                        .length = 1,
                                        .left = 100,
                                        .top = 10,
                                        .right = 110,
                                        .bottom = 20},
                                       {.target = 0,
                                        .page = 1,
                                        .line = 3,
                                        .cluster = 2,
                                        .start = 1,
                                        .length = 1,
                                        .left = 100,
                                        .top = 20,
                                        .right = 110,
                                        .bottom = 30}};
    litryn_inspection_region regions[4];
    for (size_t i = 0; i < 4; ++i)
        regions[i] = (litryn_inspection_region){.left = cells[i].left,
                                                .top = cells[i].top,
                                                .right = cells[i].right,
                                                .bottom = cells[i].bottom,
                                                .page = (litryn_u32)(cells[i].page),
                                                .line = (litryn_u32)(i),
                                                .cluster = cells[i].cluster,
                                                .kind = i == 1 ? LITRYN_INSPECTION_BLANK
                                                               : LITRYN_INSPECTION_CELL,
                                                .ordinary = true,
                                                .direct_source = true,
                                                .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                                .edit_target = cells[i].target};
    litryn_inspection_descriptors d = {.identity = id,
                                       .pages = 2,
                                       .lines = 4,
                                       .clusters = 3,
                                       .regions = regions,
                                       .region_count = 4,
                                       .edit_target_count = 2,
                                       .page_boxes = pages,
                                       .framed = true,
                                       .line_boxes = boxes};
    litryn_native_edit_descriptors e = {.identity = id,
                                        .targets = 2,
                                        .pages = 2,
                                        .lines = 4,
                                        .clusters = 3,
                                        .cells = cells,
                                        .count = 4,
                                        .page_boxes = pages,
                                        .framed = true,
                                        .line_boxes = boxes};
    const litryn_inspection_limits il = {1000, 1000000, 10, 10000, 100, 100, false, false, 0};
    const litryn_native_edit_limits el = {100,    1000, 1000, 1000000, 10000, 100,
                                          100000, 100,  100,  100,     false, false};
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    litryn_native_inspection *inspection = NULL;
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_inspection_create(a, &d, il, &inspection) == LITRYN_OK);
    CHECK(litryn_native_edit_create(a, &e, el, &edit) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &e, el, edit, id));
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_encode(a, inspection, edit, 100000, &packet) == LITRYN_OK);
    CHECK(packet.length == 136 + 2 * 64 + 4 * 56 + 4 * 104 + 4 * 96);
    const unsigned char *bytes = packet.data;
    CHECK(!memcmp(bytes, "LNI\020LE\0\0", 8) && bytes[128] == 1);
    for (size_t i = 129; i < 136; ++i)
        CHECK(!bytes[i]);
    /* Independent scalar positions, without calling the production encoder. */
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_u64 fields[] = {(litryn_u64)boxes[i].left,
                                     (litryn_u64)boxes[i].top,
                                     (litryn_u64)boxes[i].right,
                                     (litryn_u64)boxes[i].bottom,
                                     boxes[i].page,
                                     boxes[i].order};
        for (size_t j = 0; j < 6; ++j)
            for (unsigned k = 0; k < 8; ++k)
                CHECK(bytes[136 + 128 + i * 56 + j * 8 + k] ==
                      (unsigned char)(fields[j] >> (8 * k)));
    }
    litryn_native_inspection *decoded = NULL;
    litryn_native_edit *reader = NULL;
    CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 100000, il, &decoded,
                                          &reader) == LITRYN_OK);
    const litryn_native_edit *owners[] = {edit, reader};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_move(owners[i], id, 4, LITRYN_NATIVE_EDIT_DOWN, 100, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 3 && h.stop.logical == 1);
        CHECK(litryn_native_edit_move(owners[i], id, 6, LITRYN_NATIVE_EDIT_DOWN, 50, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 0 && h.stop.logical == 2);
        CHECK(litryn_native_edit_move(owners[i], id, 0, LITRYN_NATIVE_EDIT_UP, 100, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.line == 3);
        CHECK(litryn_native_edit_move(owners[i], id, 1, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 2);
        CHECK(litryn_native_edit_frame_point(owners[i], id, 1, SIZE_MAX, 0, 70, 25, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.x == 50);
        size_t scratch[4], out[4], count = 0, work = 0;
        CHECK(litryn_native_edit_range(owners[i], id, 4, 1, (litryn_inspection_scratch){scratch, 4},
                                       out, 4, &count, &work) == LITRYN_OK &&
              count == 3 && out[0] == 2 && out[1] == 3 && out[2] == 0);
    }
    /* Every new staging/owned allocation is failure atomic, including the
     * reading permutation and independent native packet import. */
    for (unsigned owner = 0; owner < 3; ++owner)
    {
        const size_t start = memory.attempts;
        litryn_native_inspection *iv = NULL;
        litryn_native_edit *ev = NULL;
        if (owner == 0)
            CHECK(litryn_native_inspection_create(a, &d, il, &iv) == LITRYN_OK);
        else if (owner == 1)
            CHECK(litryn_native_edit_create(a, &e, el, &ev) == LITRYN_OK);
        else
            CHECK(litryn_native_inspection_decode(a, packet.data, packet.length, 100000, il, &iv,
                                                  &ev) == LITRYN_OK);
        const size_t attempts = memory.attempts - start;
        litryn_native_inspection_destroy(iv);
        litryn_native_edit_destroy(ev);
        const size_t live = memory.live_count;
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            iv = inspection;
            ev = edit;
            litryn_result status =
                owner == 0   ? litryn_native_inspection_create(a, &d, il, &iv)
                : owner == 1 ? litryn_native_edit_create(a, &e, el, &ev)
                             : litryn_native_inspection_decode(a, packet.data, packet.length,
                                                               100000, il, &iv, &ev);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && iv == inspection && ev == edit &&
                  memory.live_count == live && !memory.metadata_error);
        }
        memory.fail_on_attempt = 0;
    }
    for (unsigned bad = 0; bad < 5; ++bad)
    {
        litryn_line_box saved = boxes[0];
        if (bad == 0)
            boxes[0].order = boxes[1].order;
        if (bad == 1)
            boxes[0].page = 1;
        if (bad == 2)
            boxes[0].right = boxes[0].left;
        if (bad == 3)
            boxes[0].top = 15;
        if (bad == 4)
            boxes[0].order = SIZE_MAX;
        litryn_native_inspection *iv = inspection;
        litryn_native_edit *ev = edit;
        CHECK(litryn_native_inspection_create(a, &d, il, &iv) == LITRYN_ERROR_INVALID_ARGUMENT &&
              iv == inspection);
        CHECK(litryn_native_edit_create(a, &e, el, &ev) == LITRYN_ERROR_INVALID_ARGUMENT &&
              ev == edit);
        boxes[0] = saved;
    }
    for (size_t field = 0; field < 8; ++field)
    {
        /* flags, column bounds/page/order, then prior-version rejection. */
        const size_t offsets[] = {128, 264, 272, 280, 288, 296, 304, 3};
        unsigned char *wire = packet.data;
        const size_t at = offsets[field];
        unsigned char saved[8];
        memcpy(saved, wire + at, 8);
        memset(wire + at, 0, 8);
        const unsigned char invalid[] = {2, 76, 15, 50, 15, 2, 4};
        if (field < 7)
            wire[at] = invalid[field];
        if (field == 7)
        {
            memcpy(wire + at, saved, 8);
            wire[at] = 9;
        }
        litryn_native_inspection *iv = inspection;
        litryn_native_edit *ev = edit;
        CHECK(litryn_native_inspection_decode(a, wire, packet.length, 100000, il, &iv, &ev) !=
                  LITRYN_OK &&
              iv == inspection && ev == edit);
        memcpy(wire + at, saved, 8);
    }
    if (packet_path)
    {
        FILE *file = fopen(packet_path, "wb");
        CHECK(file && fwrite(packet.data, 1, packet.length, file) == packet.length &&
              !fclose(file));
    }
    litryn_native_edit_destroy(reader);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(inspection);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS frame-column bounds, variable pages, reading-order navigation, exact wire and "
         "allocation refusal");
    return 0;
}

/* Two frames whose local boxes coincide but paint apart: a point in one frame's local
 * coordinates answers with that frame's text alone, while the same point page-wide, where both
 * lines hold it, is ambiguous. */
static int coinciding_frames(void)
{
    const litryn_inspection_identity id = {3, 4, 5, 6, 7, 2};
    const litryn_page_box page = {100, 100, 10, 10, 90, 90, 30, true, false, false};
    litryn_line_box boxes[] = {{50, 10, 75, 20, 0, 0, 0}, {50, 10, 75, 20, 0, 1, 1}};
    litryn_native_edit_cell cells[2];
    for (size_t i = 0; i < 2; ++i)
        cells[i] = (litryn_native_edit_cell){.target = i,
                                             .line = (litryn_u32)i,
                                             .cluster = i,
                                             .length = 1,
                                             .left = 50,
                                             .top = 10,
                                             .right = 60,
                                             .bottom = 20};
    const litryn_native_edit_descriptors e = {.identity = id,
                                              .targets = 2,
                                              .pages = 1,
                                              .lines = 2,
                                              .clusters = 2,
                                              .cells = cells,
                                              .count = 2,
                                              .page_boxes = &page,
                                              .framed = true,
                                              .line_boxes = boxes};
    const litryn_native_edit_limits el = {100,    1000, 1000, 1000000, 10000, 100,
                                          100000, 100,  100,  100,     false, false};
    test_allocator_state memory = {0};
    litryn_native_edit *edit = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &e, el, &edit) == LITRYN_OK);
    for (size_t frame = 0; frame < 2; ++frame)
    {
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_frame_point(edit, id, frame, frame, 0, 57, 15, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.target == frame &&
              h.stop.line == frame && h.stop.after);
        /* The other frame's target, asked in this frame, meets this frame's text there. */
        CHECK(litryn_native_edit_frame_point(edit, id, 1 - frame, frame, 0, 57, 15, &h) ==
                  LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_AMBIGUOUS);
    }
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_frame_point(edit, id, 1, SIZE_MAX, 0, 57, 15, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_AMBIGUOUS);
    litryn_native_edit_destroy(edit);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a frame's point is answered by its own lines where another frame's coincide");
    return 0;
}

/* Independent A + LF + LF geometry: two empty composed lines are Text stops,
 * not persistent Paragraph markers or fabricated glyph clusters. */
static int hardline_queries(void)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 21};
    const litryn_page_box page = {100, 100, 10, 10, 90, 90, 30, true, false, false};
    litryn_native_edit_cell cells[5] = {{.target = 0,
                                         .line = 0,
                                         .cluster = 0,
                                         .start = 0,
                                         .length = 1,
                                         .left = 10,
                                         .top = 10,
                                         .right = 20,
                                         .bottom = 20},
                                        {.target = 0,
                                         .line = 1,
                                         .cluster = SIZE_MAX,
                                         .start = 1,
                                         .length = 1,
                                         .left = 10,
                                         .top = 20,
                                         .right = 10,
                                         .bottom = 30,
                                         .suppressed = true,
                                         .kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK},
                                        {.target = 0,
                                         .line = 1,
                                         .cluster = SIZE_MAX,
                                         .start = 2,
                                         .left = 10,
                                         .top = 20,
                                         .right = 90,
                                         .bottom = 30,
                                         .kind = LITRYN_NATIVE_EDIT_HARDLINE},
                                        {.target = 0,
                                         .line = 2,
                                         .cluster = SIZE_MAX,
                                         .start = 2,
                                         .length = 1,
                                         .left = 10,
                                         .top = 30,
                                         .right = 10,
                                         .bottom = 40,
                                         .suppressed = true,
                                         .kind = LITRYN_NATIVE_EDIT_SOURCE_BREAK},
                                        {.target = 0,
                                         .line = 2,
                                         .cluster = SIZE_MAX,
                                         .start = 3,
                                         .left = 10,
                                         .top = 30,
                                         .right = 90,
                                         .bottom = 40,
                                         .kind = LITRYN_NATIVE_EDIT_HARDLINE}};
    litryn_inspection_region regions[3];
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_native_edit_cell *c = &cells[2 * i];
        regions[i] =
            (litryn_inspection_region){.left = c->left,
                                       .top = c->top,
                                       .right = c->right,
                                       .bottom = c->bottom,
                                       .line = (litryn_u32)(i),
                                       .cluster = c->cluster,
                                       .kind = i ? LITRYN_INSPECTION_BLANK : LITRYN_INSPECTION_CELL,
                                       .ordinary = true,
                                       .direct_source = true,
                                       .edit_state = LITRYN_INSPECTION_EDIT_TARGET};
    }
    const litryn_inspection_descriptors d = {.identity = id,
                                             .pages = 1,
                                             .lines = 3,
                                             .clusters = 1,
                                             .regions = regions,
                                             .region_count = 3,
                                             .edit_target_count = 1,
                                             .page_boxes = &page};
    const litryn_native_edit_descriptors e = {.identity = id,
                                              .pages = 1,
                                              .lines = 3,
                                              .clusters = 1,
                                              .targets = 1,
                                              .cells = cells,
                                              .count = 5,
                                              .page_boxes = &page};
    const litryn_inspection_limits il = {1000, 1000000, 10, 10000, 100, 100, false, false, 0};
    const litryn_native_edit_limits el = {100,    1000, 1000, 1000000, 10000, 100,
                                          100000, 100,  100,  100,     false, false};
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    litryn_native_inspection *inspection = NULL, *detached = NULL;
    litryn_native_edit *edit = NULL, *reader = NULL;
    CHECK(litryn_native_inspection_create(a, &d, il, &inspection) == LITRYN_OK &&
          litryn_native_edit_create(a, &e, el, &edit) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &e, el, edit, id));
    litryn_vector packet;
    CHECK(litryn_native_inspection_encode(a, inspection, edit, 100000, &packet) == LITRYN_OK);
    unsigned char *wire = packet.data;
    const size_t base = 136 + 64 + 3 * 104;
    CHECK(wire[3] == 16 && packet.length == base + 5 * 96 && wire[base + 2 * 96 + 80] == 0 &&
          wire[base + 2 * 96 + 81] == 2);
    CHECK(litryn_native_inspection_decode(a, wire, packet.length, 100000, il, &detached, &reader) ==
          LITRYN_OK);
    const litryn_native_edit *owners[] = {edit, reader};
    for (size_t owner = 0; owner < 2; ++owner)
    {
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_frame_point(owners[owner], id, 0, SIZE_MAX, 0, 80, 25, &hit) ==
                  LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 4 &&
              hit.stop.logical == 2 && hit.stop.x == 10 && !hit.stop.after);
        CHECK(litryn_native_edit_move(owners[owner], id, 1, LITRYN_NATIVE_EDIT_RIGHT, 20, &hit) ==
                  LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 4);
        CHECK(litryn_native_edit_move(owners[owner], id, 4, LITRYN_NATIVE_EDIT_DOWN, 10, &hit) ==
                  LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 8);
        for (size_t stop = 2; stop < 10; ++stop)
        {
            litryn_native_edit_stop result = {.id = SIZE_MAX};
            const bool valid = stop == 4 || stop == 8;
            CHECK(litryn_native_edit_stop_get(owners[owner], id, stop, &result) ==
                  (valid ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(valid || result.id == SIZE_MAX);
        }
        size_t scratch[5], selected[5], count = 99, work;
        for (unsigned reverse = 0; reverse < 2; ++reverse)
        {
            CHECK(litryn_native_edit_range(owners[owner], id, reverse ? 8 : 0, reverse ? 0 : 8,
                                           (litryn_inspection_scratch){scratch, 5}, selected, 5,
                                           &count, &work) == LITRYN_OK &&
                  count == 2 && selected[0] == 0 && selected[1] == 2);
        }
    }
    /* Source order can disagree with frame paint order. A zero-length stop
     * at the next break's logical start must precede that interval logically. */
    litryn_native_edit_cell reordered[5] = {cells[3], cells[4], cells[0], cells[1], cells[2]};
    const size_t lines[] = {0, 0, 1, 2, 2};
    for (size_t i = 0; i < 5; ++i)
        reordered[i].line = (litryn_u32)(lines[i]);
    const litryn_line_box boxes[] = {
        {10, 30, 90, 40, 0, 2, 0}, {10, 10, 90, 20, 0, 0, 0}, {10, 20, 90, 30, 0, 1, 0}};
    litryn_native_edit_descriptors reordered_e = e;
    reordered_e.cells = reordered;
    reordered_e.framed = true;
    reordered_e.line_boxes = boxes;
    litryn_native_edit *ordered = NULL;
    CHECK(litryn_native_edit_create(a, &reordered_e, el, &ordered) == LITRYN_OK);
    size_t scratch[5], selected[5], count, work;
    CHECK(litryn_native_edit_range(ordered, id, 4, 2, (litryn_inspection_scratch){scratch, 5},
                                   selected, 5, &count, &work) == LITRYN_OK &&
          count == 2 && selected[0] == 2 && selected[1] == 4);
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_move(ordered, id, 5, LITRYN_NATIVE_EDIT_RIGHT, 10, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 8);
    CHECK(litryn_native_edit_move(ordered, id, 8, LITRYN_NATIVE_EDIT_RIGHT, 10, &h) == LITRYN_OK &&
          h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.id == 2);
    litryn_native_edit_destroy(ordered);
    const size_t offsets[] = {3,
                              base + 2 * 96 + 24,
                              base + 2 * 96 + 40,
                              base + 2 * 96 + 48,
                              base + 2 * 96 + 80,
                              base + 2 * 96 + 81};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i)
    {
        const size_t at = offsets[i], live = memory.live_count;
        const unsigned char saved = wire[at];
        wire[at] = i == 0 ? 11 : i == 1 ? 0 : i == 5 ? 0 : (unsigned char)(saved ^ 1u);
        litryn_native_inspection *unchanged = detached;
        litryn_native_edit *same = reader;
        CHECK(litryn_native_inspection_decode(a, wire, packet.length, 100000, il, &unchanged,
                                              &same) != LITRYN_OK &&
              unchanged == detached && same == reader && memory.live_count == live);
        wire[at] = saved;
    }
    const size_t first = memory.attempts;
    litryn_native_inspection *temporary = NULL;
    litryn_native_edit *temporary_edit = NULL;
    CHECK(litryn_native_inspection_decode(a, wire, packet.length, 100000, il, &temporary,
                                          &temporary_edit) == LITRYN_OK);
    const size_t attempts = memory.attempts - first;
    litryn_native_inspection_destroy(temporary);
    litryn_native_edit_destroy(temporary_edit);
    const size_t live = memory.live_count;
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        temporary = detached;
        temporary_edit = reader;
        CHECK(litryn_native_inspection_decode(a, wire, packet.length, 100000, il, &temporary,
                                              &temporary_edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
              temporary == detached && temporary_edit == reader && memory.live_count == live);
    }
    memory.fail_on_attempt = 0;
    litryn_native_edit_destroy(reader);
    litryn_native_inspection_destroy(detached);
    litryn_vector_destroy(&packet);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(inspection);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS empty hard-line native stops, navigation, range coverage, packet12 and failure "
         "atomicity");
    return 0;
}
#endif
