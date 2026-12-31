#include "native_inspection.h"
#include "native_inspection_packet.h"
#include "native_packet_internal.h"
#include "test.h"
#include "test_inspection_read.h"
#include "test_page_boxes.h"
#include <math.h>
#include <string.h>

/* Both readers associate whole lines. A blank line can have a turned caret even
 * though the region against which it is checked is upright and holds no target. */
static bool packet_records(void)
{
    const litryn_inspection_region blank = {
        .cluster = SIZE_MAX, .kind = LITRYN_INSPECTION_BLANK, .right = 10, .bottom = 1};
    const litryn_native_edit_cell line = {
        .cluster = SIZE_MAX, .kind = LITRYN_NATIVE_EDIT_HARDLINE, .bent = true, .bottom = 10};
    const litryn_i64 unit = INT64_C(1) << 32;
    const litryn_native_edit_bend turn = {.axes = {0, unit, -unit, 0}};
    CHECK(litryn_packet_associate(NULL, 0, NULL, NULL, 0) == LITRYN_OK);
    CHECK(litryn_packet_associate(&blank, 1, &line, &turn, 1) == LITRYN_OK);
    CHECK(litryn_packet_associate(NULL, 1, NULL, NULL, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_packet_associate(&blank, 1, NULL, &turn, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_packet_associate(&blank, 1, &line, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

static bool queries(const char *packet_path)
{
    size_t contributors[] = {1, 2, 3, 0, 3, 0};
    litryn_inspection_region r[] = {{.left = -10,
                                     .top = 0,
                                     .right = 0,
                                     .bottom = 10,
                                     .kind = LITRYN_INSPECTION_CELL,
                                     .ordinary = true},
                                    {.left = 0,
                                     .top = 0,
                                     .right = 10,
                                     .bottom = 10,
                                     .first_contributor = 0,
                                     .contributor_count = 1,
                                     .kind = LITRYN_INSPECTION_CELL},
                                    {.left = 10,
                                     .top = 0,
                                     .right = 20,
                                     .bottom = 10,
                                     .first_contributor = 1,
                                     .contributor_count = 1,
                                     .kind = LITRYN_INSPECTION_CELL},
                                    {.left = 20,
                                     .top = 0,
                                     .right = 30,
                                     .bottom = 10,
                                     .first_contributor = 2,
                                     .contributor_count = 1,
                                     .kind = LITRYN_INSPECTION_CELL},
                                    {.left = 8,
                                     .top = -2,
                                     .right = 12,
                                     .bottom = 3,
                                     .first_contributor = 3,
                                     .contributor_count = 2,
                                     .kind = LITRYN_INSPECTION_OUTLINE},
                                    {.left = 0,
                                     .top = 12,
                                     .right = 10,
                                     .bottom = 20,
                                     .first_contributor = 5,
                                     .contributor_count = 1,
                                     .kind = LITRYN_INSPECTION_CELL,
                                     .ordinary = true},
                                    {.left = 0,
                                     .top = 0,
                                     .right = 10,
                                     .bottom = 10,
                                     .page = 1,
                                     .line = 1,
                                     .cluster = 1,
                                     .first_contributor = 6,
                                     .kind = LITRYN_INSPECTION_CELL,
                                     .ordinary = true}};
    r[1].edit_state = LITRYN_INSPECTION_EDIT_TARGET;
    r[2].edit_state = LITRYN_INSPECTION_EDIT_TARGET;
    r[2].edit_target = 1;
    r[3].stands_in = r[5].stands_in = true;
    litryn_page_box boxes[2];
    test_page_boxes(boxes, 2);
    litryn_inspection_descriptors d = {.edit_target_count = 2,
                                       .identity = {UINT64_MAX, 22, 33, 44, 55, 66},
                                       .pages = 2,
                                       .lines = 2,
                                       .clusters = 2,
                                       .component_count = 5,
                                       .regions = r,
                                       .region_count = 7,
                                       .contributors = contributors,
                                       .contributor_count = 6,
                                       .page_boxes = boxes};
    litryn_inspection_limits limits = {1000, 100000, 10000, 10, 10, false, false, 0};
    test_allocator_state a = {0};
    litryn_native_inspection *v = NULL;
    CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &v) == LITRYN_OK);
    {
        /* Without the bounding tree: the same descriptors, nearest points and page bounds; hits
         * refuse; less storage. */
        litryn_inspection_limits treeless = limits;
        treeless.without_hits = true;
        test_allocator_state t = {0};
        litryn_native_inspection *u = NULL;
        CHECK(litryn_native_inspection_create(test_allocator_make(&t), &d, treeless, &u) ==
              LITRYN_OK);
        for (size_t i = 1; i <= t.attempts; ++i)
        {
            test_allocator_state fail = {.fail_on_attempt = i};
            litryn_native_inspection *candidate = u;
            CHECK(litryn_native_inspection_create(test_allocator_make(&fail), &d, treeless,
                                                  &candidate) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate == u && !fail.live_count);
        }
        litryn_inspection_view dv, du;
        litryn_inspection_work wv, wu;
        CHECK(litryn_native_inspection_get(v, &dv, &wv) == LITRYN_OK &&
              litryn_native_inspection_get(u, &du, &wu) == LITRYN_OK &&
              du.region_count == dv.region_count && test_regions_equal(u, v, dv.region_count) &&
              wu.storage_bytes < wv.storage_bytes);
        for (size_t p = 0; p < 3; ++p)
        {
            for (litryn_i64 y = -4; y < 23; y += 3)
                for (litryn_i64 x = -12; x < 33; x += 3)
                {
                    litryn_i64 ax = 0, ay = 0, bx = 0, by = 0;
                    bool af = false, bf = false;
                    size_t aw = 0, bw = 0;
                    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, p, x, y,
                                                                 NULL, &ax, &ay, &af, &aw) ==
                              litryn_native_inspection_frame_nearest(u, d.identity, SIZE_MAX, p, x,
                                                                     y, NULL, &bx, &by, &bf, &bw) &&
                          ax == bx && ay == by && af == bf);
                }
            litryn_inspection_region rv = {0}, ru = {0};
            bool pv = false, pu = false;
            CHECK(litryn_native_inspection_page_bounds(v, d.identity, p, &rv, &pv) ==
                      litryn_native_inspection_page_bounds(u, d.identity, p, &ru, &pu) &&
                  pv == pu &&
                  (!pv || (rv.left == ru.left && rv.top == ru.top && rv.right == ru.right &&
                           rv.bottom == ru.bottom)));
        }
        size_t scratch_u[16], out_u[16];
        litryn_inspection_hit refused;
        CHECK(litryn_native_inspection_hit(u, d.identity, 0, 0, 0,
                                           (litryn_inspection_scratch){scratch_u, 16}, out_u, 16,
                                           &refused) == LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_native_inspection_destroy(u);
        CHECK(!t.live_count);
    }
    /* Blank-paper routing is only a point proposal. Recheck the entire union;
     * read-only regions must never be skipped to reach a writable neighbour. */
    litryn_i64 nx = 0;
    litryn_i64 ny = 0;
    bool found = false;
    size_t nearest_work = 0;
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 0, 100, 5, NULL, &nx, &ny,
                                                 &found, &nearest_work) == LITRYN_OK);
    size_t on_page = 0; /* What it reads: its page's regions, however many others there are. */
    for (size_t i = 0; i < d.region_count; ++i)
    {
        on_page += d.regions[i].page == 0;
    }
    CHECK(found && nx == 29 && ny == 5 && nearest_work == on_page && on_page < d.region_count);
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 0, INT64_MAX, INT64_MIN,
                                                 NULL, &nx, &ny, &found,
                                                 &nearest_work) == LITRYN_OK);
    CHECK(found && nx == 11 && ny == -2);
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 1, 100, 5, NULL, &nx, &ny,
                                                 &found, &nearest_work) == LITRYN_OK);
    CHECK(found && nx == 9 && ny == 5); /* ordinary, no edit target on this page */
    const litryn_i64 saved_x = nx;
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 2, 0, 0, NULL, &nx, &ny,
                                                 &found,
                                                 &nearest_work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          nx == saved_x);
    size_t attempts = a.attempts;
    size_t live = a.live_count;
    size_t scratch[16];
    size_t out[16];
    for (size_t p = 0; p < 2; ++p)
        for (int y = -4; y < 23; ++y)
            for (int x = -12; x < 33; ++x)
            {
                bool ordinary = false, matched = false, expected[5] = {false};
                unsigned suppliers = 0;
                for (size_t j = 0; j < 7; ++j)
                    if (r[j].page == p && x >= r[j].left && x < r[j].right && y >= r[j].top &&
                        y < r[j].bottom)
                    {
                        suppliers |= j == 1 ? 1u : j == 2 ? 2u : 4u;
                        matched = true;
                        ordinary |= r[j].ordinary;
                        for (size_t k = 0; k < r[j].contributor_count; ++k)
                            expected[contributors[r[j].first_contributor + k]] = true;
                    }
                size_t n = 0;
                for (size_t j = 0; j < 5; ++j)
                    if (expected[j])
                        ++n;
                litryn_inspection_hit hit;
                CHECK(litryn_native_inspection_hit(v, d.identity, p, x, y,
                                                   (litryn_inspection_scratch){scratch, 16}, out,
                                                   16, &hit) == LITRYN_OK);
                CHECK(hit.ordinary == ordinary && hit.count == n && !hit.region_count == !matched);
                CHECK((hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET) ==
                      (suppliers == 1 || suppliers == 2));
                if (hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                    CHECK(hit.edit_target == (suppliers == 1 ? 0u : 1u));
                n = 0;
                for (size_t j = 0; j < 5; ++j)
                    if (expected[j])
                        CHECK(out[n++] == j);
            }
    out[0] = 123;
    litryn_inspection_hit hit = {.count = 123};
    litryn_inspection_hit saved = hit;
    CHECK(litryn_native_inspection_hit(v, d.identity, 0, 9, 1,
                                       (litryn_inspection_scratch){scratch, 1}, out, 16,
                                       &hit) == LITRYN_ERROR_LIMIT &&
          out[0] == 123 && !memcmp(&hit, &saved, sizeof(hit)));
    litryn_inspection_identity wrong = d.identity;
    ++wrong.resources;
    CHECK(litryn_native_inspection_hit(v, wrong, 0, 1, 1, (litryn_inspection_scratch){scratch, 16},
                                       out, 16, &hit) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out[0] == 123);
    CHECK(a.attempts == attempts);
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_encode(test_allocator_make(&a), v, NULL, 10000, &packet) ==
          LITRYN_OK);
    if (packet_path)
    {
        FILE *f = fopen(packet_path, "wb");
        CHECK(f);
        CHECK(fwrite(packet.data, 1, packet.length, f) == packet.length && fclose(f) == 0);
    }
    litryn_native_inspection *decoded = NULL;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          10000, limits, &decoded, NULL) == LITRYN_OK);
    CHECK(litryn_native_inspection_hit(decoded, d.identity, 0, 9, 1,
                                       (litryn_inspection_scratch){scratch, 16}, out, 16,
                                       &hit) == LITRYN_OK &&
          hit.count == 3 && out[0] == 0 && out[1] == 1 && out[2] == 3);
    {
        /* Deferred: hits refuse until prepared, a prepare refused at any allocation leaves them
         * refusing, and prepared they answer exactly as the eager decode does. */
        litryn_inspection_limits deferred = limits;
        deferred.without_hits = deferred.deferred = true;
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state fm = {0};
            litryn_native_inspection *lazy = NULL;
            CHECK(litryn_native_inspection_decode(test_allocator_make(&fm), packet.data,
                                                  packet.length, 10000, deferred, &lazy,
                                                  NULL) == LITRYN_OK);
            CHECK(litryn_native_inspection_hit(lazy, d.identity, 0, 9, 1,
                                               (litryn_inspection_scratch){scratch, 16}, out, 16,
                                               &hit) == LITRYN_ERROR_INVALID_ARGUMENT);
            fm.fail_on_attempt = fm.attempts + fail;
            const litryn_result prepared = litryn_native_inspection_prepare(lazy);
            fm.fail_on_attempt = 0;
            CHECK(prepared == LITRYN_OK || prepared == LITRYN_ERROR_OUT_OF_MEMORY);
            if (prepared != LITRYN_OK)
            {
                CHECK(litryn_native_inspection_hit(lazy, d.identity, 0, 9, 1,
                                                   (litryn_inspection_scratch){scratch, 16}, out,
                                                   16, &hit) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(litryn_native_inspection_prepare(lazy) == LITRYN_OK);
            }
            CHECK(litryn_native_inspection_prepare(lazy) == LITRYN_OK);
            litryn_inspection_view shown;
            litryn_inspection_work work;
            CHECK(litryn_native_inspection_get(decoded, &shown, &work) == LITRYN_OK);
            for (size_t page = 0; page < shown.pages; ++page)
            {
                for (litryn_i64 x = -2; x <= 40; ++x)
                {
                    for (litryn_i64 y = -2; y <= 40; ++y)
                    {
                        size_t mine[16];
                        size_t theirs[16];
                        litryn_inspection_hit a_hit = {0};
                        litryn_inspection_hit b_hit = {0};
                        const litryn_result ra = litryn_native_inspection_hit(
                            decoded, d.identity, page, x, y,
                            (litryn_inspection_scratch){scratch, 16}, mine, 16, &a_hit);
                        const litryn_result rb = litryn_native_inspection_hit(
                            lazy, d.identity, page, x, y, (litryn_inspection_scratch){scratch, 16},
                            theirs, 16, &b_hit);
                        CHECK(ra == rb);
                        CHECK(ra != LITRYN_OK ||
                              (a_hit.count == b_hit.count && a_hit.visits == b_hit.visits &&
                               a_hit.first_region == b_hit.first_region &&
                               a_hit.region_count == b_hit.region_count &&
                               a_hit.edit_state == b_hit.edit_state &&
                               a_hit.edit_target == b_hit.edit_target &&
                               !memcmp(mine, theirs, a_hit.count * sizeof(size_t))));
                    }
                }
            }
            litryn_native_inspection_destroy(lazy);
            CHECK(!fm.live_count && !fm.metadata_error);
            if (prepared == LITRYN_OK)
            {
                break;
            }
        }
    }
    for (size_t length = 0; length < packet.length; ++length)
    {
        litryn_native_inspection *sentinel = decoded;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, length, 10000,
                                              limits, &sentinel, NULL) != LITRYN_OK &&
              sentinel == decoded);
    }
    unsigned char *wire = packet.data;
    const unsigned char magic[] = {'L', 'N', 'I', 18, 'L', 'E', 0, 0};
    CHECK(memcmp(wire, magic, sizeof(magic)) == 0);
    wire[3] = 9;
    litryn_native_inspection *sentinel = decoded;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          10000, limits, &sentinel,
                                          NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == decoded);
    wire[3] = 17;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          10000, limits, &sentinel,
                                          NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == decoded);
    wire[3] = 18;
    /* Wire flags, range and narrowing failures never replace a view. */
    const size_t offsets[] = {0,        4,        8,        16,       64,       72,       80,
                              88,       96,       104,      112,      120,      128,      136,
                              144,      152,      160,      168,      176,      184,      192,
                              264 + 24, 264 + 32, 264 + 40, 264 + 48, 264 + 56, 264 + 64, 264 + 72,
                              264 + 80, 264 + 88, 264 + 96};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
    {
        unsigned char saved_bytes[8];
        memcpy(saved_bytes, wire + offsets[i], 8);
        memset(wire + offsets[i], 255, 8);
        sentinel = decoded;
        /* Use zero for an invalid frame identity or paper width. */
        if (offsets[i] == 16 || offsets[i] == 136)
        {
            memset(wire + offsets[i], 0, 8);
        }
        CHECK(litryn_native_inspection_decode(test_allocator_make(&a), wire, packet.length, 10000,
                                              limits, &sentinel, NULL) != LITRYN_OK &&
              sentinel == decoded);
        memcpy(wire + offsets[i], saved_bytes, 8);
    }
    size_t decode_start = a.attempts;
    sentinel = NULL;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), wire, packet.length, 10000,
                                          limits, &sentinel, NULL) == LITRYN_OK);
    size_t decode_allocations = a.attempts - decode_start;
    litryn_native_inspection_destroy(sentinel);
    size_t retained = a.live_count;
    for (size_t i = 1; i <= decode_allocations; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        sentinel = decoded;
        CHECK(litryn_native_inspection_decode(test_allocator_make(&a), wire, packet.length, 10000,
                                              limits, &sentinel,
                                              NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              sentinel == decoded && a.live_count == retained);
        a.fail_on_attempt = 0;
    }
    litryn_inspection_view owned;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(v, &owned, &work) == LITRYN_OK);
    /* A bound and a box for each of 2 pages, 2 lines and 2 clusters, 7 regions, their 6
     * contributors and 2 tree records (one leaf of up to 16 regions). */
    CHECK(work.records == 23);
    for (size_t axis = 0; axis < 2; ++axis)
    {
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_inspection_limits cap = limits;
            if (axis == 0)
            {
                cap.records = work.records - 1 + delta;
            }
            if (axis == 1)
                cap.storage_bytes = work.storage_bytes - 1 + delta;
            sentinel = v;
            litryn_result status =
                litryn_native_inspection_create(test_allocator_make(&a), &d, cap, &sentinel);
            CHECK(status == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (delta)
                litryn_native_inspection_destroy(sentinel);
            else
                CHECK(sentinel == v);
        }
    }
    CHECK(litryn_native_inspection_hit(v, d.identity, 0, 9, 1,
                                       (litryn_inspection_scratch){scratch, 16}, out, 16,
                                       &hit) == LITRYN_OK);
    size_t hit_visits = hit.visits;
    for (size_t axis = 0; axis < 2; ++axis)
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_inspection_limits cap = limits;
            if (axis == 0)
                cap.candidates = 2 + delta;
            else
                cap.query_visits = hit_visits - 1 + delta;
            sentinel = NULL;
            CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, cap, &sentinel) ==
                  LITRYN_OK);
            hit = saved;
            out[0] = 123;
            CHECK(litryn_native_inspection_hit(sentinel, d.identity, 0, 9, 1,
                                               (litryn_inspection_scratch){scratch, 16}, out, 16,
                                               &hit) == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (!delta)
                CHECK(out[0] == 123 && !memcmp(&hit, &saved, sizeof(hit)));
            litryn_native_inspection_destroy(sentinel);
        }
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(decoded);
    CHECK(a.live_count == live);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        a.fail_on_attempt = a.attempts + fail;
        litryn_native_inspection *next = v;
        CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &next) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              next == v && a.live_count == live);
        a.fail_on_attempt = 0;
        CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &next) ==
              LITRYN_OK);
        litryn_native_inspection_destroy(next);
    }
    d.component_count = 3; /* One less than the last a region names. */
    litryn_native_inspection *next = v;
    CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &next) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          next == v);
    memset(r, 0, sizeof(r));
    memset(contributors, 0, sizeof(contributors));
    CHECK(litryn_native_inspection_hit(v, d.identity, 0, 3, 5,
                                       (litryn_inspection_scratch){scratch, 16}, out, 16,
                                       &hit) == LITRYN_OK &&
          !hit.ordinary && hit.count == 1 && out[0] == 1);
    litryn_native_inspection_destroy(v);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_i64 coordinate = 123;
    CHECK(litryn_native_inspection_coordinate(0.5, &coordinate) == LITRYN_OK &&
          coordinate == INT64_C(2147483648));
    CHECK(litryn_native_inspection_coordinate(NAN, &coordinate) == LITRYN_ERROR_LIMIT &&
          coordinate == INT64_C(2147483648));
    CHECK(litryn_native_inspection_coordinate(2147483648.0, &coordinate) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_native_inspection_coordinate(0.5 / 4294967296.0, &coordinate) == LITRYN_OK &&
          coordinate == 1);
    CHECK(litryn_native_inspection_coordinate(-0.5 / 4294967296.0, &coordinate) == LITRYN_OK &&
          coordinate == -1);
    CHECK(litryn_native_inspection_coordinate((0.5 - 0x1p-54) / 4294967296.0, &coordinate) ==
              LITRYN_OK &&
          coordinate == 0);
    CHECK(litryn_native_inspection_coordinate(-2147483648.0, &coordinate) == LITRYN_OK &&
          coordinate == INT64_MIN);
    puts("native inspection: 2430 exhaustive points, the nearest components, atomic queries and "
         "allocation retries");
    return true;
}

static bool locality(void)
{
    const size_t sizes[] = {1, 16, 256, 4096};
    for (size_t sample = 0; sample < 4; ++sample)
    {
        size_t n = sizes[sample];
        test_allocator_state a = {0};
        litryn_allocator allocator = test_allocator_make(&a);
        litryn_vector regions = {0};
        CHECK(litryn_vector_init(&regions, allocator, sizeof(litryn_inspection_region),
                                 _Alignof(litryn_inspection_region)) == LITRYN_OK);
        for (size_t i = 0; i < n; ++i)
        {
            /* Equal overlapping coordinates on unrelated pages must not force a
             * scan of their components/regions. Signed positions stay exact. */
            litryn_inspection_region r = {.left = -10,
                                          .right = 10,
                                          .top = -20,
                                          .bottom = 20,
                                          .page = (litryn_u32)(i),
                                          .line = (litryn_u32)(i),
                                          .cluster = i,
                                          .kind = LITRYN_INSPECTION_OUTLINE,
                                          .ordinary = true};
            CHECK(litryn_vector_append(&regions, &r, 1) == LITRYN_OK);
        }
        litryn_page_box boxes[4096];
        test_page_boxes(boxes, n);
        litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                           .pages = n,
                                           .lines = n,
                                           .clusters = n,
                                           .regions = regions.data,
                                           .region_count = n,
                                           .page_boxes = boxes};
        litryn_native_inspection *v = NULL;
        CHECK(litryn_native_inspection_create(
                  allocator, &d,
                  (litryn_inspection_limits){100000, 16000000, 100000, 10, 10, false, false, 0},
                  &v) == LITRYN_OK);
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(v, d.identity, 0, 0, 0, (litryn_inspection_scratch){0},
                                           NULL, 0, &hit) == LITRYN_OK);
        /* A path down the tree (two children a level, eight levels over 4096 regions) and the 16
         * regions of the one leaf it reaches. */
        CHECK(hit.ordinary && !hit.count && hit.region_count == 1 && hit.first_region == 0 &&
              hit.visits <= 33);
        litryn_inspection_work work;
        litryn_inspection_view copy;
        CHECK(litryn_native_inspection_get(v, &copy, &work) == LITRYN_OK);
        printf("inspection locality pages=%zu regions=%zu query_visits=%zu retained=%zu "
               "construction_records=%zu\n",
               n, n, hit.visits, work.storage_bytes, work.visits);
        litryn_native_inspection_destroy(v);
        litryn_vector_destroy(&regions);
        CHECK(!a.live_count && !a.metadata_error);
    }
    return true;
}

static bool direct_source_regions(void)
{
    litryn_page_box page;
    test_page_boxes(&page, 1);
    litryn_inspection_region regions[2] = {{.left = 0,
                                            .top = 0,
                                            .right = 10,
                                            .bottom = 10,
                                            .kind = LITRYN_INSPECTION_CELL,
                                            .ordinary = true,
                                            .direct_source = true,
                                            .edit_state = LITRYN_INSPECTION_EDIT_TARGET}};
    litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                       .pages = 1,
                                       .lines = 1,
                                       .clusters = 1,
                                       .regions = regions,
                                       .region_count = 1,
                                       .edit_target_count = 1,
                                       .page_boxes = &page};
    const litryn_inspection_limits limits = {100, 100000, 100, 10, 10, false, false, 0};
    litryn_native_inspection *owner = NULL;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &owner) ==
          LITRYN_OK);
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(owner, d.identity, 0, 5, 5, (litryn_inspection_scratch){0},
                                       NULL, 0, &hit) == LITRYN_OK);
    CHECK(hit.ordinary && !hit.count && hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
          hit.edit_target == 0);
    for (unsigned fault = 0; fault < 5; ++fault)
    {
        const litryn_inspection_region good = regions[0];
        if (fault == 0)
            regions[0].ordinary = false;
        if (fault == 1)
            regions[0].layout_generated = true;
        if (fault == 2)
            regions[0].edit_state = LITRYN_INSPECTION_EDIT_READONLY;
        if (fault == 3)
            regions[0].edit_target = 1;
        if (fault == 4)
            regions[0].kind = LITRYN_INSPECTION_GAP;
        litryn_native_inspection *sentinel = owner;
        CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &sentinel) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == owner);
        regions[0] = good;
    }
    litryn_native_inspection_destroy(owner);
    /* Bytes that are no text are a character's: no blank line's, and no hyphen's the layout put
     * in. */
    for (unsigned kind = 0; kind < 3; ++kind)
    {
        const litryn_inspection_region good = regions[0];
        if (kind == 1)
        {
            regions[0].kind = LITRYN_INSPECTION_BLANK;
            regions[0].cluster = SIZE_MAX;
            regions[0].left = page.body_left;
            regions[0].top = page.body_top;
            regions[0].right = page.body_right;
            regions[0].bottom = page.body_bottom;
        }
        if (kind == 2)
        {
            regions[0].layout_generated = true;
            regions[0].direct_source = false;
            regions[0].edit_state = LITRYN_INSPECTION_EDIT_READONLY;
        }
        for (unsigned stands_in = 0; stands_in < 2; ++stands_in)
        {
            regions[0].stands_in = stands_in != 0;
            litryn_native_inspection *made = NULL;
            CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &made) ==
                  (kind && stands_in ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
            litryn_native_inspection_destroy(made);
        }
        regions[0] = good;
    }
    regions[1] = regions[0];
    regions[1].direct_source = false;
    regions[1].edit_state = LITRYN_INSPECTION_EDIT_READONLY;
    d.region_count = 2;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &owner) ==
          LITRYN_OK);
    CHECK(litryn_native_inspection_hit(owner, d.identity, 0, 5, 5, (litryn_inspection_scratch){0},
                                       NULL, 0, &hit) == LITRYN_OK);
    CHECK(hit.edit_state == LITRYN_INSPECTION_EDIT_MIXED);
    litryn_native_inspection_destroy(owner);
    puts("PASS explicit root regions without component contributors, conflicting flags and "
         "conservative readonly overlap");
    return true;
}

/* What the pages show of the text's calls, asked by page: the regions of a run of components, and
 * the components a page has regions of. Against a plain walk of every region, for each run of
 * components and of pages, with the region tree, without it and from a packet; of the pages asked
 * for, one whose components are all others is not read. So for the regions of bytes that are no
 * text, of which a page without one is not read. */
static bool components_by_page(void)
{
    enum
    {
        PAGES = 4,
        COMPONENTS = 7,
        REGIONS = 10
    };

    /* 2 goes on over two pages, 4 has no region and page 2 shows no call. */
    static const struct
    {
        litryn_u32 page, count;
        size_t of[2];
        bool stands_in;
    } rows[REGIONS] = {{0, 1, {0}, true},  {0, 2, {0, 1}, false}, {0, 0, {0}, true},
                       {0, 1, {2}, false}, {1, 1, {2}, false},    {1, 1, {2}, false},
                       {1, 1, {3}, false}, {2, 0, {0}, true},     {3, 2, {3, 6}, false},
                       {3, 1, {5}, true}};

    litryn_inspection_region r[REGIONS];
    size_t contributors[2 * REGIONS];
    size_t used = 0;
    for (size_t i = 0; i < REGIONS; ++i)
    {
        r[i] = (litryn_inspection_region){.left = (litryn_i64)(10 * i),
                                          .right = (litryn_i64)(10 * i + 10),
                                          .bottom = 10,
                                          .page = rows[i].page,
                                          .line = rows[i].page,
                                          .cluster = i,
                                          .first_contributor = (litryn_u32)used,
                                          .contributor_count = rows[i].count,
                                          .kind = LITRYN_INSPECTION_CELL,
                                          .ordinary = !rows[i].count,
                                          .stands_in = rows[i].stands_in};
        for (size_t k = 0; k < rows[i].count; ++k)
        {
            contributors[used++] = rows[i].of[k];
        }
    }
    litryn_page_box boxes[PAGES];
    test_page_boxes(boxes, PAGES);
    const litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                             .pages = PAGES,
                                             .lines = PAGES,
                                             .clusters = REGIONS,
                                             .component_count = COMPONENTS,
                                             .regions = r,
                                             .region_count = REGIONS,
                                             .contributors = contributors,
                                             .contributor_count = used,
                                             .page_boxes = boxes};
    const litryn_inspection_limits limits = {1000, 100000, 1000, 10, REGIONS, false, false, 0};
    litryn_inspection_limits treeless = limits;
    treeless.without_hits = true;
    litryn_inspection_limits deferred = treeless;
    deferred.deferred = true;
    const litryn_allocator a = litryn_allocator_system();
    litryn_native_inspection *v[3] = {NULL};
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_create(a, &d, limits, &v[0]) == LITRYN_OK &&
          litryn_native_inspection_create(a, &d, treeless, &v[1]) == LITRYN_OK &&
          litryn_native_inspection_encode(a, v[0], NULL, 100000, &packet) == LITRYN_OK &&
          litryn_native_inspection_decode(a, packet.data, packet.length, 100000, deferred, &v[2],
                                          NULL) == LITRYN_OK);
    litryn_vector_destroy(&packet);
    size_t scratch[REGIONS];
    size_t out[REGIONS];
    size_t n = 0;
    size_t work = 0;
    const litryn_inspection_scratch space = {scratch, REGIONS};
    for (size_t k = 0; k < 3; ++k)
    {
        for (size_t page = 0; page <= PAGES; ++page)
        {
            for (size_t page_end = page; page_end <= PAGES; ++page_end)
            {
                for (size_t component = 0; component < COMPONENTS; ++component)
                {
                    for (size_t end = component + 1; end <= COMPONENTS; ++end)
                    {
                        size_t expected[REGIONS];
                        size_t found = 0;
                        size_t there = page_end - page;
                        for (size_t i = 0; i < REGIONS; ++i)
                        {
                            const bool on = rows[i].page >= page && rows[i].page < page_end;
                            bool its = false;
                            for (size_t j = 0; j < rows[i].count; ++j)
                            {
                                its |= rows[i].of[j] >= component && rows[i].of[j] < end;
                            }
                            there += on;
                            if (on && its)
                            {
                                expected[found++] = i;
                            }
                        }
                        CHECK(litryn_native_inspection_coverage(v[k], d.identity, component, end,
                                                                page, page_end, space, out, REGIONS,
                                                                &n, &work) == LITRYN_OK &&
                              n == found && !memcmp(out, expected, n * sizeof(*out)) &&
                              work <= there);
                    }
                }
            }
        }
        for (size_t page = 0; page < PAGES; ++page)
        {
            size_t found = 0;
            CHECK(litryn_native_inspection_page_components(v[k], d.identity, page, space, out,
                                                           REGIONS, &n, &work) == LITRYN_OK);
            for (size_t component = 0; component < COMPONENTS; ++component)
            {
                bool shown = false;
                for (size_t i = 0; i < REGIONS; ++i)
                {
                    for (size_t j = 0; j < rows[i].count; ++j)
                    {
                        shown |= rows[i].page == page && rows[i].of[j] == component;
                    }
                }
                CHECK(!shown || (found < n && out[found] == component));
                found += shown;
            }
            CHECK(n == found);
            CHECK(litryn_native_inspection_stand_ins(v[k], d.identity, page, space, out, REGIONS,
                                                     &n, &work) == LITRYN_OK);
            size_t there = 1;
            found = 0;
            for (size_t i = 0; i < REGIONS; ++i)
            {
                if (rows[i].page == page && rows[i].stands_in)
                {
                    CHECK(found < n && out[found] == i);
                    ++found;
                }
                there += rows[i].page == page;
            }
            CHECK(n == found && work <= (found ? there : 1));
        }
        /* The last page alone holds component 6: of the others it reads that they do not. */
        CHECK(litryn_native_inspection_coverage(v[k], d.identity, 6, 7, 0, PAGES, space, out,
                                                REGIONS, &n, &work) == LITRYN_OK &&
              n == 1 && out[0] == 8 && work == PAGES + 2);
    }
    /* A refusal leaves what was there. */
    out[0] = 123;
    n = 456;
    work = 789;
    litryn_inspection_identity wrong = d.identity;
    ++wrong.evaluation;

    const struct
    {
        litryn_inspection_identity identity;
        size_t component, end, page, page_end;
    } refused[] = {{d.identity, 2, 2, 0, 1},
                   {d.identity, 2, COMPONENTS + 1, 0, 1},
                   {d.identity, 2, 3, 2, 1},
                   {d.identity, 2, 3, 0, PAGES + 1},
                   {wrong, 2, 3, 0, 1}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(litryn_native_inspection_coverage(v[0], refused[i].identity, refused[i].component,
                                                refused[i].end, refused[i].page,
                                                refused[i].page_end, space, out, REGIONS, &n,
                                                &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_native_inspection_page_components(v[0], d.identity, PAGES, space, out, REGIONS, &n,
                                                   &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_page_components(v[0], wrong, 0, space, out, REGIONS, &n,
                                                   &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_page_components(v[0], d.identity, 0, space, scratch, REGIONS, &n,
                                                   &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_stand_ins(v[0], d.identity, PAGES, space, out, REGIONS, &n,
                                             &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_stand_ins(v[0], wrong, 0, space, out, REGIONS, &n, &work) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_stand_ins(v[0], d.identity, 0, space, scratch, REGIONS, &n,
                                             &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_native_inspection_coverage(v[0], d.identity, 0, 1, 0, 1, space, scratch, REGIONS,
                                            &n, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Too little room, in the scratch or for the answer; or more than the inspection allows. */
    litryn_native_inspection *few = NULL;
    treeless.coverage = 7;
    CHECK(litryn_native_inspection_create(a, &d, treeless, &few) == LITRYN_OK);
    for (size_t room = 7; room <= 8; ++room)
    {
        const litryn_result expected = room == 8 ? LITRYN_OK : LITRYN_ERROR_LIMIT;
        CHECK(litryn_native_inspection_coverage(few, d.identity, 0, COMPONENTS, 0, PAGES, space,
                                                out, room, &n, &work) == LITRYN_ERROR_LIMIT &&
              out[0] == 123 && n == 456 && work == 789);
        CHECK(litryn_native_inspection_coverage(v[0], d.identity, 0, COMPONENTS, 0, PAGES,
                                                (litryn_inspection_scratch){scratch, room}, out,
                                                room, &n, &work) == expected);
        CHECK(room == 8 ? n == 8 : out[0] == 123 && n == 456 && work == 789);
    }
    n = 456;
    out[0] = 123;
    CHECK(litryn_native_inspection_page_components(v[0], d.identity, 0,
                                                   (litryn_inspection_scratch){scratch, 2}, out,
                                                   REGIONS, &n, &work) == LITRYN_ERROR_LIMIT &&
          litryn_native_inspection_page_components(v[0], d.identity, 0, space, out, 2, &n, &work) ==
              LITRYN_ERROR_LIMIT &&
          litryn_native_inspection_stand_ins(v[0], d.identity, 0,
                                             (litryn_inspection_scratch){scratch, 1}, out, REGIONS,
                                             &n, &work) == LITRYN_ERROR_LIMIT &&
          litryn_native_inspection_stand_ins(v[0], d.identity, 0, space, out, 1, &n, &work) ==
              LITRYN_ERROR_LIMIT &&
          n == 456 && out[0] == 123);
    litryn_native_inspection_destroy(few);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_native_inspection_destroy(v[k]);
    }
    puts("PASS the regions of a run of components and a page's components, page by page");
    return true;
}

/* Segments taken from another inspection are checked by their extent, page box and line boxes,
 * not region by region: assembled from an inspection's own chunks they equal it, outliving it,
 * and a line box moved past a region, or a count below a region's number, is still refused. A line
 * moved onto another page passes so too, a blank one between the same sides alone. */
static bool trusted_segments(void)
{
    enum
    {
        PAGES = 3,
        LINES = 6
    };

    litryn_page_box pages[PAGES];
    test_page_boxes(pages, PAGES);
    litryn_line_box lines[LINES];
    litryn_inspection_region regions[LINES];
    for (size_t i = 0; i < LINES; ++i)
    {
        const litryn_i64 top = 10 + (litryn_i64)(i % 2) * 20;
        lines[i] = (litryn_line_box){0, top, 100, top + 20, i / 2, i, 0};
        regions[i] = (litryn_inspection_region){.left = 5,
                                                .top = top,
                                                .right = 50,
                                                .bottom = top + 20,
                                                .page = (litryn_u32)(i / 2),
                                                .line = (litryn_u32)i,
                                                .cluster = i,
                                                .kind = LITRYN_INSPECTION_CELL,
                                                .ordinary = true};
    }
    litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                       .pages = PAGES,
                                       .lines = LINES,
                                       .clusters = LINES,
                                       .regions = regions,
                                       .region_count = LINES,
                                       .page_boxes = pages,
                                       .framed = true,
                                       .line_boxes = lines};
    const litryn_inspection_limits limits = {1000, 1000000, 1000, 10, 10, true, false, 0};
    litryn_native_inspection *a = NULL;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &a) == LITRYN_OK);
    litryn_inspection_segment segments[PAGES];
    const litryn_native_inspection *sources[PAGES] = {a, a, a};
    const size_t from[PAGES] = {0, 1, 2};
    for (size_t k = 0; k < PAGES; ++k)
    {
        CHECK(litryn_native_inspection_segment(a, k, &segments[k]) == LITRYN_OK &&
              segments[k].page == k && segments[k].region_count == 2);
    }
    litryn_inspection_descriptors bare = d;
    bare.regions = NULL;
    for (unsigned fault = 0; fault < 4; ++fault)
    {
        litryn_line_box moved[LINES];
        memcpy(moved, lines, sizeof(lines));
        bare.line_boxes = moved;
        bare.clusters = LINES;
        bare.lines = LINES;
        if (fault == 1)
            moved[2].top += 1; /* Page 1's first line now starts below its region. */
        if (fault == 2)
            bare.clusters = LINES - 1; /* The last region's cluster is past the count. */
        if (fault == 3)
            moved[4].right -= 1; /* Same line, other width: its cells still within its height. */
        litryn_native_inspection *b = NULL;
        const litryn_result made = litryn_native_inspection_assemble(
            litryn_allocator_system(), &bare, segments, sources, from, PAGES, limits, &b);
        if (fault == 1 || fault == 2)
        {
            CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && !b);
            continue;
        }
        CHECK(made == LITRYN_OK && b);
        if (fault == 0)
        {
            litryn_native_inspection_destroy(a); /* The chunks are b's too. */
            a = NULL;
            sources[0] = sources[1] = sources[2] = NULL;
        }
        for (size_t i = 0; i < LINES; ++i)
        {
            litryn_inspection_region r;
            CHECK(litryn_native_inspection_region(b, i, &r) == LITRYN_OK && r.page == i / 2 &&
                  r.line == i && r.cluster == i && r.top == regions[i].top);
        }
        if (fault == 0)
        {
            /* Again from b, which every later case takes its chunks from. */
            a = b;
            sources[0] = sources[1] = sources[2] = a;
            continue;
        }
        litryn_native_inspection_destroy(b);
    }
    litryn_native_inspection_destroy(a);
    /* A range of a segment, one line moved up onto a page of its own whose line box is a column:
     * proved, no region read, while the column holds its cells' height, else read and refused; and
     * a blank line while the column's sides are its own box's as well. */
    for (unsigned fault = 0; fault < 6; ++fault)
    {
        const bool blank = fault >= 3;
        if (blank)
        {
            regions[3].left = lines[3].left;
            regions[3].right = lines[3].right;
            regions[3].cluster = SIZE_MAX;
            regions[3].kind = LITRYN_INSPECTION_BLANK;
        }
        CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &a) ==
              LITRYN_OK);
        CHECK(litryn_native_inspection_segment(a, 1, &segments[1]) == LITRYN_OK);
        litryn_inspection_segment one = litryn_inspection_segment_range(&segments[1], 1, 2);
        one.page = 0;
        one.first_region = 0;
        one.first_contributor = 0;
        one.line -= 3; /* Unsigned: the moved region's line and cluster are 0. */
        one.cluster -= 3;
        one.y = -20;
        const bool low = fault % 3 == 1;
        const bool wide = fault % 3 == 2;
        litryn_line_box column = {0, low ? 15 : 0, wide ? 110 : 100, 100, 0, 0, 0};
        const litryn_inspection_descriptors c = {.identity = {1, 2, 3, 4, 5, 6},
                                                 .pages = 1,
                                                 .lines = 1,
                                                 .clusters = 1,
                                                 .region_count = 1,
                                                 .page_boxes = &pages[1],
                                                 .framed = true,
                                                 .line_boxes = &column};
        const size_t one_from = 1;
        const litryn_native_inspection *one_source = a;
        litryn_native_inspection *b = NULL;
        const litryn_result made = litryn_native_inspection_assemble(
            litryn_allocator_system(), &c, &one, &one_source, &one_from, 1, limits, &b);
        litryn_native_inspection_destroy(a);
        if (low || (blank && wide))
        {
            CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && !b);
            continue;
        }
        litryn_inspection_view v;
        litryn_inspection_work w;
        litryn_inspection_region r;
        CHECK(made == LITRYN_OK && litryn_native_inspection_get(b, &v, &w) == LITRYN_OK &&
              !v.checked_regions && litryn_native_inspection_region(b, 0, &r) == LITRYN_OK &&
              r.page == 0 && r.line == 0 && r.cluster == (blank ? SIZE_MAX : 0) && r.top == 10 &&
              r.bottom == 30);
        litryn_native_inspection_destroy(b);
    }
    puts("PASS segments of another inspection: equal records outliving it, moved line boxes and "
         "short counts still refused, a moved line's range proved within its column, a blank one's "
         "between its sides");
    return true;
}

static bool nearest_columns(void)
{
    litryn_page_box page;
    test_page_boxes(&page, 1);
    /* The second frame contains the click, even though its sole line is farther
     * away than the line in the first frame. */
    const litryn_line_box columns[] = {{0, 0, 40, 80, 0, 0, 0}, {50, 0, 90, 80, 0, 1, 1}};
    litryn_inspection_region regions[] = {{.left = 10,
                                           .top = 50,
                                           .right = 20,
                                           .bottom = 60,
                                           .kind = LITRYN_INSPECTION_CELL,
                                           .ordinary = true,
                                           .direct_source = true,
                                           .edit_state = LITRYN_INSPECTION_EDIT_TARGET},
                                          {.left = 60,
                                           .top = 10,
                                           .right = 70,
                                           .bottom = 20,
                                           .line = 1,
                                           .cluster = 1,
                                           .kind = LITRYN_INSPECTION_CELL,
                                           .ordinary = true,
                                           .direct_source = true,
                                           .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                           .edit_target = 1}};
    litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                       .pages = 1,
                                       .lines = 2,
                                       .clusters = 2,
                                       .regions = regions,
                                       .region_count = 2,
                                       .edit_target_count = 2,
                                       .page_boxes = &page,
                                       .framed = true,
                                       .line_boxes = columns};
    litryn_inspection_limits limits = {100, 100000, 100, 10, 10, false, false, 0};
    litryn_native_inspection *v = NULL;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    litryn_i64 x = -1, y = -1;
    bool found = false;
    size_t work = 0;
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 0, 65, 55, NULL, &x, &y,
                                                 &found, &work) == LITRYN_OK &&
          found && x == 65 && y == 19 && work == 2);
    /* Narrowed to one frame the other is not there, even with the point inside its column. */
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, 0, 0, 65, 55, NULL, &x, &y, &found,
                                                 &work) == LITRYN_OK &&
          found && x == 19 && y == 55);
    litryn_inspection_hit hit;
    size_t scratch[4], components[4];
    const litryn_inspection_scratch space = {scratch, 4};
    CHECK(litryn_native_inspection_frame_hit(v, d.identity, 1, 0, 15, 55, NULL, space, components,
                                             4, &hit) == LITRYN_OK &&
          hit.region_count == 0);
    CHECK(litryn_native_inspection_frame_hit(v, d.identity, 0, 0, 15, 55, NULL, space, components,
                                             4, &hit) == LITRYN_OK &&
          hit.region_count == 1 && hit.edit_target == 0);
    CHECK(litryn_native_inspection_hit(v, d.identity, 0, 15, 55, space, components, 4, &hit) ==
              LITRYN_OK &&
          hit.region_count == 1);
    litryn_native_inspection_destroy(v);
    /* A readonly region at the same point must block, not route through it. */
    regions[1] = regions[0];
    regions[1].direct_source = false;
    regions[1].edit_state = LITRYN_INSPECTION_EDIT_READONLY;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 0, 30, 55, NULL, &x, &y,
                                                 &found, &work) == LITRYN_OK &&
          !found);
    litryn_native_inspection_destroy(v);
    limits.query_visits = 1;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    x = y = -123;
    found = true;
    work = 999;
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, SIZE_MAX, 0, 30, 55, NULL, &x, &y,
                                                 &found, &work) == LITRYN_ERROR_LIMIT &&
          x == -123 && y == -123 && found && work == 999);
    litryn_native_inspection_destroy(v);
    return true;
}

static bool region_equal(litryn_inspection_region a, litryn_inspection_region b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.cluster == b.cluster && a.page == b.page && a.line == b.line &&
           a.first_contributor == b.first_contributor &&
           a.contributor_count == b.contributor_count && a.kind == b.kind &&
           a.ordinary == b.ordinary && a.layout_generated == b.layout_generated &&
           a.direct_source == b.direct_source && a.stands_in == b.stands_in &&
           a.edit_state == b.edit_state && a.edit_target == b.edit_target;
}

/* A chunk keeps every region exactly: the 40-byte form at and inside its bounds, the wide one
 * past them; every run of it reads back the same regions and their extent; every allocation
 * failure leaves nothing behind. */
static bool compact_regions(void)
{
    enum
    {
        N = 28
    };

    const litryn_i64 inch = INT64_C(4294967296);
    const litryn_i64 far = INT64_C(1) << 39;
    /* left, top, width, height: narrow while left and top lie in [-2^39, 2^39) and width and
     * height under 2^32 - 1. */
    const litryn_i64 boxes[N][4] = {{0, 0, 0, 0},
                                    {1, 2, 3, 4},
                                    {-1, -1, 1, 1},
                                    {-inch - 7, -3 * inch + 5, inch - 2, inch - 2},
                                    {-far, -far, 5, 5},
                                    {far - 1, far - 1, 0, 0},
                                    {far, 0, 1, 1},
                                    {0, -far - 1, 1, 1},
                                    {5, 5, inch - 1, 1},
                                    {5, 5, 1, inch - 1},
                                    {5, 5, 1, inch},
                                    {5, 5, inch, 1},
                                    {6 * inch + 123, 7 * inch + 456, 4 * inch, inch / 7},
                                    {INT64_MIN / 2, INT64_MAX / 4, 9, 9},
                                    {3 * inch + 1, 2 * inch + 3, 12345, 67890},
                                    {3 * inch + 1, 2 * inch + 3, -1, 4},
                                    {123456789, -987654321, inch / 3, inch / 5},
                                    {-inch, inch, inch - 2, 0},
                                    {far - inch, -far + inch, inch - 2, inch - 2},
                                    {7, 8, 9, 10},
                                    {11, 12, 13, 14},
                                    {-15, -16, 17, 18},
                                    {inch * 100, inch * 100, inch * 2, inch * 2},
                                    {inch * 127, -inch * 128, 1, 1},
                                    {0, far, 1, 1},
                                    {0, -far, 1, 1},
                                    {-far - 1, 0, 1, 1},
                                    {42, 42, 42, 42}};
    litryn_inspection_region in[N];
    size_t contributors[2 * N];
    size_t contributor = 50;
    for (size_t i = 0; i < N; ++i)
    {
        const litryn_inspection_edit_state state = (litryn_inspection_edit_state)(i % 5);
        const size_t count = i % 3;
        in[i] = (litryn_inspection_region){
            .left = boxes[i][0],
            .top = boxes[i][1],
            .right = boxes[i][0] + boxes[i][2],
            .bottom = boxes[i][1] + boxes[i][3],
            .cluster = i % 4 == 3 ? SIZE_MAX : 1000 + i * 3,
            .page = 7,
            .line = (litryn_u32)(40 + i / 3),
            .first_contributor = (litryn_u32)contributor,
            .contributor_count = (litryn_u32)count,
            .kind = (litryn_inspection_region_kind)(1 + i % 4),
            .ordinary = (i & 1u) != 0,
            .layout_generated = (i & 2u) != 0,
            .direct_source = (i & 4u) != 0,
            .stands_in = i % 7 == 3,
            .edit_state = state,
            .edit_target = state == LITRYN_INSPECTION_EDIT_TARGET ? 300 + i : 0};
        for (size_t k = 0; k < count; ++k)
        {
            contributors[contributor - 50 + k] = 9 + (i + k) % 6;
        }
        contributor += count;
    }
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_inspection_segment g = {0};
    size_t attempt = 1;
    litryn_result made = LITRYN_ERROR_OUT_OF_MEMORY;
    for (; made == LITRYN_ERROR_OUT_OF_MEMORY; ++attempt)
    {
        state.attempts = 0;
        state.fail_on_attempt = attempt;
        made = litryn_inspection_chunk_build(a, in, N, contributors, 50, &g);
        CHECK(made == LITRYN_OK || (state.live_count == 0 && !g.chunk && !g.regions));
    }
    CHECK(made == LITRYN_OK && attempt == 3 && state.live_count == 1);
    state.fail_on_attempt = 0;
    CHECK(litryn_inspection_chunk_regions(g.chunk) == N && g.page == 7);
    for (size_t first = 0; first < N; ++first)
    {
        for (size_t end = first + 1; end <= N; ++end)
        {
            litryn_inspection_segment r = litryn_inspection_segment_range(&g, first, end);
            r.first_contributor = in[first].first_contributor; /* The caller's (header). */
            litryn_i64 e[4] = {in[first].left, in[first].top, in[first].right, in[first].bottom};
            unsigned flags = 0;
            for (size_t i = first; i < end; ++i)
            {
                const litryn_inspection_region got =
                    litryn_inspection_segment_region(&r, i - first);
                CHECK(region_equal(got, in[i]));
                flags |= (in[i].ordinary ? 1u : 0u) | (in[i].layout_generated ? 2u : 0u) |
                         (in[i].direct_source ? 4u : 0u) | (in[i].stands_in ? 8u : 0u);
                flags |=
                    in[i].kind == LITRYN_INSPECTION_BLANK || in[i].kind == LITRYN_INSPECTION_GAP
                        ? 16u
                        : 0u;
                e[0] = in[i].left < e[0] ? in[i].left : e[0];
                e[1] = in[i].top < e[1] ? in[i].top : e[1];
                e[2] = in[i].right > e[2] ? in[i].right : e[2];
                e[3] = in[i].bottom > e[3] ? in[i].bottom : e[3];
            }
            CHECK(r.extent.left == e[0] && r.extent.top == e[1] && r.extent.right == e[2] &&
                  r.extent.bottom == e[3] && r.extent.flags == flags);
        }
    }
    /* A segment's offsets apply to both forms alike. */
    litryn_inspection_segment moved = g;
    moved.x = -inch / 2;
    moved.y = 3 * inch;
    for (size_t i = 0; i < N; ++i)
    {
        const litryn_inspection_region got = litryn_inspection_segment_region(&moved, i);
        CHECK(got.left == in[i].left - inch / 2 && got.right == in[i].right - inch / 2 &&
              got.top == in[i].top + 3 * inch && got.bottom == in[i].bottom + 3 * inch);
    }
    litryn_inspection_chunk_release(g.chunk);
    CHECK(state.live_count == 0);
    /* Each region alone takes the 40-byte form exactly when it lies within the bounds: its chunk is
     * then as large as the first region's (narrow), and a wide box larger. */
    size_t narrow_bytes = 0;
    for (size_t i = 0; i < N; ++i)
    {
        litryn_inspection_region one = in[i];
        one.contributor_count = 0;
        CHECK(litryn_inspection_chunk_build(a, &one, 1, NULL, one.first_contributor, &g) ==
                  LITRYN_OK &&
              state.live_count == 1);
        const size_t bytes = test_allocator_size(&state, g.chunk);
        narrow_bytes = i ? narrow_bytes : bytes;
        const litryn_i64 w = boxes[i][2];
        const litryn_i64 h = boxes[i][3];
        const bool narrow = one.left >= -far && one.left < far && one.top >= -far &&
                            one.top < far && w >= 0 && w < inch - 1 && h >= 0 && h < inch;
        CHECK(bytes && (bytes == narrow_bytes) == narrow &&
              region_equal(litryn_inspection_segment_region(&g, 0), one));
        litryn_inspection_chunk_release(g.chunk);
    }
    CHECK(state.live_count == 0);
    /* No wide region: one allocation of the 40-byte records alone. */
    litryn_inspection_region narrow_only[2] = {in[1], in[2]};
    narrow_only[1].first_contributor = in[1].first_contributor + in[1].contributor_count;
    CHECK(litryn_inspection_chunk_build(a, narrow_only, 2, contributors + 1,
                                        narrow_only[0].first_contributor, &g) == LITRYN_OK);
    CHECK(region_equal(litryn_inspection_segment_region(&g, 0), narrow_only[0]) &&
          region_equal(litryn_inspection_segment_region(&g, 1), narrow_only[1]));
    litryn_inspection_chunk_release(g.chunk);
    CHECK(state.live_count == 0);
    puts("PASS compact chunk regions: the 40-byte form and the wide boxes equal the full records");
    return true;
}

/* A cluster's regions stand on one line: refused when one of them is on another line of its
 * page, and when one is on a later page; checked over a page's many clusters, as allocation
 * failure leaves nothing. */
static bool cluster_lines(void)
{
    enum
    {
        CELLS = 100
    };

    litryn_page_box pages[2];
    test_page_boxes(pages, 2);
    litryn_line_box lines[3] = {
        {0, 10, 100, 30, 0, 0, 0}, {0, 30, 100, 50, 0, 1, 0}, {0, 10, 100, 30, 1, 2, 0}};
    litryn_inspection_region regions[CELLS + 1];
    for (size_t i = 0; i <= CELLS; ++i)
    {
        /* Two regions a cluster, in reverse on the second line; the last on page 1. */
        const size_t line = i == CELLS ? 2 : i >= CELLS / 2;
        const size_t cluster = line == 2 ? CELLS : line ? CELLS - 1 - i / 2 : i / 2;
        regions[i] = (litryn_inspection_region){.left = 5,
                                                .top = lines[line].top,
                                                .right = 50,
                                                .bottom = lines[line].bottom,
                                                .page = (litryn_u32)lines[line].page,
                                                .line = (litryn_u32)line,
                                                .cluster = cluster,
                                                .kind = LITRYN_INSPECTION_CELL,
                                                .ordinary = true};
    }
    litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                       .pages = 2,
                                       .lines = 3,
                                       .clusters = CELLS + 1,
                                       .regions = regions,
                                       .region_count = CELLS + 1,
                                       .page_boxes = pages,
                                       .framed = true,
                                       .line_boxes = lines};
    const litryn_inspection_limits limits = {1000, 1000000, 1000, 10, 10, true, false, 0};
    test_allocator_state t = {0};
    litryn_native_inspection *v = NULL;
    CHECK(litryn_native_inspection_create(test_allocator_make(&t), &d, limits, &v) == LITRYN_OK);
    litryn_native_inspection_destroy(v);
    for (size_t i = 1; i <= t.attempts; ++i)
    {
        test_allocator_state fail = {.fail_on_attempt = i};
        v = NULL;
        CHECK(litryn_native_inspection_create(test_allocator_make(&fail), &d, limits, &v) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !v && !fail.live_count);
    }
    /* Line 1's first region holding line 0's last cluster. */
    regions[CELLS / 2].cluster = CELLS / 4 - 1;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !v);
    regions[CELLS / 2].cluster = CELLS - 1 - CELLS / 4;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    litryn_native_inspection_destroy(v);
    /* Page 1's region holding a cluster of page 0. */
    regions[CELLS].cluster = 0;
    v = NULL;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !v);
    printf("PASS a cluster's regions stand on one line, over a page of many clusters\n");
    return true;
}

/* A chunk's line keeps the name its records had where it has them all and no other, and else has
 * its own number: the chunk's and its place. */
static bool kept_line_names(void)
{
    enum
    {
        LINES = 5,
        REGIONS = 2 * LINES
    };

    static const litryn_record_kept kept[] = {{0, 2, 90}, {2, 3, 91}, {5, 6, 92}, {6, 8, 93}};
    litryn_inspection_region regions[REGIONS];
    for (size_t i = 0; i < REGIONS; ++i)
    {
        regions[i] = (litryn_inspection_region){.left = 10 * (litryn_i64)i,
                                                .right = 10 * (litryn_i64)i + 10,
                                                .bottom = 10,
                                                .line = (litryn_u32)(i / 2),
                                                .cluster = i,
                                                .kind = LITRYN_INSPECTION_CELL};
    }
    litryn_record_ids ids = {.next = 40};
    litryn_inspection_segment g;
    CHECK(litryn_inspection_chunk_build(litryn_allocator_system(), regions, REGIONS, NULL, 0, &g) ==
              LITRYN_OK &&
          litryn_inspection_chunk_number(g.chunk, &ids, kept, 4) == LITRYN_OK);
    static const litryn_u64 names[LINES] = {90, 42, 43, 93, 45};
    for (size_t k = 0; k < LINES; ++k)
    {
        litryn_inspection_line_run run;
        CHECK(litryn_inspection_segment_line_run(&g, 2 * k, &run) && run.end == 2 * k + 2 &&
              run.name == names[k]);
    }
    CHECK(ids.next == 45);
    litryn_inspection_chunk_release(g.chunk);
    puts("PASS a line keeps its records' name with all of them alone");
    return true;
}

/* A page of three lines in one run: a region and a cell on each of the first two, each line's in
 * chunks of its own. */
typedef struct run_page
{
    litryn_inspection_segment regions[2];
    litryn_native_edit_segment cells[2];
    litryn_line_run run;
} run_page;

/* The records of line `line`, their chunks numbered. */
static bool run_line(size_t line, litryn_record_ids *ids, litryn_inspection_segment *region,
                     litryn_native_edit_segment *cell)
{
    const litryn_inspection_region r = {.left = 5,
                                        .top = 10,
                                        .right = 50,
                                        .bottom = 30,
                                        .line = (litryn_u32)line,
                                        .cluster = line,
                                        .first_contributor = (litryn_u32)line,
                                        .contributor_count = 1,
                                        .kind = LITRYN_INSPECTION_CELL,
                                        .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                        .edit_target = line};
    const litryn_native_edit_cell c = {.target = line,
                                       .cluster = line,
                                       .start = 7 * line,
                                       .navigation_group = line,
                                       .left = 5,
                                       .top = 10,
                                       .right = 50,
                                       .bottom = 30,
                                       .line = (litryn_u32)line,
                                       .length = 1,
                                       .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER};
    CHECK(litryn_inspection_chunk_build(litryn_allocator_system(), &r, 1, &line, line, region) ==
              LITRYN_OK &&
          litryn_inspection_chunk_number(region->chunk, ids, NULL, 0) == LITRYN_OK);
    CHECK(litryn_native_edit_chunk_build(litryn_allocator_system(), &c, NULL, 1, cell) ==
              LITRYN_OK &&
          litryn_native_edit_chunk_number(cell->chunk, ids, NULL, 0) == LITRYN_OK);
    region->first_region = region->first_contributor = cell->first_cell = line;
    return true;
}

/* Four boxes, the last one longer, and the run of the first three. */
static bool run_boxes(litryn_record_ids *ids, litryn_line_run *run)
{
    litryn_line_box *boxes = NULL;
    const litryn_page_line_boxes *chunk = NULL;
    litryn_u64 number = 0;
    CHECK(litryn_page_line_boxes_create(litryn_allocator_system(), 4, &chunk, &boxes) ==
              LITRYN_OK &&
          litryn_record_id_take(ids, &number) == LITRYN_OK);
    for (size_t i = 0; i < 4; ++i)
    {
        boxes[i] = (litryn_line_box){0, 0, i < 3 ? 80 : 90, 100, 0, i, 0};
    }
    litryn_page_line_boxes_number(chunk, number);
    CHECK(litryn_page_line_boxes_runs(chunk) == 1);
    *run = litryn_page_line_boxes_run(chunk, 0);
    CHECK(run->count == 4);
    run->count = 3;
    return true;
}

/* The word of the page's run, and the run's units one after another. */
static bool run_written(const run_page *p, litryn_vector *word, litryn_vector *units)
{
    const litryn_allocator a = litryn_allocator_system();
    litryn_page_box page;
    test_page_boxes(&page, 1);
    litryn_page_rows *rows = NULL;
    CHECK(litryn_page_rows_create(a, 1, 1, &rows) == LITRYN_OK &&
          litryn_page_rows_add(rows, 0, &p->run, 0, 0, 0) == LITRYN_OK &&
          litryn_page_rows_end(rows) == LITRYN_OK);
    const litryn_inspection_descriptors d = {.identity = {1, 2, 3, 4, 5, 6},
                                             .pages = 1,
                                             .lines = 3,
                                             .clusters = 3,
                                             .component_count = 3,
                                             .region_count = 2,
                                             .contributor_count = 2,
                                             .edit_target_count = 3,
                                             .page_boxes = &page,
                                             .framed = true,
                                             .rows = rows};
    const litryn_native_edit_descriptors e = {.identity = d.identity,
                                              .targets = 3,
                                              .pages = 1,
                                              .lines = 3,
                                              .clusters = 3,
                                              .count = 2,
                                              .page_boxes = &page,
                                              .framed = true,
                                              .rows = rows};
    const litryn_inspection_limits limits = {1000, 1000000, 1000, 10, 10, true, false, 0};
    const litryn_native_edit_limits edit_limits = {.targets = 1000,
                                                   .stops = 1000,
                                                   .records = 1000,
                                                   .storage_bytes = 1000000,
                                                   .visits = 1000,
                                                   .construction_visits = 100000,
                                                   .blank_cells = 1000,
                                                   .singleton_stops = 1000,
                                                   .gap_cells = 1000,
                                                   .without_movement = true,
                                                   .without_points = true};
    const litryn_native_inspection *const none[2] = {NULL, NULL};
    const litryn_native_edit *const none_either[2] = {NULL, NULL};
    const size_t from[2] = {0, 0};
    litryn_native_inspection *v = NULL;
    litryn_native_edit *i = NULL;
    CHECK(litryn_native_inspection_assemble(a, &d, p->regions, none, from, 2, limits, &v) ==
          LITRYN_OK);
    CHECK(litryn_native_edit_assemble_pages(a, &e, p->cells, none_either, from, 2, edit_limits,
                                            &i) == LITRYN_OK);
    litryn_page_rows_drop(rows);
    litryn_packet_writer *w = NULL;
    litryn_packet_page shown;
    CHECK(litryn_packet_writer_open(a, v, i, SIZE_MAX, NULL, &w) == LITRYN_OK &&
          litryn_packet_writer_page(w, 0, &shown) == LITRYN_OK && shown.run_count == 1 &&
          shown.line_count == 3 && shown.runs[0].word_length);
    CHECK(litryn_vector_init(word, a, 1, 1) == LITRYN_OK &&
          litryn_vector_append(word, shown.runs[0].word, shown.runs[0].word_length) == LITRYN_OK &&
          litryn_vector_init(units, a, 1, 1) == LITRYN_OK);
    for (size_t unit = 1; unit <= 4; ++unit)
    {
        const unsigned char *bytes = NULL;
        size_t length = 0;
        CHECK(litryn_packet_writer_unit(w, 0, unit, &bytes, &length) == LITRYN_OK &&
              litryn_vector_append(units, bytes, length) == LITRYN_OK);
    }
    litryn_packet_writer_close(w);
    litryn_native_edit_destroy(i);
    litryn_native_inspection_destroy(v);
    return true;
}

static bool bytes_same(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && !memcmp(a->data, b->data, a->length);
}

/* A run's word tells all that its units are made from: the chunks of its records and boxes, where
 * among its boxes it begins, and how the parts of its records stand to one another and on the page.
 * A run alike but for one of them has another word; the same run made again has the same. */
static bool run_words(void)
{
    enum
    {
        MOVES = 13, /* Those of the switch below, each of which changes the run's units. */
        CASES = 2 + MOVES + 3
    };

    litryn_record_ids ids = {0};
    run_page page;
    litryn_inspection_segment region;
    litryn_native_edit_segment cell;
    litryn_line_run run;
    CHECK(run_line(0, &ids, &page.regions[0], &page.cells[0]) &&
          run_line(1, &ids, &page.regions[1], &page.cells[1]) && run_boxes(&ids, &page.run) &&
          run_line(1, &ids, &region, &cell) && run_boxes(&ids, &run));
    litryn_vector words[CASES];
    litryn_vector units[CASES];
    for (size_t k = 0; k < CASES; ++k)
    {
        run_page p = page;
        litryn_inspection_segment *r = &p.regions[1];
        litryn_native_edit_segment *c = &p.cells[1];
        size_t *const numbers[] = {&r->line,   &r->cluster, &r->component,
                                   &r->target, &c->line,    &c->cluster,
                                   &c->target, &c->start,   &c->navigation_group};
        litryn_i64 *const places[] = {&r->x, &r->y, &c->x, &c->y};
        const size_t move = k - 2;
        if (k >= 2 && move < 9)
        {
            ++*numbers[move];
        }
        else if (k >= 2 && move < MOVES)
        {
            ++*places[move - 9];
        }
        else if (move == MOVES)
        {
            region.first_region = region.first_contributor = 1;
            *r = region;
        }
        else if (move == MOVES + 1)
        {
            *c = cell;
        }
        else if (move == MOVES + 2)
        {
            p.run = run;
        }
        CHECK(run_written(&p, &words[k], &units[k]));
    }
    CHECK(bytes_same(&words[0], &words[1]));
    for (size_t k = 1; k < CASES; ++k)
    {
        for (size_t j = 0; j + 1 < k; ++j)
        {
            CHECK(!bytes_same(&words[j], &words[k]));
        }
        CHECK(bytes_same(&units[0], &units[k]) == (k < 2 || k >= 2 + MOVES));
    }
    /* The same boxes' chunk from its second on. */
    run_page further = page;
    ++further.run.boxes;
    litryn_vector word;
    litryn_vector unit;
    CHECK(run_written(&further, &word, &unit) && !bytes_same(&word, &words[0]) &&
          !bytes_same(&unit, &units[0]));
    litryn_vector_destroy(&word);
    litryn_vector_destroy(&unit);
    for (size_t k = 0; k < CASES; ++k)
    {
        litryn_vector_destroy(&words[k]);
        litryn_vector_destroy(&units[k]);
    }
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_inspection_chunk_release(page.regions[k].chunk);
        litryn_native_edit_chunk_release(page.cells[k].chunk);
    }
    litryn_inspection_chunk_release(region.chunk);
    litryn_native_edit_chunk_release(cell.chunk);
    litryn_page_line_boxes_drop(page.run.chunk);
    litryn_page_line_boxes_drop(run.chunk);
    puts("PASS a run's word: another for each number, place, chunk or box of its own that its "
         "units are made from");
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--packet")))
        return 2;
    return packet_records() && queries(argc == 3 ? argv[2] : NULL) && locality() &&
                   direct_source_regions() && components_by_page() && trusted_segments() &&
                   nearest_columns() && compact_regions() && cluster_lines() && kept_line_names() &&
                   run_words()
               ? 0
               : 1;
}
