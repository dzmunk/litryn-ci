#include "source_history.h"
#include "test.h"

#include <string.h>

static bool matches(const litryn_source *s, const void *bytes, size_t length)
{
    unsigned char buffer[4096];
    CHECK(length <= sizeof(buffer) && litryn_source_length(s) == length);
    CHECK(litryn_source_copy(s, litryn_source_revision(s), 0, length, buffer) == LITRYN_OK);
    CHECK(!length || memcmp(buffer, bytes, length) == 0);
    return true;
}

static bool apply(litryn_source_history *h, litryn_source *s, const litryn_source_edit *edits,
                  size_t count)
{
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare(h, s, litryn_source_revision(s), edits, count, 17,
                                        &entry) == LITRYN_OK);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), edits, count) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    return true;
}

static bool replay(litryn_source_history *h, litryn_source *s, bool redo)
{
    const litryn_source_edit *edits = NULL;
    size_t count = 0;
    unsigned command = 0;
    CHECK(litryn_source_history_replay(h, redo, &edits, &count, &command) == LITRYN_OK &&
          command == 17);
    const litryn_u64 revision = litryn_source_revision(s);
    CHECK(litryn_source_apply(s, revision, edits, count) == LITRYN_OK);
    CHECK(litryn_source_revision(s) == revision + 1);
    litryn_source_history_replay_accept(h, redo);
    return true;
}

static bool batches(void)
{
    /* Adjacent removals collapse to equal inverse starts, including a mixed
     * insertion at the seam. Arbitrary bytes remain valid history payloads. */
    const unsigned char original[] = {0xef, 0xbb, 0xbf, 'a', '\r', '\n', 0, 0xff, 'z'};
    const unsigned char changed[] = {0xef, 0xbb, 0xbf, 'X', 'z'};
    const litryn_source_edit edits[] = {{3, 1, NULL, 0}, {4, 2, NULL, 0}, {6, 2, "X", 1}};
    test_allocator_state state = {0};
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original), &s) ==
          LITRYN_OK);
    CHECK(litryn_source_history_create(test_allocator_make(&state), 8, 32768, &h) == LITRYN_OK);
    CHECK(apply(h, s, edits, 3) && matches(s, changed, sizeof(changed)));
    size_t restored_start = SIZE_MAX;
    size_t restored_length = SIZE_MAX;
    CHECK(litryn_source_history_replay_range(h, false, &restored_start, &restored_length) ==
          LITRYN_OK);
    CHECK(restored_start == 3 && restored_length == 5);
    const litryn_u64 changed_id = litryn_source_history_get(h).content;
    for (size_t i = 0; i < 10; ++i)
    {
        CHECK(replay(h, s, false) && matches(s, original, sizeof(original)));
        CHECK(litryn_source_history_get(h).content == 1);
        CHECK(litryn_source_history_replay_range(h, true, &restored_start, &restored_length) ==
              LITRYN_OK);
        CHECK(restored_start == 3 && restored_length == 1);
        CHECK(litryn_source_compact(s, litryn_source_revision(s)) == LITRYN_OK);
        CHECK(replay(h, s, true) && matches(s, changed, sizeof(changed)));
        CHECK(litryn_source_history_get(h).content == changed_id);
    }
    CHECK(replay(h, s, false));
    const litryn_source_edit noop = {3, 1, "a", 1};
    CHECK(apply(h, s, &noop, 1));
    CHECK(litryn_source_history_get(h).cursor == 0 && litryn_source_history_get(h).steps == 1);
    const litryn_source_edit next = {3, 1, "B", 1};
    CHECK(apply(h, s, &next, 1));
    CHECK(litryn_source_history_get(h).steps == 1 &&
          litryn_source_history_get(h).content != changed_id);
    CHECK(replay(h, s, false) && matches(s, original, sizeof(original)));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

static bool failure_and_pruning(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    CHECK(litryn_source_create(allocator, "abc", 3, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 2, 16384, &h) == LITRYN_OK);
    const litryn_source_edit edit = {1, 1, "X", 1};
    const size_t live = state.live_count;
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        litryn_source_history_entry *entry = NULL;
        CHECK(litryn_source_history_prepare(h, s, 1, &edit, 1, 17, &entry) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!entry && state.live_count == live && matches(s, "abc", 3));
        CHECK(litryn_source_history_get(h).steps == 0);
        state.fail_on_attempt = 0;
        CHECK(litryn_source_history_prepare(h, s, 1, &edit, 1, 17, &entry) == LITRYN_OK);
        litryn_source_history_discard(entry);
        CHECK(state.live_count == live);
    }
    CHECK(apply(h, s, &edit, 1));
    const litryn_source_edit second = {1, 1, "Y", 1};
    const litryn_source_edit third = {1, 1, "Z", 1};
    CHECK(apply(h, s, &second, 1) && apply(h, s, &third, 1));
    CHECK(litryn_source_history_get(h).steps == 2 && litryn_source_history_get(h).truncated == 1);
    CHECK(replay(h, s, false) && matches(s, "aYc", 3));
    CHECK(replay(h, s, false) && matches(s, "aXc", 3));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* An entry's attachment is counted in the byte budget and released exactly once, whichever way
 * its entry goes: refused no-op (kept by the caller), discarded, evicted, dropped with the redo
 * tail or destroyed with the history. A detached entry holds another Source's edits and inverse. */
static size_t released;

static void release_count(void *data)
{
    (void)data;
    ++released;
}

static bool attach(litryn_source_history *h, litryn_source *s, const char *insert, int *tag)
{
    const litryn_source_edit edit = {1, 1, insert, 1};
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare_attached(h, s, litryn_source_revision(s), &edit, 1, 17, tag,
                                                 100, release_count, &entry) == LITRYN_OK &&
          entry);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), &edit, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    return true;
}

static bool attachments(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    CHECK(litryn_source_create(allocator, "abc", 3, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 2, 16384, &h) == LITRYN_OK);
    int tags[4] = {0};
    released = 0;
    /* Byte-identical edits with an attachment refuse; the caller keeps it. */
    const litryn_source_edit same = {1, 1, "b", 1};
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare_attached(h, s, 1, &same, 1, 17, &tags[0], 100,
                                                 release_count,
                                                 &entry) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !entry && released == 0);
    const size_t fixed = litryn_source_history_get(h).storage_bytes;
    CHECK(attach(h, s, "X", &tags[0]));
    CHECK(litryn_source_history_get(h).storage_bytes > fixed + 100);
    CHECK(litryn_source_history_replay_attachment(h, false) == &tags[0] &&
          !litryn_source_history_replay_attachment(h, true));
    CHECK(attach(h, s, "Y", &tags[1]) && attach(h, s, "Z", &tags[2]));
    CHECK(released == 1); /* The first was evicted. */
    CHECK(replay(h, s, false) && matches(s, "aYc", 3));
    CHECK(litryn_source_history_replay_attachment(h, true) == &tags[2]);
    CHECK(attach(h, s, "W", &tags[3]));
    CHECK(released == 2); /* The redo tail went. */
    litryn_source_history_destroy(h);
    CHECK(released == 4);
    /* A detached entry for another file. */
    litryn_source *other = NULL;
    CHECK(litryn_source_create(allocator, "hello", 5, &other) == LITRYN_OK);
    const litryn_source_edit swap = {0, 1, "J", 1};
    CHECK(litryn_source_history_entry_create(allocator, other, 1, &swap, 1, &entry) == LITRYN_OK &&
          entry && litryn_source_history_entry_storage(entry) > 0);
    const litryn_source_edit *batch = NULL;
    size_t count = 0;
    litryn_source_history_entry_batch(entry, false, &batch, &count);
    CHECK(count == 1 && batch[0].start == 0 && batch[0].insert_length == 1 &&
          ((const char *)batch[0].insert)[0] == 'h');
    litryn_source_history_discard(entry);
    const litryn_source_edit identical = {0, 1, "h", 1};
    CHECK(litryn_source_history_entry_create(allocator, other, 1, &identical, 1, &entry) ==
              LITRYN_OK &&
          !entry);
    litryn_source_destroy(other);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

static litryn_u32 next_random(litryn_u32 *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static bool byte_state_oracle(void)
{
    unsigned char expected[129][2048] = {{0}};
    size_t lengths[129] = {64};
    for (size_t i = 0; i < lengths[0]; ++i)
    {
        expected[0][i] = (unsigned char)(i * 11);
    }
    /* The 128 retained entries exceed the failure tracker's 320 live-slot
     * metadata capacity; allocation sweeps above use the tracked allocator. */
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_source_history *history = NULL;
    CHECK(litryn_source_create(allocator, expected[0], lengths[0], &source) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 256, 1048576, &history) == LITRYN_OK);
    litryn_u32 random = 0x71a9u;
    for (size_t step = 0; step < 128; ++step)
    {
        const size_t length = lengths[step];
        const size_t at = next_random(&random) % (length + 1);
        size_t removed = next_random(&random) % 5;
        if (removed > length - at)
        {
            removed = length - at;
        }
        unsigned char payload[8];
        const size_t inserted = 1 + next_random(&random) % 8;
        for (size_t i = 0; i < inserted; ++i)
        {
            payload[i] = (unsigned char)next_random(&random);
        }
        if (removed == inserted && !memcmp(expected[step] + at, payload, inserted))
        {
            payload[0] ^= 0xff;
        }
        lengths[step + 1] = length - removed + inserted;
        CHECK(lengths[step + 1] < sizeof(expected[0]));
        memcpy(expected[step + 1], expected[step], at);
        memcpy(expected[step + 1] + at, payload, inserted);
        memcpy(expected[step + 1] + at + inserted, expected[step] + at + removed,
               length - at - removed);
        const litryn_source_edit edit = {at, removed, payload, inserted};
        CHECK(apply(history, source, &edit, 1));
        CHECK(matches(source, expected[step + 1], lengths[step + 1]));
        if (step % 8 == 0)
        {
            CHECK(litryn_source_compact(source, litryn_source_revision(source)) == LITRYN_OK);
        }
    }
    for (size_t step = 128; step; --step)
    {
        CHECK(replay(history, source, false));
        CHECK(matches(source, expected[step - 1], lengths[step - 1]));
    }
    for (size_t step = 1; step <= 128; ++step)
    {
        CHECK(replay(history, source, true));
        CHECK(matches(source, expected[step], lengths[step]));
    }
    const litryn_source_history_info info = litryn_source_history_get(history);
    CHECK(info.steps == 128 && info.cursor == 128 && info.storage_bytes < 1048576);
    printf("history byte-array oracle commits=128 undo=128 redo=128 retained=%zu bytes\n",
           info.storage_bytes);
    litryn_source_history_destroy(history);
    litryn_source_destroy(source);
    return true;
}

int main(void)
{
    return batches() && failure_and_pruning() && attachments() && byte_state_oracle() ? 0 : 1;
}
