#include "test_page_boxes.h"
#ifndef LITRYN_TEST_NATIVE_WORD_H
#define LITRYN_TEST_NATIVE_WORD_H
#include <inttypes.h>

static bool word_stop(const litryn_native_edit_cell *cells, size_t stop,
                      litryn_native_edit_stop *out, unsigned *flags)
{
    const litryn_native_edit_cell *c = &cells[stop / 2];
    bool right = stop % 2 != 0;
    if (c->suppressed ||
        (c->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER && right != c->singleton_right))
        return false;
    bool after = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && right != c->rtl;
    *out = (litryn_native_edit_stop){c->target,
                                     c->page,
                                     c->line,
                                     c->cluster,
                                     c->start + (after ? c->length : 0),
                                     stop,
                                     right ? c->right : c->left,
                                     c->top,
                                     c->bottom,
                                     after};
    *flags = after ? c->logical_after_word : c->logical_before_word;
    return true;
}

static litryn_native_edit_hit word_expected(const litryn_native_edit_cell *cells, size_t count,
                                            size_t stop, bool forward)
{
    litryn_native_edit_hit hit = {0};
    litryn_native_edit_stop from;
    unsigned flags;
    if (!word_stop(cells, stop, &from, &flags) ||
        cells[stop / 2].kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        return hit;
    size_t logical = forward ? SIZE_MAX : 0;
    bool have = false;
    bool preferred = false;
    for (size_t i = 0; i < 2 * count; ++i)
    {
        litryn_native_edit_stop c;
        if (!word_stop(cells, i, &c, &flags) || c.target != from.target ||
            !(flags & (forward ? LITRYN_NATIVE_WORD_END : LITRYN_NATIVE_WORD_START)) ||
            (forward ? c.logical <= from.logical : c.logical >= from.logical))
            continue;
        if (!have || (forward ? c.logical < logical : c.logical > logical))
        {
            have = true;
            logical = c.logical;
        }
    }
    if (!have)
        return hit;
    for (size_t i = 0; i < 2 * count; ++i)
    {
        litryn_native_edit_stop c;
        if (!word_stop(cells, i, &c, &flags) || c.target != from.target || c.logical != logical ||
            !(flags & (forward ? LITRYN_NATIVE_WORD_END : LITRYN_NATIVE_WORD_START)))
            continue;
        bool exact = c.after == forward;
        if (preferred && !exact)
            continue;
        if (hit.outcome == LITRYN_NATIVE_EDIT_NONE || (exact && !preferred))
        {
            hit.outcome = LITRYN_NATIVE_EDIT_CARET;
            hit.stop = c;
            preferred = exact;
        }
        else if (c.page != hit.stop.page || c.line != hit.stop.line || c.x != hit.stop.x ||
                 c.after != hit.stop.after)
            hit.outcome = LITRYN_NATIVE_EDIT_AMBIGUOUS;
    }
    return hit;
}

/* Where a move with no word edge left in its own text goes, worked out by hand from the cells of
 * word_oracle: forward the next paragraph's start in the group, backward the last word before, an
 * empty line being a place of its own; elsewhere the group ends and there is none. Right-to-left
 * lines are read the same way. */
static bool word_beyond(size_t stop, bool forward, size_t *destination)
{
    static const struct
    {
        size_t stop, destination;
        bool forward;
    } moves[] = {
        {5, 11, true},   /* 10, a line's end, over another group's line to the next word's, 16. */
        {10, 4, false},  /* From there, 14, back to the start of the word before it, 6. */
        {12, 16, true},  /* 18, a right-to-left line's end, to the next paragraph's start, 19. */
        {16, 13, false}, /* And back to the start of the word before it, 16. */
        {17, 18, true},  /* 21, the text's end, to the empty line. */
        {18, 16, false}, /* The empty line to the start of the word before it, 19. */
    };

    for (size_t i = 0; i < sizeof(moves) / sizeof(*moves); ++i)
        if (moves[i].stop == stop && moves[i].forward == forward)
        {
            *destination = moves[i].destination;
            return true;
        }
    return false;
}

static int word_scaling(void)
{
    const size_t sizes[] = {1, 32, 1024, 32768};
    for (size_t k = 0; k < sizeof(sizes) / sizeof(*sizes); ++k)
    {
        test_allocator_state memory = {0};
        size_t n = sizes[k];
        litryn_vector cells;
        CHECK(litryn_vector_init(&cells, test_allocator_make(&memory),
                                 sizeof(litryn_native_edit_cell),
                                 _Alignof(litryn_native_edit_cell)) == LITRYN_OK);
        for (size_t i = 0; i < n; ++i)
        {
            litryn_native_edit_cell c = {.target = 0,
                                         .page = (litryn_u32)(i / 32),
                                         .line = (litryn_u32)(i),
                                         .cluster = i,
                                         .start = 2 * i,
                                         .length = 1,
                                         .right = 10,
                                         .bottom = 10,
                                         .logical_before_word = LITRYN_NATIVE_WORD_START,
                                         .logical_after_word = LITRYN_NATIVE_WORD_END};
            CHECK(litryn_vector_append(&cells, &c, 1) == LITRYN_OK);
        }
        const litryn_inspection_identity identity = {1, 2, 3, 4, 5, 2 * n};
        litryn_page_box boxes_d[1024];
        test_page_boxes(boxes_d, (n + 31) / 32);
        const litryn_native_edit_descriptors d = {
            identity, 1, (n + 31) / 32, n, n, cells.data, n, boxes_d, false, NULL, NULL, NULL};
        const litryn_native_edit_limits limits = {10000,   400000, 200000,   64000000,
                                                  2000000, 200000, 64000000, 10000,
                                                  10000,   10000,  false,    false};
        litryn_native_edit *owner = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &owner) ==
              LITRYN_OK);
        size_t before = memory.attempts;
        size_t maximum = 0;
        const size_t probes[] = {0, n / 2, n - 1};
        for (size_t p = 0; p < 3; ++p)
            for (unsigned edge = 0; edge < 2; ++edge)
                for (unsigned direction = 0; direction < 2; ++direction)
                {
                    size_t cell = probes[p];
                    bool have = direction ? (!edge || cell + 1 < n) : (edge || cell);
                    size_t destination = direction ? 2 * (cell + edge) + 1 : 2 * (cell - !edge);
                    litryn_native_edit_hit hit;
                    CHECK(litryn_native_edit_word_move(owner, identity, 2 * cell + edge,
                                                       (litryn_native_edit_word_direction)direction,
                                                       &hit) == LITRYN_OK);
                    CHECK(hit.outcome ==
                          (have ? LITRYN_NATIVE_EDIT_CARET : LITRYN_NATIVE_EDIT_NONE));
                    if (have)
                        CHECK(hit.stop.id == destination);
                    if (hit.visits > maximum)
                        maximum = hit.visits;
                }
        CHECK(before == memory.attempts);
        size_t logarithm = 0;
        for (size_t m = 2 * n; m; m /= 2)
            ++logarithm;
        CHECK(maximum <= logarithm + 5);
        printf("word index scale cells=%zu records=%zu retained=%zu word_bytes=%zu "
               "construction=%zu max_query=%zu allocations=0\n",
               n, litryn_native_edit_word_records(owner), litryn_native_edit_storage(owner),
               litryn_native_edit_word_storage(owner), litryn_native_edit_construction(owner),
               maximum);
        litryn_native_edit_destroy(owner);
        litryn_vector_destroy(&cells);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return 0;
}

static int word_oracle(const char *filename, const char *answers)
{
    CHECK(word_scaling() == 0);
    const litryn_inspection_identity id = {1, 2, 3, 4, 5, 6};
    litryn_native_edit_cell cells[] = {{.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 0,
                                        .start = 0,
                                        .length = 5,
                                        .left = 0,
                                        .top = 0,
                                        .right = 50,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 1,
                                        .logical_after_word = 2},
                                       {.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 1,
                                        .start = 5,
                                        .length = 1,
                                        .left = 50,
                                        .top = 0,
                                        .right = 60,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 2,
                                        .logical_after_word = 1},
                                       {.target = 0,
                                        .page = 0,
                                        .line = 0,
                                        .cluster = 2,
                                        .start = 6,
                                        .length = 4,
                                        .left = 60,
                                        .top = 0,
                                        .right = 100,
                                        .bottom = 10,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 1,
                                        .logical_after_word = 2},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 3,
                                        .start = 12,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 1,
                                        .logical_before_word = 1,
                                        .logical_after_word = 2},
                                       {.target = 1,
                                        .page = 0,
                                        .line = 1,
                                        .cluster = 4,
                                        .start = 10,
                                        .length = 2,
                                        .left = 20,
                                        .top = 20,
                                        .right = 40,
                                        .bottom = 30,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 1,
                                        .logical_before_word = 1,
                                        .logical_after_word = 3},
                                       {.target = 2,
                                        .page = 0,
                                        .line = 2,
                                        .cluster = 5,
                                        .start = 14,
                                        .length = 2,
                                        .left = INT64_MIN,
                                        .top = 40,
                                        .right = INT64_MAX,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 1,
                                        .logical_after_word = 3},
                                       {.target = 2,
                                        .page = 1,
                                        .line = 3,
                                        .cluster = 6,
                                        .start = 16,
                                        .length = 2,
                                        .left = 0,
                                        .top = 0,
                                        .right = 20,
                                        .bottom = 10,
                                        .rtl = true,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 3,
                                        .logical_after_word = 2},
                                       {.target = 3,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 7,
                                        .start = 18,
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
                                       {.target = 3,
                                        .page = 1,
                                        .line = 4,
                                        .cluster = 8,
                                        .start = 19,
                                        .length = 2,
                                        .left = 0,
                                        .top = 20,
                                        .right = 20,
                                        .bottom = 30,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_TEXT_CLUSTER,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 1,
                                        .logical_after_word = 2,
                                        .paragraph_start = true},
                                       {.target = 4,
                                        .page = 1,
                                        .line = 5,
                                        .cluster = SIZE_MAX,
                                        .start = 21,
                                        .length = 0,
                                        .left = 0,
                                        .top = 40,
                                        .right = 100,
                                        .bottom = 50,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0},
                                       {.target = 5,
                                        .page = 1,
                                        .line = 6,
                                        .cluster = SIZE_MAX,
                                        .start = 22,
                                        .length = 0,
                                        .left = 20,
                                        .top = 60,
                                        .right = 100,
                                        .bottom = 70,
                                        .rtl = false,
                                        .suppressed = false,
                                        .kind = LITRYN_NATIVE_EDIT_VACANT_GAP,
                                        .singleton_right = false,
                                        .navigation_group = 0,
                                        .logical_before_word = 0,
                                        .logical_after_word = 0}};
    const size_t count = sizeof(cells) / sizeof(*cells);
    litryn_page_box boxes_d[2];
    test_page_boxes(boxes_d, 2);
    const litryn_native_edit_descriptors d = {id,    6,       2,     7,    9,    cells,
                                              count, boxes_d, false, NULL, NULL, NULL};
    const litryn_native_edit_limits limits = {20,     100, 100, 1000000, 10000, 100,
                                              100000, 20,  20,  20,      false, false};
    test_allocator_state memory = {0};
    litryn_native_edit *owner = NULL;
    CHECK(litryn_native_edit_create(test_allocator_make(&memory), &d, limits, &owner) == LITRYN_OK);
    size_t sites = memory.attempts;
    size_t cases = 0;
    size_t crossed = 0;
    size_t maximum = 0;
    size_t max_stop = 0;
    unsigned max_direction = 0;
    FILE *rows = answers ? fopen(answers, "w") : NULL;
    CHECK(!answers || rows);
    for (size_t stop = 0; stop < count * 2; ++stop)
    {
        litryn_native_edit_stop from;
        unsigned flags;
        bool valid = word_stop(cells, stop, &from, &flags);
        for (unsigned direction = 0; direction < 2; ++direction)
        {
            litryn_native_edit_hit h = {.visits = 999};
            litryn_result result = litryn_native_edit_word_move(
                owner, id, stop, (litryn_native_edit_word_direction)direction, &h);
            if (!valid)
            {
                CHECK(result == LITRYN_ERROR_INVALID_ARGUMENT && h.visits == 999);
                continue;
            }
            litryn_native_edit_hit expected = word_expected(cells, count, stop, direction != 0);
            size_t beyond;
            if (expected.outcome == LITRYN_NATIVE_EDIT_NONE &&
                word_beyond(stop, direction != 0, &beyond))
            {
                CHECK(result == LITRYN_OK && h.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      h.stop.id == beyond && h.stop.target != from.target);
                ++crossed;
            }
            else
            {
                CHECK(result == LITRYN_OK && h.outcome == expected.outcome);
                if (h.outcome == LITRYN_NATIVE_EDIT_CARET)
                    CHECK(h.stop.id == expected.stop.id && h.stop.target == from.target);
            }
            CHECK(memory.attempts == sites);
            if (h.visits > maximum)
            {
                maximum = h.visits;
                max_stop = stop;
                max_direction = direction;
            }
            if (rows)
                fprintf(rows, "%zu %u %u %zu %zu %zu %zu %" PRId64 " %zu %u %zu\n", stop, direction,
                        (unsigned)h.outcome, h.stop.id, h.stop.target, h.stop.page, h.stop.line,
                        h.stop.x, h.stop.logical, h.stop.after ? 1u : 0u, h.visits);
            ++cases;
        }
    }
    CHECK(!rows || !fclose(rows));
    CHECK(crossed == 6);
    for (size_t site = 1; site <= sites; ++site)
    {
        test_allocator_state failure = {.fail_on_attempt = site};
        litryn_native_edit *candidate = owner;
        CHECK(litryn_native_edit_create(test_allocator_make(&failure), &d, limits, &candidate) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == owner && !failure.live_count);
        failure.fail_on_attempt = 0;
        CHECK(litryn_native_edit_create(test_allocator_make(&failure), &d, limits, &candidate) ==
              LITRYN_OK);
        litryn_native_edit_destroy(candidate);
        CHECK(!failure.live_count && !failure.metadata_error);
    }
    for (unsigned kind = 0; kind < 3; ++kind)
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_native_edit_limits l = limits;
            if (!kind)
                l.storage_bytes = litryn_native_edit_storage(owner) - 1 + delta;
            else if (kind == 1)
                l.construction_visits = litryn_native_edit_construction(owner) - 1 + delta;
            else
                l.visits = maximum - 1 + delta;
            litryn_native_edit *candidate = owner;
            litryn_result r =
                litryn_native_edit_create(test_allocator_make(&memory), &d, l, &candidate);
            if (kind < 2 && !delta)
                CHECK(r == LITRYN_ERROR_LIMIT && candidate == owner);
            else
            {
                CHECK(r == LITRYN_OK);
                litryn_native_edit_hit h = {.visits = 999};
                r = litryn_native_edit_word_move(
                    candidate, id, max_stop, (litryn_native_edit_word_direction)max_direction, &h);
                if (kind == 2 && !delta)
                    CHECK(r == LITRYN_ERROR_LIMIT && h.visits == 999);
                else
                    CHECK(r == LITRYN_OK);
                litryn_native_edit_destroy(candidate);
            }
        }
    litryn_native_edit_hit h = {.visits = 999};
    litryn_inspection_identity stale = id;
    ++stale.frame;
    CHECK(litryn_native_edit_word_move(owner, stale, 0, LITRYN_NATIVE_EDIT_WORD_FORWARD, &h) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          h.visits == 999);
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
        id, 2, 7, 9, &component, 1, regions, nr, contributors, nr, 6, .page_boxes = d.page_boxes};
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
    printf("word oracle: %zu cases, %zu allocation sites, %zu word bytes, %zu max visits, zero "
           "query allocations\n",
           cases, sites, litryn_native_edit_word_storage(owner), maximum);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(decoded);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(inspection);
    litryn_native_edit_destroy(owner);
    CHECK(!memory.live_count && !memory.metadata_error);
    return 0;
}
#endif
