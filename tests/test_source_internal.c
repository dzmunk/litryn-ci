#include "test.h"

#include <string.h>

#include "source_internal.h"

/* These checks intentionally inspect private storage. Public API tests do not
 * require a piece count or tree layout. */
static bool invariants(const litryn_source *source)
{
    return litryn_source_tree_check(source) == LITRYN_OK;
}

static bool exact_bytes(const litryn_source *source, const unsigned char *expected, size_t length)
{
    unsigned char actual[4096];
    CHECK(length <= sizeof(actual));
    CHECK(litryn_source_length(source) == length);
    CHECK(litryn_source_copy(source, litryn_source_revision(source), 0, length, actual) ==
          LITRYN_OK);
    CHECK(length == 0 || memcmp(actual, expected, length) == 0);
    return true;
}

static bool coalescing_and_append_only(void)
{
    test_allocator_state state = {0};
    litryn_source *source = NULL;
    CHECK(litryn_source_create(test_allocator_make(&state), "abcdef", 6, &source) == LITRYN_OK);
    {
        const litryn_source_edit insert = {2, 0, "XY", 2};
        const litryn_source_edit remove = {2, 2, NULL, 0};
        CHECK(litryn_source_apply(source, 1, &insert, 1) == LITRYN_OK);
        CHECK(litryn_source_tree_piece_count(source) == 3 && invariants(source));
        CHECK(litryn_source_apply(source, 2, &remove, 1) == LITRYN_OK);
        CHECK(litryn_source_tree_piece_count(source) == 1 && invariants(source));
        CHECK(source->added.length == 2 && memcmp(source->added.data, "XY", 2) == 0);
        CHECK(source->base_length == 6 && memcmp(source->base, "abcdef", 6) == 0);
    }
    litryn_source_destroy(source);
    CHECK(litryn_source_create(test_allocator_make(&state), "ab", 2, &source) == LITRYN_OK);
    {
        const litryn_source_edit left = {0, 0, "X", 1};
        const litryn_source_edit right = {3, 0, "Y", 1};
        const litryn_source_edit remove = {1, 2, NULL, 0};
        CHECK(litryn_source_apply(source, 1, &left, 1) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 2, &right, 1) == LITRYN_OK);
        CHECK(litryn_source_tree_piece_count(source) == 3 && invariants(source));
        CHECK(litryn_source_apply(source, 3, &remove, 1) == LITRYN_OK);
        CHECK(litryn_source_tree_piece_count(source) == 1 && invariants(source));
        CHECK(source->added.length == 2 && memcmp(source->added.data, "XY", 2) == 0);
        CHECK(memcmp(source->base, "ab", 2) == 0);
    }
    litryn_source_destroy(source);
    CHECK(litryn_source_create(test_allocator_make(&state), NULL, 0, &source) == LITRYN_OK);
    for (size_t i = 0; i < 1024; ++i)
    {
        const unsigned char byte = (unsigned char)i;
        const litryn_source_edit edit = {i, 0, &byte, 1};
        CHECK(litryn_source_apply(source, source->revision, &edit, 1) == LITRYN_OK);
        CHECK(litryn_source_tree_piece_count(source) == 1 && invariants(source));
        CHECK(source->added.length == i + 1);
    }
    CHECK(state.live_count == 4); /* Object, add bytes, slab directory, slab. */
    for (size_t i = 0; i < 512; ++i)
    {
        const litryn_source_edit edit = {source->length / 2, 0, "!", 1};
        CHECK(litryn_source_apply(source, source->revision, &edit, 1) == LITRYN_OK);
        CHECK(invariants(source));
        /* Slabs grow in bounded blocks; there is still no allocation per node
         * or piece as fragmentation increases. */
        CHECK(state.live_count <= 16);
    }
    for (size_t i = 0; i < 1024; ++i)
    {
        const unsigned char *added = source->added.data;
        CHECK(added[i] == (unsigned char)i);
    }
    {
        const litryn_source_edit remove = {0, source->length, NULL, 0};
        const size_t added_length = source->added.length;
        CHECK(litryn_source_apply(source, source->revision, &remove, 1) == LITRYN_OK);
        CHECK(invariants(source) && source->length == 0);
        CHECK(source->added.length == added_length);
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool revision_limit(void)
{
    test_allocator_state state = {0};
    litryn_source *source = NULL;
    const litryn_source_edit change = {0, 1, "b", 1};
    const litryn_source_edit identical = {0, 1, "b", 1};
    const litryn_source_edit different = {0, 1, "c", 1};
    unsigned char byte = 0;
    CHECK(litryn_source_create(test_allocator_make(&state), "a", 1, &source) == LITRYN_OK);
    /* Reach an otherwise impractical boundary without a public revision setter. */
    source->revision = UINT64_MAX - 1;
    CHECK(litryn_source_apply(source, UINT64_MAX - 1, &change, 1) == LITRYN_OK);
    CHECK(source->revision == UINT64_MAX);
    {
        const size_t attempts = state.attempts;
        void *added = source->added.data;
        const litryn_source_node_id root = source->root;
        CHECK(litryn_source_apply(source, UINT64_MAX, &identical, 1) == LITRYN_OK);
        CHECK(litryn_source_apply(source, UINT64_MAX, NULL, 0) == LITRYN_OK);
        CHECK(litryn_source_apply(source, UINT64_MAX, &different, 1) == LITRYN_ERROR_LIMIT);
        CHECK(source->revision == UINT64_MAX && source->length == 1);
        CHECK(litryn_source_copy(source, UINT64_MAX, 0, 1, &byte) == LITRYN_OK && byte == 'b');
        CHECK(source->added.data == added && source->root == root);
        CHECK(litryn_source_apply(source, UINT64_MAX - 1, &identical, 1) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(source->revision == UINT64_MAX && source->length == 1);
        CHECK(litryn_source_copy(source, UINT64_MAX, 0, 1, &byte) == LITRYN_OK && byte == 'b');
        CHECK(state.attempts == attempts && invariants(source));
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool backing_measurement(void)
{
    litryn_source *source = NULL;
    litryn_source_measurement measurement;
    litryn_source_edit edit;
    CHECK(litryn_source_create(litryn_allocator_system(), "abcd", 4, &source) == LITRYN_OK);
    litryn_source_metrics_reset(source);
    edit = (litryn_source_edit){2, 0, "XY", 2};
    CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
    measurement = litryn_source_measure(source);
    CHECK(measurement.piece_count == 3);
    CHECK(measurement.base_bytes == 4);
    CHECK(measurement.base_live_bytes == 4);
    CHECK(measurement.add_bytes == 2);
    CHECK(measurement.add_live_bytes == 2);
    CHECK(measurement.add_dead_bytes == 0);
    edit = (litryn_source_edit){2, 2, NULL, 0};
    CHECK(litryn_source_apply(source, 2, &edit, 1) == LITRYN_OK);
    measurement = litryn_source_measure(source);
    CHECK(measurement.piece_count == 1);
    CHECK(measurement.base_live_bytes == 4);
    CHECK(measurement.add_bytes == 2);
    CHECK(measurement.add_live_bytes == 0);
    CHECK(measurement.add_dead_bytes == 2);
    litryn_source_destroy(source);
    return true;
}

static bool tree_growth_cursor_and_reclamation(void)
{
    enum
    {
        LENGTH = 4096,
        EDIT_COUNT = 1024
    };

    test_allocator_state state = {0};
    unsigned char original[LENGTH];
    unsigned char expected[LENGTH];
    litryn_source_edit edits[EDIT_COUNT];
    litryn_source *source = NULL;
    litryn_source_measurement grown;
    size_t retained_slabs;
    memset(original, 'a', sizeof(original));
    memcpy(expected, original, sizeof(expected));
    for (size_t i = 0; i < EDIT_COUNT; ++i)
    {
        const size_t at = i * 4u + 1u;
        expected[at] = 'b';
        edits[i] = (litryn_source_edit){at, 1, "b", 1};
    }
    CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original), &source) ==
          LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, EDIT_COUNT) == LITRYN_OK);
    CHECK(invariants(source) && exact_bytes(source, expected, sizeof(expected)));
    grown = litryn_source_measure(source);
    CHECK(grown.piece_count == EDIT_COUNT * 2u + 1u);
    CHECK(grown.tree_height >= 3u);
    CHECK(grown.internal_nodes >= 3u && grown.leaf_nodes >= 64u);
    CHECK(grown.activity.root_splits >= 2u && grown.activity.node_splits >= 64u);
    for (size_t position = 0; position <= LENGTH; position += 37u)
    {
        litryn_source_cursor cursor;
        const unsigned char *bytes = NULL;
        size_t available = 0;
        CHECK(litryn_source_cursor_seek(source, position, &cursor) == LITRYN_OK);
        if (position == LENGTH)
        {
            CHECK(!litryn_source_cursor_span(&cursor, &bytes, &available));
        }
        else
        {
            CHECK(litryn_source_cursor_span(&cursor, &bytes, &available));
            CHECK(available != 0 && bytes[0] == expected[position]);
        }
    }
    {
        const size_t attempts = state.attempts;
        const litryn_u64 revision = source->revision;
        const litryn_source_node_id root = source->root;
        const size_t at = LENGTH - 2u;
        const litryn_source_edit no_op = {at, 1, expected + at, 1};
        litryn_source_metrics_reset(source);
        CHECK(litryn_source_apply(source, revision, &no_op, 1) == LITRYN_OK);
        CHECK(source->revision == revision && source->root == root);
        CHECK(state.attempts == attempts);
        CHECK(source->metrics.last_edit_piece_inspections <= 2u);
        CHECK(source->metrics.last_edit_node_visits <= grown.tree_height * 2u + 2u);
        CHECK(invariants(source));
    }
    retained_slabs = grown.slab_count;
    {
        const litryn_source_edit remove = {1, LENGTH - 2u, NULL, 0};
        litryn_source_metrics_reset(source);
        CHECK(litryn_source_apply(source, source->revision, &remove, 1) == LITRYN_OK);
        CHECK(source->length == 2u);
        CHECK(exact_bytes(source, (const unsigned char *)"aa", 2u));
        CHECK(source->metrics.last_edit_piece_inspections <= grown.piece_count / 4u);
        CHECK(invariants(source));
    }
    {
        const litryn_source_edit remove = {0, 2, NULL, 0};
        CHECK(litryn_source_apply(source, source->revision, &remove, 1) == LITRYN_OK);
        CHECK(source->length == 0 && source->root == LITRYN_SOURCE_NODE_NONE);
        CHECK(invariants(source));
        {
            const litryn_source_measurement empty = litryn_source_measure(source);
            CHECK(empty.live_node_slots == 0);
            CHECK(empty.slab_count == retained_slabs);
        }
    }
    {
        const litryn_source_edit insert = {0, 0, "x", 1};
        CHECK(litryn_source_apply(source, source->revision, &insert, 1) == LITRYN_OK);
        CHECK(invariants(source) && exact_bytes(source, (const unsigned char *)"x", 1));
        CHECK(litryn_source_measure(source).slab_count == retained_slabs);
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool tree_transaction_failures(void)
{
    enum
    {
        LENGTH = 2048,
        EDIT_COUNT = 512
    };

    unsigned char original[LENGTH];
    unsigned char expected[LENGTH];
    litryn_source_edit edits[EDIT_COUNT];
    size_t failures = 0;
    bool succeeded = false;
    memset(original, 'a', sizeof(original));
    memcpy(expected, original, sizeof(expected));
    for (size_t i = 0; i < EDIT_COUNT; ++i)
    {
        const size_t at = i * 4u + 1u;
        expected[at] = 'b';
        edits[i] = (litryn_source_edit){at, 1, "b", 1};
    }
    for (size_t fail = 1; fail <= 24u; ++fail)
    {
        test_allocator_state state = {0};
        litryn_source *source = NULL;
        litryn_source_measurement before;
        litryn_source_node_id root;
        litryn_result result;
        size_t live_allocations;
        CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original),
                                   &source) == LITRYN_OK);
        before = litryn_source_measure(source);
        root = source->root;
        live_allocations = state.live_count;
        state.fail_on_attempt = state.attempts + fail;
        result = litryn_source_apply(source, source->revision, edits, EDIT_COUNT);
        if (result == LITRYN_OK)
        {
            CHECK(invariants(source));
            CHECK(exact_bytes(source, expected, sizeof(expected)));
            succeeded = true;
        }
        else
        {
            const litryn_source_measurement after = litryn_source_measure(source);
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(source->root == root && source->revision == 1u);
            CHECK(after.live_node_slots == before.live_node_slots);
            CHECK(after.slab_count == before.slab_count);
            CHECK(state.live_count == live_allocations);
            CHECK(invariants(source));
            CHECK(exact_bytes(source, original, sizeof(original)));
            ++failures;
            state.fail_on_attempt = 0;
            CHECK(litryn_source_apply(source, 1, edits, EDIT_COUNT) == LITRYN_OK);
            CHECK(invariants(source));
            CHECK(exact_bytes(source, expected, sizeof(expected)));
        }
        litryn_source_destroy(source);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations);
        CHECK(!state.metadata_error);
        if (succeeded)
        {
            break;
        }
    }
    CHECK(succeeded && failures >= 4u);
    return true;
}

static bool compaction_reclamation(void)
{
    enum
    {
        PASTE_LENGTH = 64 * 1024,
        CYCLES = 64,
        LENGTH = 4096,
        EDIT_COUNT = 1024
    };

    test_allocator_state state = {0};
    unsigned char *paste = NULL;
    unsigned char original[LENGTH];
    unsigned char expected[LENGTH];
    litryn_source_edit edits[EDIT_COUNT];
    litryn_source *source = NULL;
    litryn_source_measurement before;
    litryn_source_measurement after;
    size_t before_live_bytes;
    litryn_u64 revision;
    CHECK(litryn_allocate(litryn_allocator_system(), PASTE_LENGTH, 1, (void **)&paste) ==
          LITRYN_OK);
    memset(paste, 'p', PASTE_LENGTH);
    CHECK(litryn_source_create(test_allocator_make(&state), "base", 4, &source) == LITRYN_OK);
    for (size_t i = 0; i < CYCLES; ++i)
    {
        const litryn_source_edit insert = {2, 0, paste, PASTE_LENGTH};
        const litryn_source_edit remove = {2, PASTE_LENGTH, NULL, 0};
        CHECK(litryn_source_apply(source, source->revision, &insert, 1) == LITRYN_OK);
        CHECK(litryn_source_apply(source, source->revision, &remove, 1) == LITRYN_OK);
    }
    before = litryn_source_measure(source);
    before_live_bytes = test_allocator_live_bytes(&state);
    revision = source->revision;
    CHECK(before.add_bytes == CYCLES * PASTE_LENGTH);
    CHECK(before.add_live_bytes == 0 && before.add_dead_bytes == before.add_bytes);
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    after = litryn_source_measure(source);
    CHECK(source->revision == revision && exact_bytes(source, (const unsigned char *)"base", 4));
    CHECK(after.base_bytes == 4 && after.base_live_bytes == 4);
    CHECK(after.add_bytes == 0 && after.add_capacity == 0);
    CHECK(after.piece_count == 1 && after.tree_height == 1);
    CHECK(after.live_node_slots == 1 && after.slab_count == 1);
    CHECK(test_allocator_live_bytes(&state) < before_live_bytes);
    CHECK(state.live_count == 4);
    {
        const size_t attempts = state.attempts;
        const unsigned char *base = source->base;
        const litryn_source_node_id root = source->root;
        CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
        CHECK(state.attempts == attempts && source->base == base && source->root == root &&
              source->revision == revision);
    }
    litryn_source_destroy(source);

    memset(original, 'a', sizeof(original));
    memcpy(expected, original, sizeof(expected));
    for (size_t i = 0; i < EDIT_COUNT; ++i)
    {
        const size_t at = i * 4u + 1u;
        expected[at] = 'b';
        edits[i] = (litryn_source_edit){at, 1, "b", 1};
    }
    CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original), &source) ==
          LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, EDIT_COUNT) == LITRYN_OK);
    before = litryn_source_measure(source);
    revision = source->revision;
    CHECK(before.piece_count > 2000 && before.tree_height >= 3);
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    after = litryn_source_measure(source);
    CHECK(source->revision == revision && exact_bytes(source, expected, sizeof(expected)));
    CHECK(after.base_bytes == LENGTH && after.add_bytes == 0);
    CHECK(after.piece_count == 1 && after.tree_height == 1);
    CHECK(after.live_node_slots == 1 && after.slab_count == 1);
    CHECK(after.tree_metadata_bytes < before.tree_metadata_bytes);
    CHECK(state.live_count == 4);
    litryn_source_destroy(source);

    CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original), &source) ==
          LITRYN_OK);
    {
        const litryn_source_edit remove = {0, LENGTH * 3u / 4u, NULL, 0};
        CHECK(litryn_source_apply(source, 1, &remove, 1) == LITRYN_OK);
    }
    before = litryn_source_measure(source);
    revision = source->revision;
    CHECK(before.base_bytes == LENGTH && before.base_live_bytes == LENGTH / 4u);
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    after = litryn_source_measure(source);
    CHECK(source->revision == revision && after.base_bytes == LENGTH / 4u);
    CHECK(after.base_live_bytes == LENGTH / 4u && after.piece_count == 1);
    CHECK(state.live_count == 4);
    litryn_source_destroy(source);

    CHECK(litryn_source_create(test_allocator_make(&state), NULL, 0, &source) == LITRYN_OK);
    {
        const litryn_source_edit insert = {0, 0, paste, PASTE_LENGTH};
        const litryn_source_edit remove = {0, PASTE_LENGTH, NULL, 0};
        CHECK(litryn_source_apply(source, 1, &insert, 1) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 2, &remove, 1) == LITRYN_OK);
    }
    revision = source->revision;
    CHECK(litryn_source_measure(source).add_dead_bytes == PASTE_LENGTH);
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    after = litryn_source_measure(source);
    CHECK(source->revision == revision && source->length == 0);
    CHECK(source->base == NULL && source->base_length == 0);
    CHECK(after.add_bytes == 0 && after.add_capacity == 0);
    CHECK(after.piece_count == 0 && after.slab_count == 0);
    CHECK(state.live_count == 1);
    CHECK(invariants(source));
    {
        const size_t attempts = state.attempts;
        CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
        CHECK(state.attempts == attempts && source->revision == revision);
    }
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), paste, PASTE_LENGTH, 1);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool compaction_failures_and_revision_limit(void)
{
    enum
    {
        LENGTH = 2048,
        EDIT_COUNT = 512
    };

    unsigned char original[LENGTH];
    litryn_source_edit edits[EDIT_COUNT];
    size_t failures = 0;
    bool succeeded = false;
    memset(original, 'a', sizeof(original));
    for (size_t i = 0; i < EDIT_COUNT; ++i)
    {
        edits[i] = (litryn_source_edit){i * 4u + 1u, 1, "b", 1};
    }
    for (size_t fail = 1; fail <= 8u; ++fail)
    {
        test_allocator_state state = {0};
        litryn_source *source = NULL;
        litryn_source_measurement before;
        unsigned char bytes[LENGTH];
        unsigned char *base;
        void *add;
        void *slabs;
        litryn_source_node_id root;
        litryn_u64 revision;
        size_t live;
        litryn_result result;
        CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original),
                                   &source) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, edits, EDIT_COUNT) == LITRYN_OK);
        CHECK(litryn_source_copy(source, source->revision, 0, LENGTH, bytes) == LITRYN_OK);
        before = litryn_source_measure(source);
        base = source->base;
        add = source->added.data;
        slabs = source->pool.slabs.data;
        root = source->root;
        revision = source->revision;
        live = state.live_count;
        state.fail_on_attempt = state.attempts + fail;
        result = litryn_source_compact(source, revision);
        if (result == LITRYN_OK)
        {
            CHECK(invariants(source) && exact_bytes(source, bytes, LENGTH));
            succeeded = true;
        }
        else
        {
            const litryn_source_measurement after = litryn_source_measure(source);
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(source->base == base && source->added.data == add &&
                  source->pool.slabs.data == slabs && source->root == root);
            CHECK(source->revision == revision && source->length == LENGTH);
            CHECK(after.base_bytes == before.base_bytes && after.add_bytes == before.add_bytes &&
                  after.slab_count == before.slab_count &&
                  after.live_node_slots == before.live_node_slots);
            CHECK(state.live_count == live && invariants(source));
            CHECK(exact_bytes(source, bytes, LENGTH));
            ++failures;
            state.fail_on_attempt = 0;
            CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
            CHECK(invariants(source) && exact_bytes(source, bytes, LENGTH));
        }
        litryn_source_destroy(source);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations);
        CHECK(!state.metadata_error);
        if (succeeded)
        {
            break;
        }
    }
    CHECK(succeeded && failures == 3u);
    {
        test_allocator_state state = {0};
        litryn_source *source = NULL;
        const litryn_source_edit edit = {0, 1, "b", 1};
        const litryn_source_edit fragment = {0, 0, "x", 1};
        CHECK(litryn_source_create(test_allocator_make(&state), "a", 1, &source) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, &fragment, 1) == LITRYN_OK);
        source->revision = UINT64_MAX;
        CHECK(litryn_source_compact(source, UINT64_MAX) == LITRYN_OK);
        CHECK(source->revision == UINT64_MAX);
        CHECK(litryn_source_apply(source, UINT64_MAX, &edit, 1) == LITRYN_ERROR_LIMIT);
        litryn_source_destroy(source);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    return true;
}

/* One text for each revision, shared by reference past its source, made in one allocation that can
 * fail and be asked again, or the committer's own. */
static bool shared_text(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *source = NULL;
    const litryn_source_text *first = NULL;
    const litryn_source_text *again = NULL;
    CHECK(litryn_source_create(allocator, "abc", 3, &source) == LITRYN_OK);
    CHECK(litryn_source_text_of(source, 2, &first) == LITRYN_ERROR_REVISION_MISMATCH && !first);
    state.fail_on_attempt = state.attempts + 1;
    CHECK(litryn_source_text_of(source, 1, &first) == LITRYN_ERROR_OUT_OF_MEMORY && !first);
    state.fail_on_attempt = 0;
    CHECK(litryn_source_text_of(source, 1, &first) == LITRYN_OK);
    CHECK(litryn_source_text_of(source, 1, &again) == LITRYN_OK && again == first);
    CHECK(first->length == 3 && !memcmp(first->bytes, "abc", 4) && first->revision == 1 &&
          litryn_source_text_is(source, first) && !first->superseded);
    first = litryn_source_text_hold(first);
    const litryn_source_edit edit = {1, 1, "XY", 2};
    CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK && !source->text);
    CHECK(first->superseded && !litryn_source_text_is(source, first));

    litryn_source_text *made = NULL;
    CHECK(litryn_source_text_make(allocator, 4, 3, &made) == LITRYN_OK);
    memcpy(made->bytes, "aXYc", 4);
    litryn_source_text_adopt(source, made); /* Another revision's. */
    CHECK(!source->text);
    made->revision = 2;
    litryn_source_text_adopt(source, made);
    CHECK(litryn_source_text_of(source, 2, &again) == LITRYN_OK && again == made &&
          litryn_source_text_is(source, again));
    made->bytes[1] = 'x';
    CHECK(!litryn_source_text_is(source, made));
    CHECK(!made->superseded);
    CHECK(litryn_source_text_make(allocator, SIZE_MAX, 1, &(litryn_source_text *){NULL}) ==
          LITRYN_ERROR_OVERFLOW);
    litryn_source_destroy(source);
    CHECK(made->superseded);
    litryn_source_text_drop(made);
    CHECK(!memcmp(first->bytes, "abc", 4));
    litryn_source_text_drop(first);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

bool test_source_internal(void)
{
    CHECK(shared_text());
    CHECK(coalescing_and_append_only());
    CHECK(revision_limit());
    CHECK(backing_measurement());
    CHECK(tree_growth_cursor_and_reclamation());
    CHECK(tree_transaction_failures());
    CHECK(compaction_reclamation());
    CHECK(compaction_failures_and_revision_limit());
    return true;
}
