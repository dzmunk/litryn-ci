#include "test_page_boxes.h"
#ifndef LITRYN_TEST_NATIVE_CROSS_RANGE_H
#define LITRYN_TEST_NATIVE_CROSS_RANGE_H

static int cross_range_locality(void)
{
    const size_t groups[] = {1, 32, 1024};
    for (size_t row = 0; row < 3; ++row)
    {
        const size_t n = 2 * groups[row];
        test_allocator_state memory = {0};
        litryn_allocator allocator = test_allocator_make(&memory);
        litryn_native_edit_cell *cells = NULL;
        CHECK(litryn_allocate(allocator, n * sizeof(*cells), _Alignof(litryn_native_edit_cell),
                              (void **)&cells) == LITRYN_OK);
        for (size_t i = 0; i < n; ++i)
            cells[i] = (litryn_native_edit_cell){.target = i,
                                                 .navigation_group = i / 2,
                                                 .page = 0,
                                                 .line = 0,
                                                 .cluster = i,
                                                 .start = i,
                                                 .length = 1,
                                                 .left = (litryn_i64)i * 10,
                                                 .right = (litryn_i64)i * 10 + 10,
                                                 .top = 0,
                                                 .bottom = 10,
                                                 .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
        const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
        litryn_page_box boxes_d[1];
        test_page_boxes(boxes_d, 1);
        const litryn_native_edit_descriptors d = {id, n,       1,     1,    n,    cells,
                                                  n,  boxes_d, false, NULL, NULL, NULL};
        const litryn_native_edit_limits limits = {n,        n * 2, n, 64000000, 100000, 10000,
                                                  64000000, 1,     1, 1,        false,  false};
        litryn_native_edit *owner = NULL;
        CHECK(litryn_native_edit_create(allocator, &d, limits, &owner) == LITRYN_OK);
        size_t scratch[2];
        size_t ids[2];
        size_t count;
        size_t work;
        const size_t before = memory.attempts;
        CHECK(litryn_native_edit_range(owner, id, 0, 3, (litryn_inspection_scratch){scratch, 2},
                                       ids, 2, &count, &work) == LITRYN_OK &&
              count == 2 && ids[0] == 0 && ids[1] == 1);
        CHECK(memory.attempts == before && work <= 16);
        printf("cross-range locality groups=%zu visits=%zu selected=2 allocations=0\n", groups[row],
               work);
        if (groups[row] > 1)
        {
            /* A focus in another story clamps to the anchor's story's end toward it, its last
             * stop when the focus comes after, its first when before; within it, the focus. */
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_clamp(owner, id, 0, 7, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 3);
            CHECK(litryn_native_edit_clamp(owner, id, 5, 0, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 4);
            CHECK(litryn_native_edit_clamp(owner, id, 0, 2, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2);
            CHECK(memory.attempts == before);
        }
        litryn_native_edit_destroy(owner);
        litryn_deallocate(allocator, cells, n * sizeof(*cells), _Alignof(litryn_native_edit_cell));
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return 0;
}

/* Oracle scans descriptors, independently of all retained native indexes. */
static int cross_range_oracle(const char *filename, const char *answers)
{
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_native_edit_cell cells[] = {{.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 0,
                                        .start = 0,
                                        .length = 2,
                                        .left = 0,
                                        .top = 0,
                                        .right = 20,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 1,
                                        .start = 2,
                                        .length = 2,
                                        .left = 20,
                                        .top = 0,
                                        .right = 40,
                                        .bottom = 10,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 2,
                                        .start = 4,
                                        .length = 1,
                                        .left = 0,
                                        .top = 20,
                                        .right = 0,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = true,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 2,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 3,
                                        .start = 5,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 3,
                                        .page = 0,
                                        .line = 2,
                                        .cluster = SIZE_MAX,
                                        .start = 7,
                                        .length = 0,
                                        .left = 0,
                                        .top = 40,
                                        .right = 100,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 4,
                                        .page = 1,
                                        .line = 3,
                                        .cluster = SIZE_MAX,
                                        .start = 7,
                                        .length = 0,
                                        .left = 0,
                                        .top = 0,
                                        .right = 100,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 5,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 4,
                                        .start = 7,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 6,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 5,
                                        .start = 10,
                                        .length = 2,
                                        .left = 40,
                                        .top = 20,
                                        .right = 60,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 7,
                                        .page = 1,
                                        .line = 5,
                                        .cluster = 6,
                                        .start = 12,
                                        .length = 1,
                                        .left = 0,
                                        .top = 40,
                                        .right = 20,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 8,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 8,
                                        .page = 2,
                                        .line = 6,
                                        .cluster = SIZE_MAX,
                                        .start = 13,
                                        .length = 0,
                                        .left = 20,
                                        .top = 0,
                                        .right = 100,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 9,
                                        .page = 2,
                                        .line = 7,
                                        .cluster = 7,
                                        .start = 13,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 7,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0}};
    const size_t count = sizeof(cells) / sizeof(cells[0]);
    litryn_page_box boxes_d[3];
    test_page_boxes(boxes_d, 3);
    const litryn_native_edit_descriptors d = {id,    10,      3,     8,    8,    cells,
                                              count, boxes_d, false, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {20,     100, 100, 1000000, 10000, 100,
                                              100000, 20,  20,  20,      false, false};
    test_allocator_state memory = {0};
    litryn_native_edit *owner = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &owner) == LITRYN_OK);
    CHECK(!deferred_index(litryn_allocator_system(), &d, limits, owner, id));
    const size_t allocations = memory.attempts;
    FILE *rows = answers ? fopen(answers, "w") : NULL;
    CHECK(!answers || rows);
    size_t cases = 0;
    size_t maximum = 0;
    size_t maximum_anchor = 0;
    size_t maximum_focus = 0;
    for (size_t a = 0; a < count * 2; ++a)
        for (size_t b = 0; b < count * 2; ++b)
        {
            const litryn_native_edit_cell *ac = &cells[a / 2];
            const litryn_native_edit_cell *bc = &cells[b / 2];
            if (ac->target == bc->target)
                continue; /* Existing same-target oracle remains separate. */
            /* A text's two stops, or an empty line's one. */
            const bool blanks[2] = {ac->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                    bc->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH};
            bool valid = (blanks[0] ? a % 2 == 0 : ac->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER) &&
                         (blanks[1] ? b % 2 == 0 : bc->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER) &&
                         !ac->suppressed && !bc->suppressed &&
                         ac->navigation_group == bc->navigation_group;
            size_t lo = ac->start + (((a % 2 != 0) != ac->rtl) ? ac->length : 0);
            size_t hi = bc->start + (((b % 2 != 0) != bc->rtl) ? bc->length : 0);
            size_t first_line = ac->line;
            size_t last_line = bc->line;
            size_t first_cell = a / 2;
            if (lo > hi || (lo == hi && (blanks[0] || blanks[1]) && first_line > last_line))
            {
                first_cell = b / 2;
                size_t t = lo;
                lo = hi;
                hi = t;
                t = first_line;
                first_line = last_line;
                last_line = t;
            }
            valid = valid && (lo < hi || blanks[0] || blanks[1]);
            size_t expected[32];
            size_t n = 0;
            size_t scratch[32];
            size_t actual[32];
            size_t got = 999;
            size_t visits = 999;
            /* This fixture's producer order is also logical order; ties are distinct blank lines.
             * The empty line a range starts at is in it, the one it ends at is not. */
            if (valid)
                for (size_t i = 0; i < count; ++i)
                {
                    const litryn_native_edit_cell *c = &cells[i];
                    if (c->navigation_group != ac->navigation_group || c->suppressed ||
                        c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP)
                        continue;
                    if (c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH)
                    {
                        if (c->start < lo || c->start > hi ||
                            (c->start == lo && c->line <= first_line && i != first_cell) ||
                            (c->start == hi && c->line >= last_line))
                            continue;
                    }
                    else if (c->start >= hi || c->start + c->length <= lo)
                        continue;
                    expected[n++] = i;
                }
            for (size_t i = 0; i < 32; ++i)
                actual[i] = 777;
            litryn_result status =
                litryn_native_edit_range(owner, id, a, b, (litryn_inspection_scratch){scratch, 32},
                                         actual, 32, &got, &visits);
            CHECK(status == (valid ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
            if (valid)
            {
                CHECK(got == n && (!n || !memcmp(actual, expected, n * sizeof(size_t))));
                if (visits > maximum)
                {
                    maximum = visits;
                    maximum_anchor = a;
                    maximum_focus = b;
                }
            }
            else
                CHECK(got == 999 && visits == 999 && actual[0] == 777);
            if (rows)
            {
                /* What a page's reader answers: the range to where the focus clamps. */
                litryn_native_edit_hit end;
                const litryn_result clamped = litryn_native_edit_clamp(owner, id, a, b, &end);
                CHECK(!valid || (clamped == LITRYN_OK && end.stop.id == b));
                status = clamped == LITRYN_OK
                             ? litryn_native_edit_range(owner, id, a, end.stop.id,
                                                        (litryn_inspection_scratch){scratch, 32},
                                                        actual, 32, &got, &visits)
                             : clamped;
                const size_t answered = status == LITRYN_OK ? got : 0;
                fprintf(rows, "%zu %zu %u %zu %zu", a, b, (unsigned)status, answered,
                        status == LITRYN_OK ? visits + end.visits : 0);
                for (size_t i = 0; i < answered; ++i)
                    fprintf(rows, " %zu", actual[i]);
                fputc('\n', rows);
            }
            ++cases;
        }
    CHECK(memory.attempts == allocations);
    if (rows)
        CHECK(!fclose(rows));
    for (size_t fail = 1; fail <= allocations; ++fail)
    {
        test_allocator_state m = {.fail_on_attempt = fail};
        litryn_native_edit *candidate = owner;
        CHECK(litryn_native_edit_create(test_allocator_make(&m), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == owner && !m.live_count);
        m.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&m), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!m.live_count && !m.metadata_error);
    }
    for (unsigned axis = 0; axis < 2; ++axis)
        for (int delta = -1; delta <= 1; ++delta)
        {
            litryn_native_edit_limits l = limits;
            size_t required =
                axis ? litryn_native_edit_construction(owner) : litryn_native_edit_storage(owner);
            size_t bound = delta < 0 ? required - 1 : required + (size_t)delta;
            if (axis)
                l.construction_visits = bound;
            else
                l.storage_bytes = bound;
            litryn_native_edit *candidate = owner;
            litryn_result status =
                litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate);
            if (delta < 0)
                CHECK(status == LITRYN_ERROR_LIMIT && candidate == owner);
            else
            {
                CHECK(status == LITRYN_OK);
                litryn_native_edit_destroy(candidate);
            }
        }
    for (size_t limit = maximum - 1; limit <= maximum + 1; ++limit)
    {
        litryn_native_edit_limits l = limits;
        l.visits = limit;
        litryn_native_edit *candidate = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate) ==
              LITRYN_OK);
        size_t out[32];
        size_t scratch[32];
        size_t n = 999;
        size_t w = 999;
        out[0] = 777;
        litryn_result status =
            litryn_native_edit_range(candidate, id, maximum_anchor, maximum_focus,
                                     (litryn_inspection_scratch){scratch, 32}, out, 32, &n, &w);
        if (limit < maximum)
            CHECK(status == LITRYN_ERROR_LIMIT && n == 999 && w == 999 && out[0] == 777);
        else
            CHECK(status == LITRYN_OK && w == maximum);
        litryn_native_edit_destroy(candidate);
    }
    litryn_inspection_region regions[11];
    size_t contributors[11] = {0};
    size_t nr = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell *c = &cells[i];
        if (c->suppressed)
            continue;
        regions[nr] = (litryn_inspection_region){
            .left = c->left,
            .right = c->right,
            .top = c->top,
            .bottom = c->bottom,
            .page = (litryn_u32)(c->page),
            .line = (litryn_u32)(c->line),
            .cluster = c->cluster,
            .first_contributor = (litryn_u32)(nr),
            .contributor_count = 1,
            .kind = c->kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH ? LITRYN_INSPECTION_BLANK
                    : c->kind == LITRYN_NATIVE_EDIT_VACANT_GAP    ? LITRYN_INSPECTION_GAP
                                                                  : LITRYN_INSPECTION_CELL,
            .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
            .edit_target = c->target};
        ++nr;
    }
    const litryn_inspection_component component = {SIZE_MAX, 1};
    const litryn_inspection_descriptors desc = {
        id, 3, 8, 8, &component, 1, regions, nr, contributors, nr, 10, .page_boxes = d.page_boxes};
    const litryn_inspection_limits il = {100, 1000000, 100, 100000, 100, 100, false, false, 0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_inspection *decoded = NULL;
    litryn_native_edit *edit = NULL;
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_create(test_allocator_make(&memory), &desc, il, &inspection) ==
          LITRYN_OK);
    CHECK(litryn_native_inspection_encode(test_allocator_make(&memory), inspection, owner, 1000000,
                                          &packet) == LITRYN_OK);
    CHECK(litryn_native_inspection_decode(test_allocator_make(&memory), packet.data, packet.length,
                                          1000000, il, &decoded, &edit) == LITRYN_OK);
    if (filename)
    {
        FILE *f = fopen(filename, "wb");
        CHECK(f && fwrite(packet.data, 1, packet.length, f) == packet.length && !fclose(f));
    }
    printf("cross-target ranges: %zu independent cases, %zu allocation sites, %zu storage bytes, "
           "%zu max query visits, zero query allocations\n",
           cases, allocations, litryn_native_edit_storage(owner), maximum);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(inspection);
    litryn_native_edit_destroy(owner);
    CHECK(!memory.live_count && !memory.metadata_error);
    return 0;
}
#endif
