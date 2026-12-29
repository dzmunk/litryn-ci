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

/* A typed edit's steps (EDITOR_APP "Typing and Undo"): cut into steps of its own, its first joining
 * the newest step; each step undone and redone exactly; a join that does not continue the newest
 * step, a cut outside the insertion, or a budget it passes refuses, changing nothing; an
 * allocation failing at each point leaves the history as it was; past the steps the oldest go. */
static bool typed(litryn_source_history *h, litryn_source *s, const litryn_source_edit *edit,
                  bool join, const size_t *cuts, size_t count)
{
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), edit, 17, join, cuts,
                                              count, 0, &entry) == LITRYN_OK &&
          entry);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), edit, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    return true;
}

static bool typed_steps(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    CHECK(litryn_source_create(allocator, "say outside.", 12, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 8, 16384, &h) == LITRYN_OK);
    /* "i" over "outside", then "nside" and " it" key by key or at once. */
    const litryn_source_edit first = {4, 7, "i", 1};
    CHECK(typed(h, s, &first, false, NULL, 0) && matches(s, "say i.", 6));
    const litryn_source_edit stray = {3, 0, "x", 1};
    litryn_source_history_entry *entry = NULL;
    const litryn_source_history_info before = litryn_source_history_get(h);
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &stray, 17, true,
                                              NULL, 0, 0, &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t outside[] = {0, 2};
    const litryn_source_edit next = {5, 0, "ns", 2};
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &next, 17, true,
                                              outside, 1, 0,
                                              &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &next, 17, true,
                                              outside + 1, 1, 0,
                                              &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t live = state.live_count;
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &next, 17, true,
                                                  NULL, 0, 0,
                                                  &entry) == LITRYN_ERROR_OUT_OF_MEMORY);
        state.fail_on_attempt = 0;
        CHECK(!entry && state.live_count == live);
    }
    const litryn_source_history_info same = litryn_source_history_get(h);
    CHECK(same.steps == before.steps && same.storage_bytes == before.storage_bytes &&
          same.content == before.content);
    CHECK(typed(h, s, &next, true, NULL, 0) && matches(s, "say ins.", 8));
    /* "ide it" at once: "ide " joins, "it" is a step of its own (cut at 4). */
    const size_t cut = 4;
    const litryn_source_edit rest = {7, 0, "ide it", 6};
    const size_t held = state.live_count;
    for (size_t fail = 1; fail <= 6; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        const litryn_result r = litryn_source_history_prepare_typed(
            h, s, litryn_source_revision(s), &rest, 17, true, &cut, 1, 0, &entry);
        state.fail_on_attempt = 0;
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !entry && state.live_count == held &&
              litryn_source_history_get(h).steps == 1);
    }
    CHECK(typed(h, s, &rest, true, &cut, 1) && matches(s, "say inside it.", 14));
    CHECK(litryn_source_history_get(h).steps == 2 && litryn_source_history_get(h).cursor == 2);
    size_t start = 0, length = 0;
    CHECK(litryn_source_history_replay_range(h, false, &start, &length) == LITRYN_OK &&
          start == 11 && length == 0);
    CHECK(replay(h, s, false) && matches(s, "say inside .", 12));
    CHECK(replay(h, s, false) && matches(s, "say outside.", 12));
    CHECK(litryn_source_history_get(h).content == 1);
    CHECK(replay(h, s, true) && matches(s, "say inside .", 12));
    CHECK(replay(h, s, true) && matches(s, "say inside it.", 14));
    /* Undone, the step is no longer the newest: nothing joins it. */
    CHECK(replay(h, s, false));
    const litryn_source_edit again = {11, 0, "at", 2};
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &again, 17, true,
                                              NULL, 0, 0, &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(typed(h, s, &again, false, NULL, 0) && matches(s, "say inside at.", 14));
    CHECK(litryn_source_history_get(h).steps == 2);
    /* Seven cuts past eight steps: the oldest goes; nine steps at once never fit. */
    const size_t cuts[] = {1, 2, 3, 4, 5, 6, 7};
    const litryn_source_edit many = {13, 0, "abcdefgh", 8};
    CHECK(typed(h, s, &many, true, cuts, 7) && matches(s, "say inside atabcdefgh.", 22));
    CHECK(litryn_source_history_get(h).steps == 8 && litryn_source_history_get(h).truncated == 1);
    const size_t nine[] = {1, 2, 3, 4, 5, 6, 7, 8};
    const litryn_source_edit long_edit = {21, 0, "123456789", 9};
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &long_edit, 17,
                                              false, nine, 8, 0, &entry) == LITRYN_ERROR_LIMIT);
    for (size_t i = 0; i < 8; ++i)
    {
        CHECK(replay(h, s, false));
    }
    CHECK(matches(s, "say inside .", 12));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    /* Typing goes on inside the formatting a step wrote around its text: "y" in `\strong{Z}`
     * joins it, one step; a join before or past the step's insertion refuses. */
    CHECK(litryn_source_create(allocator, "ad", 2, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 8, 16384, &h) == LITRYN_OK);
    const litryn_source_edit styled = {1, 0, "\\strong{Z}", 10};
    CHECK(typed(h, s, &styled, false, NULL, 0) && matches(s, "a\\strong{Z}d", 12));
    const litryn_source_edit before_step = {0, 0, "y", 1}, past_step = {12, 0, "y", 1};
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &before_step, 17,
                                              true, NULL, 0, 0,
                                              &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &past_step, 17, true,
                                              NULL, 0, 0, &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_source_edit inside = {10, 0, "y", 1};
    CHECK(typed(h, s, &inside, true, NULL, 0) && matches(s, "a\\strong{Zy}d", 13));
    CHECK(litryn_source_history_get(h).steps == 1);
    CHECK(replay(h, s, false) && matches(s, "ad", 2));
    CHECK(replay(h, s, true) && matches(s, "a\\strong{Zy}d", 13));
    /* A batch inside the same step has a close of its own. It belongs to the first
     * word even when it replaces part of the step and another word follows it. */
    const litryn_source_edit batch = {10, 1, "\\emph{go on}", 12};
    const size_t second = 9, too_late = 11;
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &batch, 17, true,
                                              &too_late, 1, 1,
                                              &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &batch, 17, true,
                                              NULL, 0, batch.insert_length,
                                              &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    const size_t prior = state.live_count;
    for (size_t fail = 1; fail <= 6; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        const litryn_result r = litryn_source_history_prepare_typed(
            h, s, litryn_source_revision(s), &batch, 17, true, &second, 1, 1, &entry);
        state.fail_on_attempt = 0;
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !entry && state.live_count == prior &&
              litryn_source_history_get(h).steps == 1 && matches(s, "a\\strong{Zy}d", 13));
    }
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &batch, 17, true,
                                              &second, 1, 1, &entry) == LITRYN_OK &&
          entry);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), &batch, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    entry = NULL;
    CHECK(matches(s, "a\\strong{Z\\emph{go on}}d", 24));
    CHECK(replay(h, s, false) && matches(s, "a\\strong{Z\\emph{go }}d", 22));
    CHECK(replay(h, s, false) && matches(s, "ad", 2));
    CHECK(replay(h, s, true) && matches(s, "a\\strong{Z\\emph{go }}d", 22));
    CHECK(replay(h, s, true) && matches(s, "a\\strong{Z\\emph{go on}}d", 24));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    /* A join may replace bytes of the step's own insertion, here the space a word after it spells
     * anew: the step is what it would be written at once, its storage too; bytes beside the
     * insertion refuse, and an allocation failing at each point changes nothing. */
    CHECK(litryn_source_create(allocator, "ad", 2, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 8, 16384, &h) == LITRYN_OK);
    const litryn_source_edit spaced = {1, 0, "\\strong{\\space}", 15};
    CHECK(typed(h, s, &spaced, false, NULL, 0) && matches(s, "a\\strong{\\space}d", 17));
    const litryn_source_edit left = {0, 2, "y", 1}, right = {15, 2, "y", 1};
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &left, 17, true,
                                              NULL, 0, 0, &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &right, 17, true,
                                              NULL, 0, 0, &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_source_edit word = {9, 6, " no", 3};
    const size_t kept = state.live_count;
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &word, 17, true,
                                                  NULL, 0, 0,
                                                  &entry) == LITRYN_ERROR_OUT_OF_MEMORY);
        state.fail_on_attempt = 0;
        CHECK(!entry && state.live_count == kept);
    }
    const size_t half = 2;
    CHECK(typed(h, s, &word, true, &half, 1) && matches(s, "a\\strong{ no}d", 14));
    CHECK(litryn_source_history_get(h).steps == 2);
    CHECK(replay(h, s, false) && matches(s, "a\\strong{ n}d", 13));
    CHECK(replay(h, s, false) && matches(s, "ad", 2));
    CHECK(replay(h, s, true) && matches(s, "a\\strong{ n}d", 13));
    CHECK(replay(h, s, true) && matches(s, "a\\strong{ no}d", 14));
    const size_t stored = litryn_source_history_get(h).storage_bytes;
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(litryn_source_create(allocator, "ad", 2, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 8, 16384, &h) == LITRYN_OK);
    const litryn_source_edit at_once = {1, 0, "\\strong{ n}", 11}, last = {11, 0, "o", 1};
    CHECK(typed(h, s, &at_once, false, NULL, 0) && typed(h, s, &last, false, NULL, 0) &&
          matches(s, "a\\strong{ no}d", 14) &&
          litryn_source_history_get(h).storage_bytes == stored);
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* Backspace or Delete held (EDITOR_APP "Typing and Undo"): a deletion that ends or starts at the
 * place of the newest step's deletion, or goes round it, joins it, one Undo step restoring the
 * bytes in order; a deletion that does not reach it, an insertion step, a redo tail or a deletion
 * with an insertion refuses, changing nothing; an allocation failing at each point leaves the
 * history as it was. */
static bool deleted(litryn_source_history *h, litryn_source *s, const litryn_source_edit *edit)
{
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), edit, 17,
                                                &entry) == LITRYN_OK &&
          entry);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), edit, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    return true;
}

static bool deleted_steps(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_create(allocator, "one two three.", 14, &s) == LITRYN_OK);
    CHECK(litryn_source_history_create(allocator, 8, 16384, &h) == LITRYN_OK);
    /* Nothing to join: no step yet, then an insertion. */
    const litryn_source_edit last = {12, 1, NULL, 0};
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &last, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(typed(h, s, &(litryn_source_edit){13, 0, "!", 1}, false, NULL, 0));
    CHECK(matches(s, "one two three!.", 15));
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &last, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Backspace from after "three": "e", then "e", then "r" (as a two-byte span "hr"). */
    CHECK(replay(h, s, false) && matches(s, "one two three.", 14));
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &last, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_source_history_entry *first = NULL;
    CHECK(litryn_source_history_prepare(h, s, litryn_source_revision(s), &last, 1, 17, &first) ==
              LITRYN_OK &&
          first);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), &last, 1) == LITRYN_OK);
    litryn_source_history_accept(h, first);
    CHECK(matches(s, "one two thre.", 13) && litryn_source_history_get(h).steps == 1);
    const litryn_source_edit back = {11, 1, NULL, 0};
    const litryn_source_history_info held = litryn_source_history_get(h);
    const size_t live = state.live_count;
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &back, 17,
                                                    &entry) == LITRYN_ERROR_OUT_OF_MEMORY);
        state.fail_on_attempt = 0;
        CHECK(!entry && state.live_count == live);
    }
    const litryn_source_history_info same = litryn_source_history_get(h);
    CHECK(same.steps == held.steps && same.storage_bytes == held.storage_bytes &&
          same.content == held.content);
    /* Not adjoining: a byte away, or an insertion with it. */
    const litryn_source_edit apart = {10, 1, NULL, 0};
    const litryn_source_edit respelled = {11, 1, "x", 1};
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &apart, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), &respelled, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(deleted(h, s, &back) && matches(s, "one two thr.", 12));
    CHECK(deleted(h, s, &(litryn_source_edit){9, 2, NULL, 0}) && matches(s, "one two t.", 10));
    CHECK(litryn_source_history_get(h).steps == 1);
    size_t start = 0, length = 0;
    CHECK(litryn_source_history_replay_range(h, false, &start, &length) == LITRYN_OK &&
          start == 9 && length == 4);
    /* One Undo restores "hree", in order; Redo deletes it again. */
    CHECK(replay(h, s, false) && matches(s, "one two three.", 14));
    CHECK(litryn_source_history_get(h).cursor == 0);
    CHECK(replay(h, s, true) && matches(s, "one two t.", 10));
    /* Delete held from after "one": " ", then "t", "w" join the same way, forward. */
    CHECK(litryn_source_history_prepare(h, s, litryn_source_revision(s),
                                        &(litryn_source_edit){3, 1, NULL, 0}, 1, 17,
                                        &first) == LITRYN_OK);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), &(litryn_source_edit){3, 1, NULL, 0},
                              1) == LITRYN_OK);
    litryn_source_history_accept(h, first);
    CHECK(deleted(h, s, &(litryn_source_edit){3, 1, NULL, 0}) && matches(s, "onewo t.", 8));
    CHECK(deleted(h, s, &(litryn_source_edit){3, 2, NULL, 0}) && matches(s, "one t.", 6));
    /* One going round that place: a letter before it and two after. */
    CHECK(deleted(h, s, &(litryn_source_edit){2, 3, NULL, 0}) && matches(s, "on.", 3));
    CHECK(litryn_source_history_get(h).steps == 2);
    CHECK(replay(h, s, false) && matches(s, "one two t.", 10));
    /* Undone, the step is no longer the newest: nothing joins it. */
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s),
                                                &(litryn_source_edit){8, 1, NULL, 0}, 17,
                                                &entry) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(replay(h, s, false) && matches(s, "one two three.", 14));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

static bool place_is(const litryn_source_history *h, bool redo, size_t start, size_t length,
                     unsigned tag)
{
    litryn_source_history_place p = {SIZE_MAX, SIZE_MAX, 99};
    return litryn_source_history_replay_place(h, redo, &p) && p.start == start &&
           p.length == length && p.tag == tag;
}

/* The places beside a step: Undo gives the one before it and Redo the one after it. A joined run
 * keeps where it began, one typed edit's steps meet at each one's end, and an edit that added no
 * step, or a redo tail, changes none. */
static bool places(void)
{
    static const char original[] = "one two three";
    test_allocator_state state = {0};
    litryn_source *s = NULL;
    litryn_source_history *h = NULL;
    CHECK(litryn_source_create(test_allocator_make(&state), original, sizeof(original) - 1, &s) ==
          LITRYN_OK);
    CHECK(litryn_source_history_create(test_allocator_make(&state), 8, 32768, &h) == LITRYN_OK);
    litryn_source_history_place none;
    CHECK(!litryn_source_history_replay_place(h, false, &none));
    /* "two" selected and wrapped, its text selected inside the wrapper. */
    litryn_u64 content = litryn_source_history_get(h).content;
    const litryn_source_edit wrap[] = {{4, 0, "\\strong{", 8}, {7, 0, "}", 1}};
    CHECK(apply(h, s, wrap, 2));
    CHECK(!litryn_source_history_replay_place(h, false, &none));
    litryn_source_history_places(h, litryn_source_history_get(h).content,
                                 &(litryn_source_history_place){1, 1, 1}, NULL, 0);
    CHECK(!litryn_source_history_replay_place(h, false, &none));
    litryn_source_history_places(h, content, &(litryn_source_history_place){4, 3, 5},
                                 &(litryn_source_history_place){12, 3, 6}, 0);
    CHECK(place_is(h, false, 4, 3, 5) && !litryn_source_history_replay_place(h, true, &none));
    CHECK(replay(h, s, false) && place_is(h, true, 12, 3, 6));
    litryn_source_history_places(h, content, NULL, NULL, 0);
    CHECK(place_is(h, true, 12, 3, 6));
    CHECK(replay(h, s, true));
    /* "ab cd " typed at the end as two steps, then "ef" joined to the second, then "g". */
    const size_t end = litryn_source_length(s);
    content = litryn_source_history_get(h).content;
    const litryn_source_edit typed = {end, 0, "ab cd ", 6};
    const size_t cut = 3;
    litryn_source_history_entry *entry = NULL;
    CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &typed, 17, false,
                                              &cut, 1, 0, &entry) == LITRYN_OK);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), &typed, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    litryn_source_history_places(h, content, &(litryn_source_history_place){end, 0, 7},
                                 &(litryn_source_history_place){end + 6, 0, 8}, 0);
    CHECK(place_is(h, false, end + 3, 0, 8));
    static const char further[] = "ef";
    for (size_t i = 0; i < 2; ++i)
    {
        content = litryn_source_history_get(h).content;
        const litryn_source_edit more = {end + 6 + i, 0, further + i, 1};
        CHECK(litryn_source_history_prepare_typed(h, s, litryn_source_revision(s), &more, 17, true,
                                                  NULL, 0, 0, &entry) == LITRYN_OK);
        CHECK(litryn_source_apply(s, litryn_source_revision(s), &more, 1) == LITRYN_OK);
        litryn_source_history_accept(h, entry);
        litryn_source_history_places(h, content, &(litryn_source_history_place){end + 6 + i, 0, 9},
                                     &(litryn_source_history_place){end + 7 + i, 0, 9}, 0);
        CHECK(place_is(h, false, end + 3, 0, 8));
    }
    CHECK(replay(h, s, false) && place_is(h, true, end + 8, 0, 9) && place_is(h, false, end, 0, 7));
    CHECK(replay(h, s, false) && place_is(h, true, end + 3, 0, 8));
    /* Backspace held, twice: the run's place is where it began. */
    const litryn_source_edit cuts[] = {{2, 1, NULL, 0}, {1, 1, NULL, 0}};
    content = litryn_source_history_get(h).content;
    CHECK(apply(h, s, cuts, 1));
    litryn_source_history_places(h, content, &(litryn_source_history_place){3, 0, 1},
                                 &(litryn_source_history_place){2, 0, 1}, 0);
    content = litryn_source_history_get(h).content;
    CHECK(litryn_source_history_prepare_deleted(h, s, litryn_source_revision(s), cuts + 1, 17,
                                                &entry) == LITRYN_OK);
    CHECK(litryn_source_apply(s, litryn_source_revision(s), cuts + 1, 1) == LITRYN_OK);
    litryn_source_history_accept(h, entry);
    litryn_source_history_places(h, content, &(litryn_source_history_place){2, 0, 1},
                                 &(litryn_source_history_place){1, 0, 1}, 0);
    CHECK(place_is(h, false, 3, 0, 1));
    CHECK(replay(h, s, false) && place_is(h, true, 1, 0, 1));
    litryn_source_history_destroy(h);
    litryn_source_destroy(s);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* Steps set on an empty paragraph taken back at once (litryn_source_history_withdraw): the edit
 * gives the bytes and the content before the first of them, whatever each changed and wherever; an
 * allocation failing at each point changes nothing. */
static bool withdrawn_steps(void)
{
    enum
    {
        STEPS = 6,
        SIZE = 512
    };

    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_u32 random = 0x3c6eu;
    size_t several = 0;
    for (size_t round = 0; round < 400; ++round)
    {
        unsigned char texts[STEPS + 1][SIZE];
        size_t lengths[STEPS + 1] = {24};
        litryn_u64 contents[STEPS + 1];
        for (size_t i = 0; i < lengths[0]; ++i)
        {
            texts[0][i] = (unsigned char)('a' + i);
        }
        litryn_source *source = NULL;
        litryn_source_history *history = NULL;
        CHECK(litryn_source_create(allocator, texts[0], lengths[0], &source) == LITRYN_OK &&
              litryn_source_history_create(allocator, 16, 65536, &history) == LITRYN_OK);
        const size_t lasting = round % 3; /* The first steps that stand for good. */
        const size_t undone = round % 5 == 4;
        for (size_t step = 0; step < STEPS; ++step)
        {
            /* Up to three changes, each after the one before it. */
            litryn_source_edit edits[3];
            unsigned char payload[3][4];
            size_t count = 0, from = 0, out = 0, at = 0;
            contents[step] = litryn_source_history_get(history).content;
            for (size_t i = 0; i < 3 && from < lengths[step]; ++i)
            {
                const size_t start = from + next_random(&random) % (lengths[step] - from + 1);
                const size_t room = lengths[step] - start;
                const size_t removed = room ? next_random(&random) % (room > 5 ? 5 : room + 1) : 0;
                const size_t added = next_random(&random) % 4 + !removed;
                for (size_t k = 0; k < added; ++k)
                {
                    payload[i][k % 4] = (unsigned char)('A' + next_random(&random) % 26);
                }
                edits[count++] =
                    (litryn_source_edit){start, removed, payload[i], added > 4 ? 4 : added};
                from = start + removed + 1;
            }
            for (size_t i = 0; i < count; ++i)
            {
                memcpy(texts[step + 1] + out, texts[step] + at, edits[i].start - at);
                out += edits[i].start - at;
                memcpy(texts[step + 1] + out, edits[i].insert, edits[i].insert_length);
                out += edits[i].insert_length;
                at = edits[i].start + edits[i].delete_length;
            }
            memcpy(texts[step + 1] + out, texts[step] + at, lengths[step] - at);
            lengths[step + 1] = out + lengths[step] - at;
            CHECK(lengths[step + 1] <= SIZE);
            CHECK(apply(history, source, edits, count) &&
                  matches(source, texts[step + 1], lengths[step + 1]));
            litryn_source_history_places(history, contents[step], NULL,
                                         &(litryn_source_history_place){step, 0, 1}, 0);
            if (step >= lasting)
            {
                litryn_source_history_set_empty(history, texts[step + 1], false);
            }
            CHECK(litryn_source_history_get(history).provisional == (step >= lasting));
        }
        CHECK(!undone || replay(history, source, false));
        const size_t top = STEPS - undone;
        const litryn_source_history_info before = litryn_source_history_get(history);
        litryn_vector bytes;
        litryn_source_history_withdrawal gone = {0};
        CHECK(litryn_vector_init(&bytes, allocator, 1, 1) == LITRYN_OK);
        for (size_t fail = 1;; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            if (litryn_source_history_withdraw(history, texts[top], &bytes, &gone) == LITRYN_OK)
            {
                break;
            }
            const litryn_source_history_info now = litryn_source_history_get(history);
            CHECK(!gone.steps && now.steps == before.steps && now.content == before.content);
        }
        state.fail_on_attempt = 0;
        CHECK(gone.steps == top - lasting && gone.place.start == top - 1);
        CHECK(gone.same == (lengths[top] == lengths[lasting] &&
                            !memcmp(texts[top], texts[lasting], lengths[top])));
        several += gone.steps > 1;
        CHECK(litryn_source_apply(source, litryn_source_revision(source), &gone.edit, 1) ==
                  LITRYN_OK &&
              matches(source, texts[lasting], lengths[lasting]));
        litryn_source_history_withdraw_accept(history, gone.steps);
        const litryn_source_history_info after = litryn_source_history_get(history);
        CHECK(after.steps == lasting && after.cursor == lasting && !after.provisional &&
              after.content == contents[lasting]);
        for (size_t step = lasting; step--;)
        {
            CHECK(replay(history, source, false) && matches(source, texts[step], lengths[step]));
        }
        litryn_vector_destroy(&bytes);
        litryn_source_history_destroy(history);
        litryn_source_destroy(source);
    }
    CHECK(several > 100);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* A change to "ab" with an x or a y set in it, by what it writes: the step made, and whether it
 * lasts by itself. */
typedef struct set_step
{
    litryn_source_edit edit;
    bool set, lasting;
    const char *text;
    bool provisional; /* Whether the newest step stands only until the person goes on elsewhere. */
    bool memory;      /* Whether the rule needs the bytes the steps before it wrote. */
} set_step;

/* Which steps set on an empty paragraph stand for good (litryn_source_history_set_empty): the one
 * that lasts, unless it gives back the bytes before those under it that do not, and one that gives
 * back what stood for good before a step that lasts. Without memory to tell, a step stands as it
 * says itself. */
static bool set_steps_that_stand(void)
{
    static const set_step rows[][4] = {
        /* Held steps go together, and one taking back all of them with them. */
        {{{1, 0, "x", 1}, true, false, "axb", true, false},
         {{2, 0, "y", 1}, true, false, "axyb", true, false},
         {{1, 2, "", 0}, true, true, "ab", true, true}},
        /* One that lasts stands, with those under it; the ones after it go. */
        {{{1, 0, "x", 1}, true, false, "axb", true, false},
         {{2, 0, "y", 1}, true, true, "axyb", false, false},
         {{2, 1, "", 0}, true, false, "axb", true, false}},
        /* Taking back the one that lasts gives what stood before it: that stands. */
        {{{1, 0, "x", 1}, true, true, "axb", false, false},
         {{1, 1, "", 0}, true, false, "ab", false, true}},
        {{{1, 0, "x", 1}, true, true, "axb", false, false},
         {{2, 0, "y", 1}, true, false, "axyb", true, false},
         {{1, 2, "", 0}, true, false, "ab", false, true}},
        /* What stood between them goes, with the bytes it gives back. */
        {{{1, 0, "x", 1}, true, true, "axb", false, false},
         {{2, 0, "y", 1}, true, false, "axyb", true, false},
         {{2, 1, "", 0}, true, true, "axb", true, true}},
        /* Another kind of step ends the run: the bytes before it stand. */
        {{{1, 0, "x", 1}, true, false, "axb", true, false},
         {{0, 0, "y", 1}, false, false, "yaxb", false, false},
         {{0, 1, "", 0}, true, false, "axb", true, false}},
    };
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    for (size_t row = 0; row < 2 * (sizeof(rows) / sizeof(rows[0])); ++row)
    {
        const set_step *step = rows[row / 2];
        const bool failing = row % 2;
        litryn_source *source = NULL;
        litryn_source_history *history = NULL;
        CHECK(litryn_source_create(allocator, "ab", 2, &source) == LITRYN_OK &&
              litryn_source_history_create(allocator, 16, 65536, &history) == LITRYN_OK);
        for (size_t i = 0; i < 4 && step[i].text; ++i)
        {
            CHECK(apply(history, source, &step[i].edit, 1) &&
                  matches(source, (const unsigned char *)step[i].text, strlen(step[i].text)));
            if (step[i].set)
            {
                state.fail_on_attempt = failing ? state.attempts + 1 : 0;
                litryn_source_history_set_empty(history, (const unsigned char *)step[i].text,
                                                step[i].lasting);
                state.fail_on_attempt = 0;
            }
            CHECK(litryn_source_history_get(history).provisional ==
                  (failing && step[i].memory ? !step[i].lasting : step[i].provisional));
        }
        litryn_source_history_destroy(history);
        litryn_source_destroy(source);
    }
    /* None is taken back where one waits for Redo that stands, or once they are settled. */
    litryn_source *source = NULL;
    litryn_source_history *history = NULL;
    CHECK(litryn_source_create(allocator, "ab", 2, &source) == LITRYN_OK &&
          litryn_source_history_create(allocator, 16, 65536, &history) == LITRYN_OK);
    CHECK(!litryn_source_history_get(history).provisional);
    litryn_source_history_set_empty(history, (const unsigned char *)"ab", false); /* No step yet. */
    CHECK(apply(history, source, &(litryn_source_edit){1, 0, "x", 1}, 1));
    litryn_source_history_set_empty(history, (const unsigned char *)"axb", false);
    CHECK(litryn_source_history_get(history).provisional);
    CHECK(apply(history, source, &(litryn_source_edit){0, 0, "y", 1}, 1) &&
          !litryn_source_history_get(history).provisional);
    CHECK(replay(history, source, false) && !litryn_source_history_get(history).provisional);
    litryn_vector bytes;
    litryn_source_history_withdrawal gone = {.steps = 1};
    CHECK(litryn_vector_init(&bytes, allocator, 1, 1) == LITRYN_OK &&
          litryn_source_history_withdraw(history, (const unsigned char *)"axb", &bytes, &gone) ==
              LITRYN_OK &&
          !gone.steps && gone.place.start == SIZE_MAX);
    CHECK(replay(history, source, false) &&
          apply(history, source, &(litryn_source_edit){1, 0, "z", 1}, 1));
    litryn_source_history_set_empty(history, (const unsigned char *)"azb", false);
    CHECK(litryn_source_history_get(history).provisional);
    litryn_source_history_settle(history);
    CHECK(!litryn_source_history_get(history).provisional &&
          litryn_source_history_get(history).steps == 1);
    litryn_vector_destroy(&bytes);
    litryn_source_history_destroy(history);
    litryn_source_destroy(source);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

int main(void)
{
    return batches() && failure_and_pruning() && attachments() && typed_steps() &&
                   deleted_steps() && byte_state_oracle() && places() && withdrawn_steps() &&
                   set_steps_that_stand()
               ? 0
               : 1;
}
