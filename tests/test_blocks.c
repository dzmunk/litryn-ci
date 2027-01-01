#include "blocks.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

typedef struct test_record
{
    size_t id;
    litryn_block_metric metric;
} test_record;

static litryn_block_metric measure_record(const void *entry)
{
    return ((const test_record *)entry)->metric;
}

static test_record make_record(size_t id)
{
    test_record record = {0};
    record.id = id;
    record.metric.sum[0] = id % 7 == 0 ? 0 : id % 5 + 1;
    record.metric.sum[1] = id % 3 == 0 ? 0 : 1;
    record.metric.sum[2] = id % 11 == 0 ? 1 : 0;
    record.metric.sum[3] = id % 4;
    record.metric.sum[4] = id % 19 == 0 ? 3 : 0;
    record.metric.sum[5] = id % 2;
    /* Forward mostly, back past everything before now and then: the running sum wraps. */
    record.metric.sum[LITRYN_BLOCK_DISPLACEMENT] = id % 23 == 5 ? (size_t)0 - 40 * id : 3 * id + 1;
    /* The least of all once, the others often. */
    record.metric.maximum = id * 7919 % 1009 + 1;
    record.metric.minimum = id == 1234 ? 0 : 1 + id % 13;
    /* Flags of every density: often, rarely, and one entry alone. */
    record.metric.flags =
        (id % 17 == 0 ? 1u : 0u) | (id % 1009 == 3 ? 2u : 0u) | (id == 4321 ? 4u : 0u);
    return record;
}

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (right > SIZE_MAX - left)
        return false;
    *out = left + right;
    return true;
}

static bool build_records(litryn_blocks *blocks, litryn_allocator allocator, size_t first,
                          size_t count)
{
    CHECK(litryn_blocks_init(blocks, allocator, sizeof(test_record), measure_record) == LITRYN_OK);
    for (size_t index = 0; index < count; ++index)
    {
        const test_record record = make_record(first + index);
        CHECK(litryn_blocks_append(blocks, &record) == LITRYN_OK);
    }
    CHECK(litryn_blocks_finish(blocks) == LITRYN_OK);
    CHECK(litryn_blocks_check(blocks) == LITRYN_OK);
    return true;
}

static bool verify_sequence(const litryn_blocks *blocks, const test_record *expected, size_t count)
{
    size_t prefix[LITRYN_BLOCK_METRICS] = {0, 0, 0};
    litryn_blocks_cursor cursor;
    CHECK(blocks->count == count);
    CHECK(litryn_blocks_check(blocks) == LITRYN_OK);
    CHECK(litryn_blocks_cursor_begin(blocks, 0, &cursor) == LITRYN_OK);
    for (size_t index = 0; index <= count; ++index)
    {
        size_t actual[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(blocks, index, actual);
        CHECK(memcmp(actual, prefix, sizeof(actual)) == 0);
        if (index == count)
            break;
        const test_record *record = litryn_blocks_get(blocks, index);
        litryn_blocks_place place;
        litryn_blocks_place_at(blocks, index, &place);
        CHECK(place.first <= index && index - place.first < place.count &&
              place.count <= count - place.first);
        CHECK(record == &((const test_record *)place.run)[index - place.first]);
        CHECK(place.index == index && !memcmp(place.prefix, prefix, sizeof prefix));
        const test_record *sequential = litryn_blocks_cursor_get(&cursor);
        CHECK(record->id == expected[index].id && sequential->id == expected[index].id);
        CHECK(memcmp(&record->metric, &expected[index].metric, sizeof(record->metric)) == 0);
        prefix[LITRYN_BLOCK_DISPLACEMENT] += expected[index].metric.sum[LITRYN_BLOCK_DISPLACEMENT];
        for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
            CHECK(add_size(prefix[metric], expected[index].metric.sum[metric], &prefix[metric]));
        if (index + 1 < count)
            CHECK(litryn_blocks_cursor_next(&cursor));
    }
    if (count == 0)
        CHECK(litryn_blocks_cursor_get(&cursor) == NULL);
    else
    {
        CHECK(((const test_record *)litryn_blocks_cursor_get(&cursor))->id ==
              expected[count - 1].id);
        CHECK(!litryn_blocks_cursor_next(&cursor));
        CHECK(litryn_blocks_cursor_get(&cursor) == NULL);
    }
    return true;
}

static size_t expected_find(const test_record *records, size_t count, size_t metric, size_t unit)
{
    size_t prefix = 0;
    for (size_t index = 0; index < count; ++index)
    {
        if (records[index].metric.sum[metric] > unit - prefix)
            return index;
        prefix += records[index].metric.sum[metric];
    }
    return count;
}

/* The place of a unit is the place of the entry holding it (verify_sequence proves those). */
static bool check_place(const litryn_blocks *blocks, const test_record *records, size_t count,
                        size_t metric, size_t unit)
{
    if (unit == blocks->total[metric])
        return true;
    litryn_blocks_place by_unit;
    litryn_blocks_place by_index;
    litryn_blocks_place_of(blocks, metric, unit, &by_unit);
    litryn_blocks_place_at(blocks, expected_find(records, count, metric, unit), &by_index);
    CHECK(by_unit.run == by_index.run && by_unit.first == by_index.first &&
          by_unit.count == by_index.count && by_unit.index == by_index.index &&
          !memcmp(by_unit.prefix, by_index.prefix, sizeof by_unit.prefix));
    return true;
}

static size_t expected_previous(const test_record *records, size_t before, size_t ceiling,
                                uint64_t mask)
{
    while (before != 0)
    {
        --before;
        if (records[before].metric.minimum < ceiling || (records[before].metric.flags & mask))
            return before;
    }
    return SIZE_MAX;
}

static size_t expected_flagged(const test_record *records, size_t count, size_t from, uint64_t mask)
{
    for (; from < count; ++from)
    {
        if (records[from].metric.flags & mask)
            return from;
    }
    return SIZE_MAX;
}

/* Group the same slices as (A B) C and A (B C). Compare each result
 * with the flat records, including searches on both sides of each cut. */
static bool regroup(const litryn_blocks *source, const test_record *records, size_t a, size_t b)
{
    const size_t count = source->count;
    for (size_t right = 0; right < 2; ++right)
    {
        litryn_blocks pair = {0}, all = {0};
        CHECK(litryn_blocks_init(&pair, source->allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_init(&all, source->allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        const size_t first = right ? a : 0;
        const size_t middle = right ? b : a;
        const size_t end = right ? count : b;
        CHECK(litryn_blocks_share(&pair, source, first, middle - first) == LITRYN_OK);
        CHECK(litryn_blocks_share(&pair, source, middle, end - middle) == LITRYN_OK);
        CHECK(litryn_blocks_share(&all, source, 0, first) == LITRYN_OK);
        CHECK(litryn_blocks_share(&all, &pair, 0, pair.count) == LITRYN_OK);
        CHECK(litryn_blocks_share(&all, source, end, count - end) == LITRYN_OK);
        litryn_blocks_destroy(&pair);
        CHECK(verify_sequence(&all, records, count));
        CHECK(!all.work.payload_records_copied && !all.work.payload_records_appended);
        const size_t at[] = {0, a - 1, a, a + 1, b - 1, b, b + 1, count};
        for (size_t i = 0; i < sizeof(at) / sizeof(at[0]); ++i)
        {
            for (uint64_t mask = 1; mask < 8; ++mask)
            {
                CHECK(litryn_blocks_find_flagged(&all, at[i], mask) ==
                      expected_flagged(records, count, at[i], mask));
            }
            for (size_t ceiling = 0; ceiling < 15; ++ceiling)
            {
                CHECK(litryn_blocks_find_previous_minimum(&all, at[i], ceiling) ==
                      expected_previous(records, at[i], ceiling, 0));
            }
            for (uint64_t mask = 0; mask < 8; ++mask)
            {
                CHECK(litryn_blocks_find_previous_flagged(&all, at[i], mask) ==
                      expected_previous(records, at[i], 0, mask));
            }
        }
        litryn_blocks_destroy(&all);
    }
    return true;
}

/* A valid slice can overflow a sum when joined to another. Refuse
 * the same way as appending its record, leaving both inputs usable. */
static bool sum_limits(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    {
        /* The displacement alone wraps, appended or shared. */
        litryn_blocks left = {0}, right = {0};
        test_record back = {0};
        back.metric.sum[LITRYN_BLOCK_DISPLACEMENT] = SIZE_MAX;
        CHECK(litryn_blocks_init(&left, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_init(&right, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_append(&left, &back) == LITRYN_OK &&
              litryn_blocks_append(&left, &back) == LITRYN_OK);
        CHECK(litryn_blocks_append(&right, &back) == LITRYN_OK &&
              litryn_blocks_finish(&right) == LITRYN_OK);
        CHECK(litryn_blocks_share(&left, &right, 0, 1) == LITRYN_OK);
        CHECK(left.total[LITRYN_BLOCK_DISPLACEMENT] == SIZE_MAX - 2 &&
              litryn_blocks_check(&left) == LITRYN_OK);
        litryn_blocks_destroy(&left);
        litryn_blocks_destroy(&right);
    }
    for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
    {
        litryn_blocks left = {0}, right = {0};
        CHECK(litryn_blocks_init(&left, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_init(&right, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        test_record full = {.metric = {.minimum = UINT64_MAX}};
        test_record extra = {.id = 1, .metric = {.flags = UINT64_MAX}};
        full.metric.sum[metric] = SIZE_MAX;
        extra.metric.sum[metric] = 1;
        CHECK(litryn_blocks_append(&left, &full) == LITRYN_OK);
        CHECK(litryn_blocks_append(&left, &extra) == LITRYN_ERROR_OVERFLOW);
        CHECK(litryn_blocks_finish(&left) == LITRYN_OK);
        CHECK(litryn_blocks_append(&right, &extra) == LITRYN_OK);
        CHECK(litryn_blocks_finish(&right) == LITRYN_OK);
        CHECK(litryn_blocks_share(&left, &right, 0, 1) == LITRYN_ERROR_OVERFLOW);
        CHECK(verify_sequence(&left, &full, 1) && verify_sequence(&right, &extra, 1));
        CHECK(left.flags == 0 && right.flags == UINT64_MAX);
        CHECK(litryn_blocks_find(&left, metric, SIZE_MAX - 1) == 0);
        CHECK(litryn_blocks_find(&left, metric, SIZE_MAX) == 1);
        /* Force the join through an internal node as well. */
        const test_record zero = {.metric = {.minimum = UINT64_MAX}};
        const size_t records = LITRYN_BLOCK_CAPACITY * LITRYN_BLOCK_VIEW_LEAF_CAPACITY + 1;
        for (size_t i = 1; i < records; ++i)
        {
            CHECK(litryn_blocks_append(&right, &zero) == LITRYN_OK);
        }
        CHECK(litryn_blocks_finish(&right) == LITRYN_OK);
        CHECK(litryn_blocks_share(&left, &right, 0, records) == LITRYN_ERROR_OVERFLOW);
        CHECK(verify_sequence(&left, &full, 1));
        CHECK(right.count == records && right.total[metric] == 1 &&
              litryn_blocks_check(&right) == LITRYN_OK);
        litryn_blocks_destroy(&left);
        litryn_blocks_destroy(&right);
        CHECK(!state.metadata_error && state.live_count == 0);
    }
    return true;
}

/* As many entries as litryn_blocks_together says lie at the same addresses in both sequences, and
 * it finds some wherever the two at i and j do. */
static bool check_together(const litryn_blocks *a, size_t i, const litryn_blocks *b, size_t j)
{
    const size_t count = litryn_blocks_together(a, i, b, j);
    CHECK(count <= a->count - i && count <= b->count - j);
    const bool held = i < a->count && j < b->count;
    CHECK((count != 0) == (held && litryn_blocks_get(a, i) == litryn_blocks_get(b, j)));
    CHECK(!count || (litryn_blocks_get(a, i + count / 2) == litryn_blocks_get(b, j + count / 2) &&
                     litryn_blocks_get(a, i + count - 1) == litryn_blocks_get(b, j + count - 1)));
    return true;
}

/* What an edited sequence shares with the one before it is found on both sides of the edit, each
 * side in a few steps, and nothing where the records are only alike. */
static bool entries_together(void)
{
    enum
    {
        COUNT = LITRYN_BLOCK_CAPACITY * LITRYN_BLOCK_VIEW_LEAF_CAPACITY * 3 + 17,
        CUT = COUNT / 2 + 5,
        TAKEN = 5,
        PUT = 3
    };

    litryn_blocks was = {0};
    litryn_blocks alike = {0};
    litryn_blocks now = {0};
    CHECK(build_records(&was, litryn_allocator_system(), 0, COUNT));
    CHECK(build_records(&alike, litryn_allocator_system(), 0, COUNT));
    CHECK(litryn_blocks_init(&now, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    CHECK(litryn_blocks_share(&now, &was, 0, CUT) == LITRYN_OK);
    for (size_t k = 0; k < PUT; ++k)
    {
        const test_record put = make_record(COUNT + k);
        CHECK(litryn_blocks_append(&now, &put) == LITRYN_OK);
    }
    CHECK(litryn_blocks_share(&now, &was, CUT + TAKEN, COUNT - CUT - TAKEN) == LITRYN_OK);
    CHECK(litryn_blocks_finish(&now) == LITRYN_OK);
    for (size_t i = 0; i <= COUNT; ++i)
    {
        CHECK(check_together(&was, i, &was, i) && check_together(&was, i, &alike, i));
        for (size_t j = i > TAKEN ? i - TAKEN : 0; j <= i + 1 && j <= now.count; ++j)
        {
            CHECK(check_together(&was, i, &now, j) && check_together(&now, j, &was, i));
        }
    }
    for (size_t side = 0; side < 2; ++side)
    {
        size_t steps = 0;
        size_t at = side ? CUT + TAKEN + LITRYN_BLOCK_CAPACITY : 0;
        const size_t end = side ? COUNT : CUT - LITRYN_BLOCK_CAPACITY;
        for (; at < end; ++steps)
        {
            const size_t count =
                litryn_blocks_together(&was, at, &now, side ? at - TAKEN + PUT : at);
            CHECK(count);
            at += count;
        }
        CHECK(steps <= 2 * LITRYN_BLOCK_VIEW_LEAF_CAPACITY);
    }
    litryn_blocks_destroy(&now);
    litryn_blocks_destroy(&alike);
    litryn_blocks_destroy(&was);
    return true;
}

static bool metric_queries(void)
{
    enum
    {
        COUNT = LITRYN_BLOCK_CAPACITY * LITRYN_BLOCK_VIEW_LEAF_CAPACITY * 3 + 17
    };

    test_record *records = NULL;
    litryn_blocks blocks = {0};
    CHECK(litryn_allocate(litryn_allocator_system(), COUNT * sizeof(*records),
                          _Alignof(test_record), (void **)&records) == LITRYN_OK);
    for (size_t index = 0; index < COUNT; ++index)
        records[index] = make_record(index);
    CHECK(build_records(&blocks, litryn_allocator_system(), 0, COUNT));
    CHECK(verify_sequence(&blocks, records, COUNT));
    CHECK(regroup(&blocks, records, LITRYN_BLOCK_CAPACITY - 1, 4321));
    CHECK(regroup(&blocks, records, 4321, 4321));
    for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
    {
        for (size_t unit = 0; unit <= blocks.total[metric]; ++unit)
        {
            litryn_blocks_work work = {0};
            CHECK(litryn_blocks_find_counted(&blocks, metric, unit, &work) ==
                  expected_find(records, COUNT, metric, unit));
            CHECK(check_place(&blocks, records, COUNT, metric, unit));
            CHECK(work.query_records_measured <= 2 * LITRYN_BLOCK_MARK_STRIDE);
        }
    }
    for (size_t before = 0; before <= COUNT; before += 37)
    {
        for (size_t ceiling = 0; ceiling < 15; ++ceiling)
        {
            litryn_blocks_work work = {0};
            CHECK(litryn_blocks_find_previous_minimum_counted(&blocks, before, ceiling, &work) ==
                  expected_previous(records, before, ceiling, 0));
            CHECK(work.query_records_measured <= 2 * LITRYN_BLOCK_MARK_STRIDE);
        }
    }
    CHECK(blocks.flags == 7);
    for (size_t from = 0; from <= COUNT; from += 29)
    {
        for (uint64_t mask = 0; mask < 8; ++mask)
            CHECK(litryn_blocks_find_flagged(&blocks, from, mask) ==
                  expected_flagged(records, COUNT, from, mask));
    }
    {
        litryn_blocks_work work = {0};
        size_t prefix[LITRYN_BLOCK_METRICS];
        CHECK(((const test_record *)litryn_blocks_get_counted(&blocks, COUNT / 2, &work))->id ==
              COUNT / 2);
        litryn_blocks_prefix_counted(&blocks, COUNT / 2 + 3, prefix, &work);
        CHECK(litryn_blocks_find_counted(&blocks, 0, prefix[0], &work) <= COUNT);
        CHECK(litryn_blocks_find_previous_minimum_counted(&blocks, COUNT / 2, 5, &work) ==
              expected_previous(records, COUNT / 2, 5, 0));
        CHECK(litryn_blocks_check_counted(&blocks, &work) == LITRYN_OK);
        CHECK(work.query_index_nodes != 0 && work.query_descriptors != 0 &&
              work.query_records_measured != 0 && work.validation_index_nodes != 0 &&
              work.validation_descriptors == litryn_blocks_view_count(&blocks) &&
              work.validation_records == COUNT);
    }
    _Static_assert(sizeof(test_record) * LITRYN_BLOCK_MARK_STRIDE >=
                       7u * LITRYN_BLOCK_METRICS * sizeof(size_t),
                   "test records take the least mark stride");
    for (size_t index = 0; index <= COUNT; ++index)
    {
        litryn_blocks_work work = {0};
        size_t prefix[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix_counted(&blocks, index, prefix, &work);
        CHECK(work.query_records_measured < LITRYN_BLOCK_MARK_STRIDE);
    }
    CHECK(litryn_blocks_test_adjust_root_sum(&blocks, 0, 1) == LITRYN_OK);
    CHECK(litryn_blocks_check(&blocks) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_blocks_test_adjust_root_sum(&blocks, 0, -1) == LITRYN_OK);
    CHECK(litryn_blocks_check(&blocks) == LITRYN_OK);
    litryn_blocks_destroy(&blocks);
    litryn_deallocate(litryn_allocator_system(), records, COUNT * sizeof(*records),
                      _Alignof(test_record));
    return true;
}

static bool empty_sequence(void)
{
    litryn_blocks blocks = {0};
    litryn_blocks_cursor cursor;
    litryn_blocks_index_info info;
    size_t prefix[LITRYN_BLOCK_METRICS] = {1, 1, 1};
    CHECK(litryn_blocks_init(&blocks, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    CHECK(litryn_blocks_finish(&blocks) == LITRYN_OK);
    CHECK(litryn_blocks_check(&blocks) == LITRYN_OK);
    CHECK(litryn_blocks_index_info_get(&blocks, &info) == LITRYN_OK);
    CHECK(info.records == 0 && info.views == 0 && info.nodes == 0 && info.height == 0);
    litryn_blocks_prefix(&blocks, 0, prefix);
    CHECK(prefix[0] == 0 && prefix[1] == 0 && prefix[2] == 0);
    CHECK(litryn_blocks_find(&blocks, 0, 0) == 0);
    CHECK(litryn_blocks_find_previous_minimum(&blocks, 0, 1) == SIZE_MAX);
    CHECK(litryn_blocks_cursor_begin(&blocks, 0, &cursor) == LITRYN_OK);
    CHECK(litryn_blocks_cursor_get(&cursor) == NULL && !litryn_blocks_cursor_next(&cursor));
    litryn_blocks_destroy(&blocks);
    return true;
}

static bool slices_and_ownership(void)
{
    enum
    {
        COUNT = 7000,
        PART = 3000
    };

    test_record *expected = NULL;
    litryn_blocks old = {0};
    litryn_blocks slice = {0};
    litryn_blocks copied = {0};
    test_allocator_state other_state = {0};
    const litryn_allocator other = test_allocator_make(&other_state);
    CHECK(litryn_allocate(litryn_allocator_system(), PART * sizeof(*expected),
                          _Alignof(test_record), (void **)&expected) == LITRYN_OK);
    CHECK(build_records(&old, litryn_allocator_system(), 0, COUNT));
    CHECK(litryn_blocks_init(&slice, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    CHECK(litryn_blocks_share(&slice, &old, 0, 64) == LITRYN_OK);
    CHECK(litryn_blocks_share(&slice, &old, 64, 64) == LITRYN_OK);
    CHECK(litryn_blocks_view_count(&slice) == 1);
    CHECK(litryn_blocks_share(&slice, &old, 1000, PART - 128) == LITRYN_OK);
    for (size_t index = 0; index < 128; ++index)
        expected[index] = make_record(index);
    for (size_t index = 128; index < PART; ++index)
        expected[index] = make_record(1000 + index - 128);
    CHECK(verify_sequence(&slice, expected, PART));
    for (size_t index = 0; index <= PART; ++index)
    {
        litryn_blocks_work work = {0};
        size_t prefix[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix_counted(&slice, index, prefix, &work);
        CHECK(work.query_records_measured < 2 * LITRYN_BLOCK_MARK_STRIDE);
    }
    for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
    {
        for (size_t unit = 0; unit <= slice.total[metric]; ++unit)
        {
            litryn_blocks_work work = {0};
            CHECK(litryn_blocks_find_counted(&slice, metric, unit, &work) ==
                  expected_find(expected, PART, metric, unit));
            CHECK(check_place(&slice, expected, PART, metric, unit));
            CHECK(work.query_records_measured <= 2 * LITRYN_BLOCK_MARK_STRIDE);
        }
    }
    CHECK(litryn_blocks_share(&copied, &old, 0, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_blocks_init(&copied, other, sizeof(test_record), measure_record) == LITRYN_OK);
    CHECK(litryn_blocks_share(&copied, &old, 0, 100) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_blocks_copy(&copied, &old, 73, 250) == LITRYN_OK);
    CHECK(litryn_blocks_finish(&copied) == LITRYN_OK);
    for (size_t index = 0; index < 250; ++index)
        expected[index] = make_record(73 + index);
    CHECK(verify_sequence(&copied, expected, 250));
    litryn_blocks_destroy(&old);
    for (size_t index = 0; index < PART; ++index)
    {
        const size_t expected_id = index < 128 ? index : 1000 + index - 128;
        CHECK(((const test_record *)litryn_blocks_get(&slice, index))->id == expected_id);
    }
    CHECK(litryn_blocks_check(&slice) == LITRYN_OK);
    litryn_blocks_destroy(&slice);
    litryn_blocks_destroy(&copied);
    CHECK(other_state.live_count == 0 && !other_state.metadata_error);
    litryn_deallocate(litryn_allocator_system(), expected, PART * sizeof(*expected),
                      _Alignof(test_record));
    return true;
}

/* Many holders keep a sequence of an entry or two each: its index has room for its one view, not
 * for the most a leaf may hold. */
static bool short_sequence_is_small(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_blocks one;
    CHECK(build_records(&one, allocator, 0, 1));
    CHECK(test_allocator_live_bytes(&state) <
          LITRYN_BLOCK_VIEW_LEAF_CAPACITY * sizeof(litryn_block_view));
    litryn_blocks_destroy(&one);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool append_after_share(void)
{
    litryn_blocks old = {0};
    litryn_blocks next = {0};
    test_record expected[301];
    CHECK(build_records(&old, litryn_allocator_system(), 0, 300));
    CHECK(litryn_blocks_init(&next, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    CHECK(litryn_blocks_share(&next, &old, 0, old.count) == LITRYN_OK);
    for (size_t index = 0; index < 300; ++index)
        expected[index] = make_record(index);
    expected[300] = make_record(10000);
    CHECK(litryn_blocks_append(&next, &expected[300]) == LITRYN_OK);
    CHECK(litryn_blocks_finish(&next) == LITRYN_OK);
    CHECK(verify_sequence(&old, expected, 300));
    CHECK(verify_sequence(&next, expected, 301));
    litryn_blocks_destroy(&next);
    CHECK(verify_sequence(&old, expected, 300));
    litryn_blocks_destroy(&old);
    return true;
}

/* An entry's place is found, by its index and by a unit it holds, and the last one before it with a
 * minimum or a flag, while entries still wait to join the index, behind shared ones or with nothing
 * before them, and past as many as wait at a time. */
static bool unfinished_places(void)
{
    enum
    {
        SHARED = 700,
        WAITING = LITRYN_BLOCK_PENDING_VIEWS * LITRYN_BLOCK_CAPACITY + 300
    };

    litryn_blocks old;
    CHECK(build_records(&old, litryn_allocator_system(), 0, SHARED));
    for (size_t shared = 0; shared <= SHARED; shared += SHARED)
    {
        litryn_blocks blocks;
        CHECK(litryn_blocks_init(&blocks, litryn_allocator_system(), sizeof(test_record),
                                 measure_record) == LITRYN_OK &&
              litryn_blocks_share(&blocks, &old, 0, shared) == LITRYN_OK);
        for (size_t count = shared + 1; count <= shared + WAITING; ++count)
        {
            const test_record next = make_record(count - 1);
            CHECK(litryn_blocks_append(&blocks, &next) == LITRYN_OK);
            CHECK(blocks.pending.length <= LITRYN_BLOCK_PENDING_VIEWS);
            size_t before[LITRYN_BLOCK_METRICS] = {0};
            size_t least[15];
            size_t flagged[8];
            memset(least, 0xff, sizeof(least));
            memset(flagged, 0xff, sizeof(flagged));
            for (size_t i = 0; (count % 97 == 0 || count == shared + WAITING) && i < count; ++i)
            {
                const test_record record = make_record(i);
                for (size_t k = 0; k < sizeof(least) / sizeof(least[0]); ++k)
                {
                    CHECK(litryn_blocks_find_previous_minimum(&blocks, i, k) == least[k]);
                    least[k] = record.metric.minimum < k ? i : least[k];
                }
                for (size_t k = 0; k < sizeof(flagged) / sizeof(flagged[0]); ++k)
                {
                    CHECK(litryn_blocks_find_previous_flagged(&blocks, i, k) == flagged[k]);
                    flagged[k] = record.metric.flags & k ? i : flagged[k];
                }
                litryn_blocks_place place;
                litryn_blocks_place_at(&blocks, i, &place);
                CHECK(place.index == i && i - place.first < place.count &&
                      ((const test_record *)place.run)[i - place.first].id == i &&
                      !memcmp(place.prefix, before, sizeof(before)));
                for (size_t metric = 0; metric < LITRYN_BLOCK_SUMS; ++metric)
                {
                    if (record.metric.sum[metric] == 0)
                    {
                        continue;
                    }
                    litryn_blocks_place_of(&blocks, metric,
                                           before[metric] + record.metric.sum[metric] - 1, &place);
                    CHECK(place.index == i && i - place.first < place.count &&
                          ((const test_record *)place.run)[i - place.first].id == i &&
                          !memcmp(place.prefix, before, sizeof(before)));
                }
                for (size_t k = 0; k < LITRYN_BLOCK_METRICS; ++k)
                {
                    before[k] += record.metric.sum[k];
                }
            }
        }
        litryn_blocks_destroy(&blocks);
    }
    litryn_blocks_destroy(&old);
    return true;
}

static bool append_rising(litryn_blocks *blocks, size_t first, size_t count)
{
    for (size_t i = first; i < first + count; ++i)
    {
        test_record record = make_record(i);
        record.metric.minimum = 3 * i + 1;
        CHECK(litryn_blocks_append(blocks, &record) == LITRYN_OK);
    }
    return true;
}

/* Each entry of a rising sequence, found by what it measures and by what lies between it and the
 * next one: blocks built, pending and finished, their views beginning inside a stride too. */
static bool rising_entries(void)
{
    enum
    {
        OLD = 3000,
        FROM = 1003,
        SHARED = 1501
    };

    litryn_blocks old = {0};
    litryn_blocks blocks = {0};
    const void *entry = NULL;
    CHECK(litryn_blocks_init(&old, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK &&
          litryn_blocks_find_rising(&old, UINT64_MAX, &entry) == SIZE_MAX && !entry);
    CHECK(append_rising(&old, 0, OLD) && litryn_blocks_finish(&old) == LITRYN_OK);
    CHECK(litryn_blocks_init(&blocks, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    CHECK(append_rising(&blocks, 0, 5) &&
          litryn_blocks_share(&blocks, &old, FROM, SHARED) == LITRYN_OK &&
          append_rising(&blocks, OLD, 700));
    for (unsigned finished = 0; finished < 2; ++finished)
    {
        CHECK(!finished || litryn_blocks_finish(&blocks) == LITRYN_OK);
        CHECK(litryn_blocks_find_rising(&blocks, 1, &entry) == SIZE_MAX && !entry);
        for (size_t i = 0; i < blocks.count; ++i)
        {
            const size_t id = i < 5 ? i : i < 5 + SHARED ? i - 5 + FROM : i - 5 - SHARED + OLD;
            for (uint64_t past = 2; past <= 4; ++past)
            {
                CHECK(litryn_blocks_find_rising(&blocks, 3 * (uint64_t)id + past, &entry) == i &&
                      ((const test_record *)entry)->id == id);
            }
        }
        CHECK(litryn_blocks_find_rising(&blocks, UINT64_MAX, &entry) == blocks.count - 1);
    }
    litryn_blocks_destroy(&blocks);
    litryn_blocks_destroy(&old);
    return true;
}

/* What any stretch of a sequence measures at least and at most, and its flags: blocks built,
 * pending and finished, a stretch beginning and ending inside a stride, a view and a node. */
static bool bounds_of_stretches(void)
{
    enum
    {
        OLD = 3000,
        FROM = 1003,
        SHARED = 1501,
        MORE = 700,
        ALL = 5 + SHARED + MORE
    };

    litryn_blocks old = {0};
    litryn_blocks blocks = {0};
    CHECK(build_records(&old, litryn_allocator_system(), 0, OLD));
    CHECK(litryn_blocks_init(&blocks, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    static litryn_block_metric measured[ALL];
    for (size_t i = 0; i < ALL; ++i)
    {
        const size_t id = i < 5 ? i : i < 5 + SHARED ? i - 5 + FROM : i - 5 - SHARED + OLD;
        const test_record record = make_record(id);
        measured[i] = record.metric;
        CHECK((i >= 5 && i < 5 + SHARED) || litryn_blocks_append(&blocks, &record) == LITRYN_OK);
        CHECK(i != 4 || litryn_blocks_share(&blocks, &old, FROM, SHARED) == LITRYN_OK);
    }
    CHECK(blocks.count == ALL);
    for (unsigned finished = 0; finished < 2; ++finished)
    {
        CHECK(!finished || litryn_blocks_finish(&blocks) == LITRYN_OK);
        for (size_t first = 0; first <= ALL; first += first < 20 ? 1 : 61)
        {
            uint64_t least = UINT64_MAX;
            uint64_t most = 0;
            uint64_t flags = 0;
            for (size_t count = 0; first + count <= ALL; ++count)
            {
                const litryn_block_metric bounds = litryn_blocks_bounds(&blocks, first, count);
                CHECK(bounds.minimum == least && bounds.maximum == most && bounds.flags == flags);
                if (first + count < ALL)
                {
                    const litryn_block_metric *next = &measured[first + count];
                    least = next->minimum < least ? next->minimum : least;
                    most = next->maximum > most ? next->maximum : most;
                    flags |= next->flags;
                }
            }
        }
    }
    litryn_blocks_destroy(&blocks);
    litryn_blocks_destroy(&old);
    return true;
}

static bool locality_and_history(void)
{
    enum
    {
        COUNT = 12000,
        STEPS = 1000
    };

    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_blocks current = {0};
    size_t maximum_live;
    CHECK(build_records(&current, allocator, 0, COUNT));
    maximum_live = state.live_count;
    for (size_t step = 0; step < STEPS; ++step)
    {
        const size_t changed = COUNT / 2;
        const test_record replacement = make_record(100000 + step);
        litryn_blocks next = {0};
        litryn_blocks_index_info info;
        CHECK(litryn_blocks_init(&next, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_share(&next, &current, 0, changed) == LITRYN_OK);
        CHECK(litryn_blocks_append(&next, &replacement) == LITRYN_OK);
        CHECK(litryn_blocks_share(&next, &current, changed + 1, COUNT - changed - 1) == LITRYN_OK);
        CHECK(litryn_blocks_finish(&next) == LITRYN_OK);
        CHECK(litryn_blocks_check(&next) == LITRYN_OK);
        CHECK(((const test_record *)litryn_blocks_get(&next, changed))->id == replacement.id);
        CHECK(next.work.descriptors_visited < 64 && next.work.index_nodes_visited < 128 &&
              next.work.shared_subtrees != 0);
        CHECK(litryn_blocks_index_info_get(&next, &info) == LITRYN_OK);
        CHECK(info.height < 16);
        litryn_blocks_destroy(&current);
        current = next;
        if (state.live_count > maximum_live)
            maximum_live = state.live_count;
        CHECK(state.live_count < 220);
    }
    CHECK(maximum_live < 220);
    litryn_blocks_destroy(&current);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool locality_scaling(void)
{
    const size_t counts[] = {1000, 8000, 32000};
    size_t previous_views = 0;
    for (size_t size_index = 0; size_index < sizeof(counts) / sizeof(counts[0]); ++size_index)
    {
        litryn_blocks old = {0};
        litryn_blocks next = {0};
        litryn_blocks_index_info info;
        const size_t count = counts[size_index];
        const size_t changed = count / 2;
        const test_record replacement = make_record(50000 + size_index);
        CHECK(build_records(&old, litryn_allocator_system(), 0, count));
        CHECK(litryn_blocks_init(&next, litryn_allocator_system(), sizeof(test_record),
                                 measure_record) == LITRYN_OK);
        CHECK(litryn_blocks_share(&next, &old, 0, changed) == LITRYN_OK);
        CHECK(litryn_blocks_append(&next, &replacement) == LITRYN_OK);
        CHECK(litryn_blocks_share(&next, &old, changed + 1, count - changed - 1) == LITRYN_OK);
        CHECK(litryn_blocks_finish(&next) == LITRYN_OK);
        CHECK(litryn_blocks_check(&next) == LITRYN_OK);
        CHECK(litryn_blocks_index_info_get(&next, &info) == LITRYN_OK);
        CHECK(info.views > previous_views && info.height < 16);
        CHECK(next.work.payload_records_appended == 1 && next.work.descriptors_visited < 64 &&
              next.work.index_nodes_visited < 128 && next.work.payload_retains < 64);
        if (count > LITRYN_BLOCK_CAPACITY * LITRYN_BLOCK_VIEW_LEAF_CAPACITY)
            CHECK(next.work.shared_subtrees != 0);
        previous_views = info.views;
        litryn_blocks_destroy(&old);
        CHECK(litryn_blocks_check(&next) == LITRYN_OK);
        litryn_blocks_destroy(&next);
    }
    return true;
}

static uint32_t next_random(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

/* A range of the last sequence left out and so many new records put there. */
typedef struct replacement
{
    size_t first, removed, added;
} replacement;

static int by_first(const void *a, const void *b)
{
    const size_t x = ((const replacement *)a)->first;
    const size_t y = ((const replacement *)b)->first;
    return x < y ? -1 : x > y;
}

/* What LITRYN_BLOCK_JOINED says of a sequence: neighbouring views hold more entries together, but
 * for the last where the sequence was cut there, and their blocks have no more room than twice the
 * entries and a block's. */
static bool few_pieces(const litryn_blocks *blocks)
{
    size_t before = LITRYN_BLOCK_JOINED;
    size_t views = 0;
    for (size_t at = 0; at < blocks->count; ++views)
    {
        litryn_blocks_place place;
        litryn_blocks_place_at(blocks, at, &place);
        CHECK(place.first == at);
        at += place.count;
        CHECK(before + place.count > LITRYN_BLOCK_JOINED || at == blocks->count);
        before = place.count;
    }
    litryn_blocks_index_info info;
    CHECK(litryn_blocks_index_info_get(blocks, &info) == LITRYN_OK);
    CHECK(info.views == views && views <= 2 * blocks->count / (LITRYN_BLOCK_JOINED + 1) + 2);
    CHECK(info.room <= 2 * blocks->count + LITRYN_BLOCK_CAPACITY);
    return true;
}

/* A part of every block, too large to join its neighbours: each is copied where it is less than
 * half of its block, so that the block may go. */
static bool parts_leave_their_blocks(void)
{
    enum
    {
        BLOCKS = 40,
        PART = LITRYN_BLOCK_JOINED - 4
    };

    litryn_blocks whole;
    litryn_blocks parts;
    static test_record expected[BLOCKS * PART];
    CHECK(build_records(&whole, litryn_allocator_system(), 0, BLOCKS * LITRYN_BLOCK_CAPACITY));
    CHECK(litryn_blocks_init(&parts, litryn_allocator_system(), sizeof(test_record),
                             measure_record) == LITRYN_OK);
    for (size_t i = 0; i < BLOCKS; ++i)
    {
        const size_t first = i * LITRYN_BLOCK_CAPACITY + 34;
        CHECK(litryn_blocks_share(&parts, &whole, first, PART) == LITRYN_OK);
        CHECK(few_pieces(&parts));
        for (size_t k = 0; k < PART; ++k)
            expected[i * PART + k] = make_record(first + k);
    }
    CHECK(litryn_blocks_view_count(&parts) == BLOCKS);
    CHECK(parts.work.payload_records_joined == (size_t)BLOCKS * PART);
    litryn_blocks_destroy(&whole);
    CHECK(verify_sequence(&parts, expected, (size_t)BLOCKS * PART));
    litryn_blocks_destroy(&parts);
    return true;
}

/* However often a sequence is put together from parts of the last one and new records, it lies in
 * few pieces, few records are copied where two parts meet, and it holds what the flat records do.
 */
static bool pieces_stay_few(void)
{
    enum
    {
        COUNT = 6000,
        MOST = 4 * COUNT,
        PLACES = 3
    };

    const size_t steps = test_size_reduced() ? 1200 : 6000;
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    test_record *now = malloc(MOST * sizeof(*now));
    test_record *then = malloc(MOST * sizeof(*then));
    CHECK(now && then);
    litryn_blocks current;
    CHECK(build_records(&current, allocator, 0, COUNT));
    for (size_t i = 0; i < COUNT; ++i)
        now[i] = make_record(i);
    size_t count = COUNT;
    size_t id = COUNT;
    size_t near = COUNT / 3;
    uint32_t seed = 20261226;
    for (size_t step = 0; step < steps; ++step)
    {
        replacement r[PLACES];
        const size_t places = step % 4 == 3 ? 1 + next_random(&seed) % PLACES : 1;
        for (size_t p = 0; p < places; ++p)
        {
            /* One record of a place kept for a while, of any place, and any numbers of them. */
            const bool one = step % 4 != 3;
            const bool many = !one && next_random(&seed) % 8 == 0;
            r[p].first = step % 4 == 0 ? near % count : next_random(&seed) % (count + 1);
            r[p].removed = one ? 1 : next_random(&seed) % (many ? 400 : 4);
            r[p].added = one ? 1 : next_random(&seed) % (many ? 400 : 4);
        }
        near = step % 64 == 0 ? next_random(&seed) : near;
        qsort(r, places, sizeof(r[0]), by_first);
        litryn_blocks next;
        CHECK(litryn_blocks_init(&next, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        size_t from = 0;
        size_t made = 0;
        size_t joined = 0;
        for (size_t p = 0; p <= places; ++p)
        {
            const size_t to = p < places ? r[p].first < from ? from : r[p].first : count;
            CHECK(litryn_blocks_share(&next, &current, from, to - from) == LITRYN_OK);
            memcpy(then + made, now + from, (to - from) * sizeof(*now));
            made += to - from;
            from = p == places || r[p].removed > count - to ? count : to + r[p].removed;
            const size_t added = p == places || made + r[p].added > MOST - count ? 0 : r[p].added;
            for (size_t k = 0; k < added; ++k)
            {
                then[made] = make_record(id++);
                CHECK(litryn_blocks_append(&next, &then[made++]) == LITRYN_OK);
            }
            /* The view cut on each side and those of what is between them. */
            joined += (added / LITRYN_BLOCK_CAPACITY + 3) * LITRYN_BLOCK_JOINED;
        }
        CHECK(litryn_blocks_finish(&next) == LITRYN_OK);
        CHECK(next.count == made && next.work.payload_records_joined <= joined);
        CHECK(few_pieces(&next));
        if (step % 97 == 0 || step + 1 == steps)
            CHECK(verify_sequence(&next, then, made));
        litryn_blocks_destroy(&current);
        current = next;
        test_record *last = now;
        now = then;
        then = last;
        count = made;
        if (count < COUNT / 2)
        {
            /* Its own records once more, a part of another sequence behind it. */
            litryn_blocks twice;
            CHECK(litryn_blocks_init_shared(&twice, &current) == LITRYN_OK);
            CHECK(litryn_blocks_share(&twice, &current, 0, count) == LITRYN_OK);
            memcpy(now + count, now, count * sizeof(*now));
            litryn_blocks_destroy(&current);
            current = twice;
            count *= 2;
        }
    }
    const size_t held = test_allocator_live_bytes(&state);
    litryn_blocks fresh;
    CHECK(litryn_blocks_init(&fresh, allocator, sizeof(test_record), measure_record) == LITRYN_OK &&
          litryn_blocks_copy(&fresh, &current, 0, count) == LITRYN_OK &&
          litryn_blocks_finish(&fresh) == LITRYN_OK);
    CHECK(held < 3 * (test_allocator_live_bytes(&state) - held));
    litryn_blocks_destroy(&fresh);
    litryn_blocks_destroy(&current);
    free(now);
    free(then);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

/* A part shared behind records that wait, refused at each allocation and each hold in turn: the
 * sequence keeps what it had, waiting as it did, and takes the part when it is asked again. */
static bool failing_seams(void)
{
    enum
    {
        FIRST = 1000,
        NEXT = 1010,
        COUNT = 5000
    };

    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    static test_record expected[COUNT];
    const test_record added = make_record(9000);
    litryn_blocks old;
    CHECK(build_records(&old, allocator, 0, COUNT));
    for (size_t i = 0; i < FIRST; ++i)
        expected[i] = make_record(i);
    expected[FIRST] = added;
    for (size_t i = NEXT; i < COUNT; ++i)
        expected[FIRST + 1 + i - NEXT] = make_record(i);
    for (size_t holds = 0; holds < 2; ++holds)
    {
        size_t failed = 0;
        for (litryn_result status = LITRYN_ERROR_LIMIT; status != LITRYN_OK; ++failed)
        {
            litryn_blocks made;
            CHECK(litryn_blocks_init(&made, allocator, sizeof(test_record), measure_record) ==
                  LITRYN_OK);
            CHECK(litryn_blocks_share(&made, &old, 0, FIRST) == LITRYN_OK);
            CHECK(litryn_blocks_append(&made, &added) == LITRYN_OK);
            state.fail_on_attempt = holds ? 0 : state.attempts + failed + 1;
            litryn_blocks_test_fail_retain(&made, holds ? failed + 1 : 0);
            status = litryn_blocks_share(&made, &old, NEXT, COUNT - NEXT);
            state.fail_on_attempt = 0;
            litryn_blocks_test_fail_retain(&made, 0);
            if (status != LITRYN_OK)
            {
                CHECK(status == (holds ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_OUT_OF_MEMORY));
                CHECK(made.count == FIRST + 1 && made.pending.length == 1);
                CHECK(((const test_record *)litryn_blocks_made(&made, FIRST - 1))->id == FIRST - 1);
                CHECK(((const test_record *)litryn_blocks_made(&made, FIRST))->id == 9000);
                CHECK(litryn_blocks_share(&made, &old, NEXT, COUNT - NEXT) == LITRYN_OK);
            }
            CHECK(verify_sequence(&made, expected, FIRST + 1 + COUNT - NEXT));
            litryn_blocks_destroy(&made);
        }
        CHECK(failed > 4);
    }
    litryn_blocks_destroy(&old);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool failures(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_blocks old = {0};
    size_t allocation_failures = 0;
    size_t retain_failures = 0;
    CHECK(build_records(&old, allocator, 0, 5000));
    for (size_t ordinal = 1; ordinal < 32; ++ordinal)
    {
        litryn_blocks staged = {0};
        const size_t base_attempt = state.attempts;
        litryn_result status;
        CHECK(litryn_blocks_init(&staged, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        state.fail_on_attempt = base_attempt + ordinal;
        status = litryn_blocks_share(&staged, &old, 37, 4900);
        state.fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            litryn_blocks_destroy(&staged);
            break;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
        ++allocation_failures;
        litryn_blocks_destroy(&staged);
        CHECK(litryn_blocks_check(&old) == LITRYN_OK);
    }
    for (size_t ordinal = 1; ordinal < 32; ++ordinal)
    {
        litryn_blocks staged = {0};
        litryn_result status;
        CHECK(litryn_blocks_init(&staged, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        litryn_blocks_test_fail_retain(&staged, ordinal);
        status = litryn_blocks_share(&staged, &old, 37, 4900);
        if (status == LITRYN_OK)
        {
            litryn_blocks_destroy(&staged);
            break;
        }
        CHECK(status == LITRYN_ERROR_LIMIT);
        ++retain_failures;
        litryn_blocks_destroy(&staged);
        CHECK(litryn_blocks_check(&old) == LITRYN_OK);
    }
    CHECK(allocation_failures >= 4 && retain_failures >= 4);
    {
        litryn_blocks retry = {0};
        CHECK(litryn_blocks_init(&retry, allocator, sizeof(test_record), measure_record) ==
              LITRYN_OK);
        CHECK(litryn_blocks_share(&retry, &old, 37, 4900) == LITRYN_OK);
        CHECK(litryn_blocks_check(&retry) == LITRYN_OK);
        litryn_blocks_destroy(&retry);
    }
    litryn_blocks_destroy(&old);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

/* Entries holding references: each record names a counter that its copies in blocks hold. */
typedef struct held_record
{
    size_t *count;
    size_t id;
} held_record;

static litryn_block_metric measure_held(const void *entry)
{
    const held_record *r = entry;
    return (litryn_block_metric){.sum = {1, r->id}, .minimum = SIZE_MAX, .flags = r->id & 1};
}

static void hold_held(void *entry)
{
    ++*((held_record *)entry)->count;
}

static void let_go_held(void *entry)
{
    --*((held_record *)entry)->count;
}

static bool held_entries(void)
{
    enum
    {
        COUNT = 3000,
        /* The part from 1500 on begins in the middle of a block, 36 records before its end. */
        CUT_END = 1536
    };

    _Static_assert(CUT_END % LITRYN_BLOCK_CAPACITY == 0, "the end of a block");
    static size_t counts[COUNT];
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_blocks one = {0};
    CHECK(litryn_blocks_init_held(&one, allocator, sizeof(held_record), measure_held, hold_held,
                                  NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_blocks_init_held(&one, allocator, sizeof(held_record), measure_held, hold_held,
                                  let_go_held) == LITRYN_OK);
    for (size_t i = 0; i < COUNT; ++i)
    {
        const held_record r = {&counts[i], i};
        CHECK(litryn_blocks_append(&one, &r) == LITRYN_OK);
        CHECK(counts[i] == 1);
    }
    CHECK(litryn_blocks_finish(&one) == LITRYN_OK);
    CHECK(litryn_blocks_check(&one) == LITRYN_OK);
    /* Sharing holds the blocks, not the entries again; a copy holds each entry it copies, and so
     * does the block they are joined in with the few after them. */
    litryn_blocks two = {0};
    CHECK(litryn_blocks_init_held(&two, allocator, sizeof(held_record), measure_held, hold_held,
                                  let_go_held) == LITRYN_OK);
    CHECK(litryn_blocks_share(&two, &one, 0, 1000) == LITRYN_OK);
    CHECK(litryn_blocks_copy(&two, &one, 1000, 10) == LITRYN_OK);
    CHECK(litryn_blocks_share(&two, &one, 1500, 1500) == LITRYN_OK);
    CHECK(litryn_blocks_finish(&two) == LITRYN_OK);
    CHECK(litryn_blocks_check(&two) == LITRYN_OK && two.count == 2510);
    for (size_t i = 0; i < COUNT; ++i)
        CHECK(counts[i] == ((i >= 1000 && i < 1010) || (i >= 1500 && i < CUT_END) ? 2u : 1u));
    /* A sequence of other hooks shares nothing. */
    litryn_blocks plain = {0};
    CHECK(litryn_blocks_init(&plain, allocator, sizeof(held_record), measure_held) == LITRYN_OK);
    CHECK(!litryn_blocks_can_share(&plain, &one));
    CHECK(litryn_blocks_share(&plain, &one, 0, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_blocks_copy(&plain, &one, 0, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_blocks_destroy(&plain);
    /* The first sequence gone, a block it shares with the second stays, whole: an entry is held
     * by each block left holding it, the copied and the joined ones by their own as well. */
    litryn_blocks_destroy(&one);
    for (size_t i = 0; i < COUNT; ++i)
    {
        const bool shared =
            i / LITRYN_BLOCK_CAPACITY * LITRYN_BLOCK_CAPACITY < 1000 || i >= CUT_END;
        const bool copied = (i >= 1000 && i < 1010) || (i >= 1500 && i < CUT_END);
        CHECK(counts[i] == (shared ? 1u : 0u) + (copied ? 1u : 0u));
    }
    /* Each allocation failing in turn while copying and appending: nothing held is lost. */
    static size_t before[COUNT];
    memcpy(before, counts, sizeof(before));
    size_t failed = 0;
    for (size_t ordinal = 1; ordinal < 64; ++ordinal)
    {
        litryn_blocks staged = {0};
        CHECK(litryn_blocks_init_held(&staged, allocator, sizeof(held_record), measure_held,
                                      hold_held, let_go_held) == LITRYN_OK);
        state.fail_on_attempt = state.attempts + ordinal;
        litryn_result s = litryn_blocks_copy(&staged, &two, 990, 300);
        if (s == LITRYN_OK)
            s = litryn_blocks_finish(&staged);
        state.fail_on_attempt = 0;
        CHECK(s == LITRYN_OK || s == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_blocks_destroy(&staged);
        CHECK(!memcmp(before, counts, sizeof(before)));
        if (s == LITRYN_OK)
            break;
        ++failed;
    }
    CHECK(failed >= 3);
    litryn_blocks_destroy(&two);
    for (size_t i = 0; i < COUNT; ++i)
        CHECK(counts[i] == 0);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool test_blocks(void)
{
    CHECK(empty_sequence());
    CHECK(sum_limits());
    CHECK(metric_queries());
    CHECK(entries_together());
    CHECK(slices_and_ownership());
    CHECK(append_after_share());
    CHECK(short_sequence_is_small());
    CHECK(unfinished_places());
    CHECK(locality_scaling());
    CHECK(rising_entries());
    CHECK(bounds_of_stretches());
    CHECK(locality_and_history());
    CHECK(parts_leave_their_blocks());
    CHECK(pieces_stay_few());
    CHECK(failures());
    CHECK(failing_seams());
    CHECK(held_entries());
    return true;
}

#ifdef LITRYN_BLOCKS_STANDALONE
int main(void)
{
    return test_blocks() ? EXIT_SUCCESS : EXIT_FAILURE;
}
#endif
