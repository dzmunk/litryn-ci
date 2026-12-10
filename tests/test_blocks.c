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
    test_record record;
    record.id = id;
    record.metric.sum[0] = id % 7 == 0 ? 0 : id % 5 + 1;
    record.metric.sum[1] = id % 3 == 0 ? 0 : 1;
    record.metric.sum[2] = id % 11 == 0 ? 1 : 0;
    record.metric.minimum = id % 13;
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
        const test_record *sequential = litryn_blocks_cursor_get(&cursor);
        CHECK(record->id == expected[index].id && sequential->id == expected[index].id);
        CHECK(memcmp(&record->metric, &expected[index].metric, sizeof(record->metric)) == 0);
        for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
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

static size_t expected_previous(const test_record *records, size_t before, size_t ceiling)
{
    while (before != 0)
    {
        --before;
        if (records[before].metric.minimum < ceiling)
            return before;
    }
    return SIZE_MAX;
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
    for (size_t metric = 0; metric < LITRYN_BLOCK_METRICS; ++metric)
    {
        for (size_t unit = 0; unit <= blocks.total[metric]; ++unit)
            CHECK(litryn_blocks_find(&blocks, metric, unit) ==
                  expected_find(records, COUNT, metric, unit));
    }
    for (size_t before = 0; before <= COUNT; before += 37)
    {
        for (size_t ceiling = 0; ceiling < 15; ++ceiling)
            CHECK(litryn_blocks_find_previous_minimum(&blocks, before, ceiling) ==
                  expected_previous(records, before, ceiling));
    }
    {
        litryn_blocks_work work = {0};
        size_t prefix[LITRYN_BLOCK_METRICS];
        CHECK(((const test_record *)litryn_blocks_get_counted(&blocks, COUNT / 2, &work))->id ==
              COUNT / 2);
        litryn_blocks_prefix_counted(&blocks, COUNT / 2 + 3, prefix, &work);
        CHECK(litryn_blocks_find_counted(&blocks, 0, prefix[0], &work) <= COUNT);
        CHECK(litryn_blocks_find_previous_minimum_counted(&blocks, COUNT / 2, 5, &work) ==
              expected_previous(records, COUNT / 2, 5));
        CHECK(litryn_blocks_check_counted(&blocks, &work) == LITRYN_OK);
        CHECK(work.query_index_nodes != 0 && work.query_descriptors != 0 &&
              work.query_records_measured != 0 && work.validation_index_nodes != 0 &&
              work.validation_descriptors == litryn_blocks_view_count(&blocks) &&
              work.validation_records == COUNT);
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

static bool test_blocks(void)
{
    CHECK(empty_sequence());
    CHECK(metric_queries());
    CHECK(slices_and_ownership());
    CHECK(append_after_share());
    CHECK(locality_scaling());
    CHECK(locality_and_history());
    CHECK(failures());
    return true;
}

#ifdef LITRYN_BLOCKS_STANDALONE
int main(void)
{
    return test_blocks() ? EXIT_SUCCESS : EXIT_FAILURE;
}
#endif
