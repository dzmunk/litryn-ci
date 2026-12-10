#include "native_inspection.h"
#include "native_inspection_packet.h"
#include "test.h"
#include "test_inspection_read.h"
#include "test_page_boxes.h"
#include <math.h>
#include <string.h>

static bool queries(const char *packet_path)
{
    litryn_inspection_component c[] = {{SIZE_MAX, 3}, {0, 2}, {0, 3}, {SIZE_MAX, 4}, {SIZE_MAX, 5}};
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
    litryn_page_box boxes[2];
    test_page_boxes(boxes, 2);
    litryn_inspection_descriptors d = {.edit_target_count = 2,
                                       .identity = {UINT64_MAX, 22, 33, 44, 55, 66},
                                       .pages = 2,
                                       .lines = 2,
                                       .clusters = 2,
                                       .components = c,
                                       .component_count = 5,
                                       .regions = r,
                                       .region_count = 7,
                                       .contributors = contributors,
                                       .contributor_count = 6,
                                       .page_boxes = boxes};
    litryn_inspection_limits limits = {1000, 100000, 10, 10000, 10, 10, false, false};
    test_allocator_state a = {0};
    litryn_native_inspection *v = NULL;
    CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &v) == LITRYN_OK);
    {
        /* Without the bounding tree: the same descriptors, nearest points, coverage and page
         * bounds; hits refuse; less storage. */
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
                    CHECK(litryn_native_inspection_nearest(v, d.identity, p, x, y, &ax, &ay, &af,
                                                           &aw) ==
                              litryn_native_inspection_nearest(u, d.identity, p, x, y, &bx, &by,
                                                               &bf, &bw) &&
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
        for (size_t component = 0; component < 6; ++component)
        {
            size_t sv[16], su[16], ov[16], ou[16], nv = 0, nu = 0, wkv = 0, wku = 0;
            /* Coverage, like hits, is the other host's: the index without hits refuses it. */
            (void)litryn_native_inspection_coverage(
                v, d.identity, component, (litryn_inspection_scratch){sv, 16}, ov, 16, &nv, &wkv);
            CHECK(litryn_native_inspection_coverage(u, d.identity, component,
                                                    (litryn_inspection_scratch){su, 16}, ou, 16,
                                                    &nu, &wku) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  !nu);
        }
        size_t scratch_u[16], out_u[16];
        litryn_inspection_hit refused;
        CHECK(litryn_native_inspection_hit(u, d.identity, 0, 0, 0,
                                           (litryn_inspection_scratch){scratch_u, 16}, out_u, 16,
                                           &refused) == LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_native_inspection_destroy(u);
        CHECK(!t.live_count);
    }
    {
        /* Adopted arrays, with spare capacity: the same inspection as a copy, freed at their
         * capacity by the inspection; after any refusal the caller still owns them. */
        for (size_t fail = 0;; ++fail)
        {
            test_allocator_state t = {0};
            const litryn_allocator ta = test_allocator_make(&t);
            void *held[3] = {0};
            const size_t sizes[3] = {8 * sizeof(*c), 9 * sizeof(*r), 7 * sizeof(*contributors)};
            const size_t aligns[3] = {_Alignof(litryn_inspection_component),
                                      _Alignof(litryn_inspection_region), _Alignof(size_t)};
            for (size_t k = 0; k < 3; ++k)
                CHECK(litryn_allocate(ta, sizes[k], aligns[k], &held[k]) == LITRYN_OK);
            memcpy(held[0], c, 5 * sizeof(*c));
            memcpy(held[1], r, 7 * sizeof(*r));
            memcpy(held[2], contributors, 6 * sizeof(*contributors));
            litryn_inspection_descriptors given = d;
            given.components = held[0];
            given.regions = held[1];
            given.contributors = held[2];
            t.fail_on_attempt = fail ? t.attempts + fail : 0;
            litryn_native_inspection *u = NULL;
            const litryn_result made = litryn_native_inspection_adopt(
                ta, &given, (litryn_inspection_capacities){8, 9, 7}, limits, &u);
            t.fail_on_attempt = 0;
            if (made != LITRYN_OK)
            {
                CHECK(made == LITRYN_ERROR_OUT_OF_MEMORY && !u && t.live_count == 3);
                for (size_t k = 0; k < 3; ++k)
                    litryn_deallocate(ta, held[k], sizes[k], aligns[k]);
                CHECK(!t.live_count && !t.metadata_error);
                continue;
            }
            litryn_inspection_view dv, du;
            litryn_inspection_work wv, wu;
            CHECK(litryn_native_inspection_get(v, &dv, &wv) == LITRYN_OK &&
                  litryn_native_inspection_get(u, &du, &wu) == LITRYN_OK &&
                  du.region_count == dv.region_count && test_regions_equal(u, v, dv.region_count) &&
                  wu.storage_bytes == wv.storage_bytes);
            size_t scratch_u[16], out_u[16], scratch_v[16], out_v[16];
            litryn_inspection_hit hu, hv;
            CHECK(litryn_native_inspection_hit(u, d.identity, 0, 5, 5,
                                               (litryn_inspection_scratch){scratch_u, 16}, out_u,
                                               16, &hu) ==
                  litryn_native_inspection_hit(v, d.identity, 0, 5, 5,
                                               (litryn_inspection_scratch){scratch_v, 16}, out_v,
                                               16, &hv));
            litryn_native_inspection_destroy(u);
            CHECK(!t.live_count && !t.metadata_error);
            if (fail)
                break; /* The sweep reached an attempt past every allocation. */
        }
        /* Capacity below a count refuses before taking anything. */
        litryn_native_inspection *refused = NULL;
        CHECK(litryn_native_inspection_adopt(test_allocator_make(&a), &d,
                                             (litryn_inspection_capacities){4, 7, 6}, limits,
                                             &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused);
    }
    /* Blank-paper routing is only a point proposal. Recheck the entire union;
     * read-only regions must never be skipped to reach a writable neighbour. */
    litryn_i64 nx = 0;
    litryn_i64 ny = 0;
    bool found = false;
    size_t nearest_work = 0;
    CHECK(litryn_native_inspection_nearest(v, d.identity, 0, 100, 5, &nx, &ny, &found,
                                           &nearest_work) == LITRYN_OK);
    CHECK(found && nx == 29 && ny == 5 && nearest_work == d.region_count);
    CHECK(litryn_native_inspection_nearest(v, d.identity, 0, INT64_MAX, INT64_MIN, &nx, &ny, &found,
                                           &nearest_work) == LITRYN_OK);
    CHECK(found && nx == 11 && ny == -2);
    CHECK(litryn_native_inspection_nearest(v, d.identity, 1, 100, 5, &nx, &ny, &found,
                                           &nearest_work) == LITRYN_OK);
    CHECK(found && nx == 9 && ny == 5); /* ordinary, no edit target on this page */
    const litryn_i64 saved_x = nx;
    CHECK(litryn_native_inspection_nearest(v, d.identity, 2, 0, 0, &nx, &ny, &found,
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
                        {
                            size_t ci = contributors[r[j].first_contributor + k];
                            while (c[ci].parent != SIZE_MAX)
                                ci = c[ci].parent;
                            expected[ci] = true;
                        }
                    }
                size_t n = 0;
                for (size_t j = 0; j < 5; ++j)
                    if (expected[j])
                        ++n;
                litryn_inspection_hit hit;
                CHECK(litryn_native_inspection_hit(v, d.identity, p, x, y,
                                                   (litryn_inspection_scratch){scratch, 16}, out,
                                                   16, &hit) == LITRYN_OK);
                CHECK(hit.ordinary == ordinary && hit.count == n);
                CHECK((hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET) ==
                      (suppliers == 1 || suppliers == 2));
                if (hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
                    CHECK(hit.edit_target == (suppliers == 1 ? 0u : 1u));
                CHECK(hit.outcome == (!matched              ? LITRYN_INSPECTION_NONE
                                      : !n                  ? LITRYN_INSPECTION_ORDINARY
                                      : n == 1 && !ordinary ? LITRYN_INSPECTION_UNIQUE
                                                            : LITRYN_INSPECTION_AMBIGUOUS));
                n = 0;
                for (size_t j = 0; j < 5; ++j)
                    if (expected[j])
                        CHECK(out[n++] == j);
            }
    size_t n = 0;
    size_t visits = 0;
    CHECK(litryn_native_inspection_coverage(v, d.identity, 1,
                                            (litryn_inspection_scratch){scratch, 16}, out, 16, &n,
                                            &visits) == LITRYN_OK &&
          n == 1 && out[0] == 1);
    CHECK(litryn_native_inspection_coverage(v, d.identity, 2,
                                            (litryn_inspection_scratch){scratch, 16}, out, 16, &n,
                                            &visits) == LITRYN_OK &&
          n == 1 && out[0] == 2);
    CHECK(litryn_native_inspection_coverage(v, d.identity, 4,
                                            (litryn_inspection_scratch){scratch, 16}, out, 16, &n,
                                            &visits) == LITRYN_OK &&
          n == 0);
    CHECK(litryn_native_inspection_coverage(v, d.identity, 0,
                                            (litryn_inspection_scratch){scratch, 16}, out, 16, &n,
                                            &visits) == LITRYN_OK &&
          n == 4 && out[0] == 1 && out[1] == 2 && out[2] == 4 && out[3] == 5);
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
          hit.outcome == LITRYN_INSPECTION_AMBIGUOUS && hit.count == 2 && out[0] == 0 &&
          out[1] == 3);
    {
        /* Deferred: hits and coverage refuse until prepared, a prepare refused at any allocation
         * leaves them refusing, and prepared they answer exactly as the eager decode does. */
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
                              (a_hit.outcome == b_hit.outcome && a_hit.count == b_hit.count &&
                               a_hit.visits == b_hit.visits &&
                               a_hit.first_region == b_hit.first_region &&
                               a_hit.region_count == b_hit.region_count &&
                               a_hit.edit_state == b_hit.edit_state &&
                               a_hit.edit_target == b_hit.edit_target &&
                               !memcmp(mine, theirs, a_hit.count * sizeof(size_t))));
                    }
                }
            }
            for (size_t component = 0; component < shown.component_count; ++component)
            {
                size_t mine[16];
                size_t theirs[16];
                size_t a_count = 0;
                size_t b_count = 0;
                size_t a_work = 0;
                size_t b_work = 0;
                CHECK(litryn_native_inspection_coverage(decoded, d.identity, component,
                                                        (litryn_inspection_scratch){scratch, 16},
                                                        mine, 16, &a_count, &a_work) ==
                          litryn_native_inspection_coverage(
                              lazy, d.identity, component, (litryn_inspection_scratch){scratch, 16},
                              theirs, 16, &b_count, &b_work) &&
                      a_count == b_count && a_work == b_work &&
                      !memcmp(mine, theirs, a_count * sizeof(size_t)));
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
    const unsigned char magic[] = {'L', 'N', 'I', 15, 'L', 'E', 0, 0};
    CHECK(memcmp(wire, magic, sizeof(magic)) == 0);
    wire[3] = 9;
    litryn_native_inspection *sentinel = decoded;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          10000, limits, &sentinel,
                                          NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == decoded);
    wire[3] = 14;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          10000, limits, &sentinel,
                                          NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == decoded);
    wire[3] = 15;
    /* Wire flags, topology, range and narrowing failures never replace a view. */
    const size_t offsets[] = {0,        4,        8,        16,       64,       72,       80,
                              88,       96,       104,      112,      120,      128,      136,
                              144,      152,      160,      168,      176,      184,      192,
                              264,      272,      344 + 24, 344 + 32, 344 + 40, 344 + 48, 344 + 56,
                              344 + 64, 344 + 72, 344 + 80, 344 + 88, 344 + 96};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
    {
        unsigned char saved_bytes[8];
        memcpy(saved_bytes, wire + offsets[i], 8);
        memset(wire + offsets[i], 255, 8);
        sentinel = decoded;
        /* Use zero for an invalid frame identity, paper width or self-parent. */
        if (offsets[i] == 16 || offsets[i] == 136 || offsets[i] == 264)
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
    /* 6 topology + 10 component + 7 region + 12 contributor/index + 8 internal tree records. */
    for (size_t axis = 0; axis < 3; ++axis)
    {
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_inspection_limits cap = limits;
            if (axis == 0)
            {
                cap.records = 44 + delta;
            }
            if (axis == 1)
                cap.storage_bytes = work.storage_bytes - 1 + delta;
            if (axis == 2)
                cap.depth = 1 + delta;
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
                cap.candidates = 1 + delta;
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
    for (size_t delta = 0; delta < 3; ++delta)
    {
        litryn_inspection_limits cap = limits;
        cap.coverage = 3 + delta;
        sentinel = NULL;
        CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, cap, &sentinel) ==
              LITRYN_OK);
        n = 123;
        visits = 456;
        out[0] = 789;
        CHECK(litryn_native_inspection_coverage(
                  sentinel, d.identity, 0, (litryn_inspection_scratch){scratch, 16}, out, 16, &n,
                  &visits) == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
        if (!delta)
            CHECK(n == 123 && visits == 456 && out[0] == 789);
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
    c[1].parent = SIZE_MAX;
    litryn_native_inspection *next = v;
    CHECK(litryn_native_inspection_create(test_allocator_make(&a), &d, limits, &next) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          next == v);
    memset(r, 0, sizeof(r));
    memset(contributors, 0, sizeof(contributors));
    CHECK(litryn_native_inspection_hit(v, d.identity, 0, 3, 5,
                                       (litryn_inspection_scratch){scratch, 16}, out, 16,
                                       &hit) == LITRYN_OK &&
          hit.outcome == LITRYN_INSPECTION_UNIQUE && out[0] == 0);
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
    puts("native inspection: 2430 exhaustive points, nested coverage, ambiguity, atomic queries "
         "and allocation retries");
    return true;
}

static bool locality(void)
{
    const size_t sizes[] = {1, 16, 256, 4096};
    for (size_t sample = 0; sample < 4; ++sample)
    {
        size_t n = sizes[sample];
        /* One chunk per page: more live allocations than the default bookkeeping. */
        static test_allocation tracking[8192];
        memset(tracking, 0, sizeof(tracking));
        test_allocator_state a = {.tracking = tracking, .tracking_capacity = 8192};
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
                  (litryn_inspection_limits){100000, 16000000, 10, 100000, 10, 10, false, false},
                  &v) == LITRYN_OK);
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(v, d.identity, 0, 0, 0, (litryn_inspection_scratch){0},
                                           NULL, 0, &hit) == LITRYN_OK);
        CHECK(hit.outcome == LITRYN_INSPECTION_ORDINARY && hit.region_count == 1 &&
              hit.first_region == 0 && hit.visits <= 25);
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
    const litryn_inspection_limits limits = {100, 100000, 10, 100, 10, 10, false, false};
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

/* Segments taken from another inspection are checked by their extent, page box and line boxes,
 * not region by region: assembled from an inspection's own chunks they equal it, outliving it,
 * and a line box moved past a region, or a count below a region's number, is still refused. */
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
    const litryn_inspection_limits limits = {1000, 1000000, 10, 1000, 10, 10, true, false};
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
            moved[4].right -= 1; /* Same line, other geometry: checked region by region. */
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
    puts("PASS segments of another inspection: equal records outliving it, moved line boxes and "
         "short counts still refused");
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
    litryn_inspection_limits limits = {100, 100000, 10, 100, 10, 10, false, false};
    litryn_native_inspection *v = NULL;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    litryn_i64 x = -1, y = -1;
    bool found = false;
    size_t work = 0;
    CHECK(litryn_native_inspection_nearest(v, d.identity, 0, 65, 55, &x, &y, &found, &work) ==
              LITRYN_OK &&
          found && x == 65 && y == 19 && work == 2);
    /* Narrowed to one frame the other is not there, even with the point inside its column. */
    CHECK(litryn_native_inspection_frame_nearest(v, d.identity, 0, 0, 65, 55, &x, &y, &found,
                                                 &work) == LITRYN_OK &&
          found && x == 19 && y == 55);
    litryn_inspection_hit hit;
    size_t scratch[4], components[4];
    const litryn_inspection_scratch space = {scratch, 4};
    CHECK(litryn_native_inspection_frame_hit(v, d.identity, 1, 0, 15, 55, space, components, 4,
                                             &hit) == LITRYN_OK &&
          hit.region_count == 0);
    CHECK(litryn_native_inspection_frame_hit(v, d.identity, 0, 0, 15, 55, space, components, 4,
                                             &hit) == LITRYN_OK &&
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
    CHECK(litryn_native_inspection_nearest(v, d.identity, 0, 30, 55, &x, &y, &found, &work) ==
              LITRYN_OK &&
          !found);
    litryn_native_inspection_destroy(v);
    limits.query_visits = 1;
    CHECK(litryn_native_inspection_create(litryn_allocator_system(), &d, limits, &v) == LITRYN_OK);
    x = y = -123;
    found = true;
    work = 999;
    CHECK(litryn_native_inspection_nearest(v, d.identity, 0, 30, 55, &x, &y, &found, &work) ==
              LITRYN_ERROR_LIMIT &&
          x == -123 && y == -123 && found && work == 999);
    litryn_native_inspection_destroy(v);
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--packet")))
        return 2;
    return queries(argc == 3 ? argv[2] : NULL) && locality() && direct_source_regions() &&
                   trusted_segments() && nearest_columns()
               ? 0
               : 1;
}
