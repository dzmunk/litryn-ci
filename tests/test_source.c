#include "test.h"

#include <string.h>

#include "litryn/source.h"

typedef struct comparison
{
    const unsigned char *expected;
    size_t length;
    size_t seen;
    size_t calls;
} comparison;

static litryn_result compare_span(void *user, const unsigned char *bytes, size_t length)
{
    comparison *state = user;
    if (length == 0 || length > state->length - state->seen ||
        memcmp(bytes, state->expected + state->seen, length) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    state->seen += length;
    ++state->calls;
    return LITRYN_OK;
}

static bool source_matches(const litryn_source *source, const void *bytes, size_t length)
{
    void *allocation = NULL;
    unsigned char *output;
    comparison state = {bytes, length, 0, 0};
    const litryn_u64 revision = litryn_source_revision(source);
    CHECK(litryn_source_length(source) == length);
    CHECK(litryn_allocate(litryn_allocator_system(), length + 2, 1, &allocation) == LITRYN_OK);
    output = allocation;
    memset(output, 0xa5, length + 2);
    CHECK(litryn_source_copy(source, revision, 0, length, output + 1) == LITRYN_OK);
    CHECK(output[0] == 0xa5 && output[length + 1] == 0xa5);
    CHECK(length == 0 || memcmp(output + 1, bytes, length) == 0);
    CHECK(litryn_source_visit(source, revision, 0, length, compare_span, &state) == LITRYN_OK);
    CHECK(state.seen == length);
    CHECK(length != 0 || state.calls == 0);
    litryn_deallocate(litryn_allocator_system(), allocation, length + 2, 1);
    return true;
}

static litryn_result edit_one(litryn_source *source, size_t start, size_t deleted,
                              const void *bytes, size_t length)
{
    const litryn_source_edit edit = {start, deleted, bytes, length};
    return litryn_source_apply(source, litryn_source_revision(source), &edit, 1);
}

static bool basic_edits(void)
{
    const struct
    {
        size_t start;
        size_t deleted;
        const char *insert;
        size_t inserted;
        const char *expected;
        size_t length;
    } cases[] = {{0, 0, "XY", 2, "XYabcdef", 8}, {3, 0, "XY", 2, "abcXYdef", 8},
                 {6, 0, "XY", 2, "abcdefXY", 8}, {0, 2, NULL, 0, "cdef", 4},
                 {2, 2, NULL, 0, "abef", 4},     {4, 2, NULL, 0, "abcd", 4},
                 {2, 3, "XY", 2, "abXYf", 5},    {0, 6, NULL, 0, NULL, 0}};

    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *source = NULL;
    CHECK(litryn_source_length(NULL) == 0 && litryn_source_revision(NULL) == 0);
    litryn_source_destroy(NULL);
    CHECK(litryn_source_create(allocator, NULL, 0, &source) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == 1);
    CHECK(source_matches(source, NULL, 0));
    CHECK(litryn_source_copy(source, 1, 0, 0, NULL) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, NULL, 0) == LITRYN_OK);
    CHECK(edit_one(source, 0, 0, NULL, 0) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == 1 && source_matches(source, NULL, 0));
    CHECK(edit_one(source, 0, 0, "abc", 3) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == 2 && source_matches(source, "abc", 3));
    CHECK(edit_one(source, 0, 3, NULL, 0) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == 3 && source_matches(source, NULL, 0));
    litryn_source_destroy(source);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(litryn_source_create(allocator, "abcdef", 6, &source) == LITRYN_OK);
        CHECK(source_matches(source, "abcdef", 6));
        CHECK(edit_one(source, cases[i].start, cases[i].deleted, cases[i].insert,
                       cases[i].inserted) == LITRYN_OK);
        CHECK(litryn_source_revision(source) == 2);
        CHECK(source_matches(source, cases[i].expected, cases[i].length));
        litryn_source_destroy(source);
    }
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool byte_preservation(void)
{
    const unsigned char utf8[] = {'H',  0xc3, 0xa9, ' ',  0xe4, 0xb8, 0x96, 0xe7,
                                  0x95, 0x8c, ' ',  0xf0, 0x9f, 0x98, 0x80};
    /* BOM, each newline form, NUL, invalid lead/continuation bytes, overlong
     * encoding, and an incomplete multibyte suffix. No C string operations. */
    const unsigned char raw[] = {0xef, 0xbb, 0xbf, 'A',  '\n', 'B',  '\r', '\n', 'C',
                                 '\r', 0,    0xff, 0x80, 0xc0, 0xaf, 0xe2, 0x82};
    unsigned char all_bytes[256];
    unsigned char original_copy[256];
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), utf8, sizeof(utf8), &source) ==
          LITRYN_OK);
    CHECK(source_matches(source, utf8, sizeof(utf8)));
    /* An edit may split a UTF-8 scalar. Storage neither repairs nor rejects it. */
    CHECK(edit_one(source, 2, 0, raw, sizeof(raw)) == LITRYN_OK);
    CHECK(edit_one(source, 2, sizeof(raw), NULL, 0) == LITRYN_OK);
    CHECK(source_matches(source, utf8, sizeof(utf8)));
    litryn_source_destroy(source);
    CHECK(litryn_source_create(litryn_allocator_system(), raw, sizeof(raw), &source) == LITRYN_OK);
    CHECK(source_matches(source, raw, sizeof(raw)));
    for (size_t start = 0; start <= sizeof(raw); ++start)
    {
        for (size_t length = 0; length <= sizeof(raw) - start; ++length)
        {
            unsigned char output[sizeof(raw) + 1];
            comparison state = {raw + start, length, 0, 0};
            memset(output, 0x5a, sizeof(output));
            CHECK(litryn_source_copy(source, 1, start, length, output) == LITRYN_OK);
            CHECK(memcmp(output, raw + start, length) == 0 && output[length] == 0x5a);
            CHECK(litryn_source_visit(source, 1, start, length, compare_span, &state) == LITRYN_OK);
            CHECK(state.seen == length);
        }
    }
    CHECK(edit_one(source, sizeof(raw), 0, raw, sizeof(raw)) == LITRYN_OK);
    {
        unsigned char twice[2 * sizeof(raw)];
        memcpy(twice, raw, sizeof(raw));
        memcpy(twice + sizeof(raw), raw, sizeof(raw));
        CHECK(source_matches(source, twice, sizeof(twice)));
    }
    litryn_source_destroy(source);
    for (size_t i = 0; i < sizeof(all_bytes); ++i)
    {
        all_bytes[i] = (unsigned char)i;
    }
    memcpy(original_copy, all_bytes, sizeof(all_bytes));
    CHECK(litryn_source_create(litryn_allocator_system(), all_bytes, sizeof(all_bytes), &source) ==
          LITRYN_OK);
    memset(all_bytes, 0, sizeof(all_bytes));
    CHECK(source_matches(source, original_copy, sizeof(original_copy)));
    CHECK(edit_one(source, 0, sizeof(original_copy), NULL, 0) == LITRYN_OK);
    CHECK(edit_one(source, 0, 0, original_copy, sizeof(original_copy)) == LITRYN_OK);
    CHECK(source_matches(source, original_copy, sizeof(original_copy)));
    litryn_source_destroy(source);
    return true;
}

typedef struct borrowed_spans
{
    const unsigned char *bytes[16];
    size_t lengths[16];
    size_t count;
} borrowed_spans;

static litryn_result borrow_span(void *user, const unsigned char *bytes, size_t length)
{
    borrowed_spans *spans = user;
    if (spans->count == sizeof(spans->bytes) / sizeof(spans->bytes[0]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    spans->bytes[spans->count] = bytes;
    spans->lengths[spans->count] = length;
    ++spans->count;
    return LITRYN_OK;
}

static litryn_result stop_visit(void *user, const unsigned char *bytes, size_t length)
{
    size_t *calls = user;
    (void)bytes;
    (void)length;
    ++*calls;
    return LITRYN_ERROR_LIMIT;
}

static bool pieces_and_reads(void)
{
    litryn_source *source = NULL;
    borrowed_spans spans = {0};
    const unsigned char expected[] = "XabXYacd";
    CHECK(litryn_source_create(litryn_allocator_system(), "abcd", 4, &source) == LITRYN_OK);
    CHECK(edit_one(source, 2, 0, "XY", 2) == LITRYN_OK);
    /* Each borrowed range is contained in one current backing span. No public
     * assertion depends on how many chunks a traversal chooses to deliver. */
    CHECK(litryn_source_visit(source, 2, 2, 1, borrow_span, &spans) == LITRYN_OK);
    CHECK(spans.count == 1 && spans.lengths[0] == 1);
    CHECK(litryn_source_visit(source, 2, 0, 1, borrow_span, &spans) == LITRYN_OK);
    {
        const litryn_source_edit edits[] = {{0, 0, spans.bytes[0], 1}, {4, 0, spans.bytes[1], 1}};
        CHECK(litryn_source_apply(source, 2, edits, 2) == LITRYN_OK);
    }
    CHECK(source_matches(source, expected, sizeof(expected) - 1));
    for (size_t start = 0; start < sizeof(expected); ++start)
    {
        for (size_t length = 0; length < sizeof(expected) - start; ++length)
        {
            unsigned char output[sizeof(expected)];
            comparison state = {expected + start, length, 0, 0};
            CHECK(litryn_source_copy(source, 3, start, length, output) == LITRYN_OK);
            CHECK(memcmp(output, expected + start, length) == 0);
            CHECK(litryn_source_visit(source, 3, start, length, compare_span, &state) == LITRYN_OK);
            CHECK(state.seen == length);
        }
    }
    {
        unsigned char output[16];
        unsigned char untouched[16];
        size_t calls = 0;
        memset(output, 0x5a, sizeof(output));
        memcpy(untouched, output, sizeof(output));
        CHECK(litryn_source_copy(source, 3, 11, 0, output) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_copy(source, 3, 1, SIZE_MAX, output) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_copy(source, 3, 0, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_copy(source, 2, 0, 1, output) == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_source_copy(NULL, 0, 0, 0, output) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(memcmp(output, untouched, sizeof(output)) == 0);
        CHECK(litryn_source_visit(source, 3, 0, 0, NULL, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_visit(source, 2, 0, 0, stop_visit, &calls) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_source_visit(source, 3, 11, 0, stop_visit, &calls) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_visit(source, 3, 1, SIZE_MAX, stop_visit, &calls) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_source_visit(source, 3, 8, 0, stop_visit, &calls) == LITRYN_OK);
        CHECK(calls == 0);
        CHECK(litryn_source_visit(source, 3, 0, 8, stop_visit, &calls) == LITRYN_ERROR_LIMIT);
        CHECK(calls == 1);
        CHECK(source_matches(source, expected, sizeof(expected) - 1));
    }
    /* Replacement crosses both original and appended runs. */
    CHECK(edit_one(source, 1, 6, "!", 1) == LITRYN_OK);
    CHECK(source_matches(source, "X!d", 3));
    litryn_source_destroy(source);
    return true;
}

static bool batches_and_noops(void)
{
    test_allocator_state state = {0};
    litryn_source *source = NULL;
    const litryn_source_edit batch[] = {
        {0, 1, "XY", 2}, {3, 2, NULL, 0}, {7, 1, "!", 1}, {10, 0, "END", 3}};
    const litryn_source_edit adjacent[] = {{1, 2, "X", 1}, {3, 2, "Y", 1}};
    CHECK(litryn_source_create(test_allocator_make(&state), "abcdefghij", 10, &source) ==
          LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, batch, 4) == LITRYN_OK);
    CHECK(source_matches(source, "XYbcfg!ijEND", 12) && litryn_source_revision(source) == 2);
    litryn_source_destroy(source);
    CHECK(litryn_source_create(test_allocator_make(&state), "abcdef", 6, &source) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, adjacent, 2) == LITRYN_OK);
    CHECK(source_matches(source, "aXYf", 4));
    litryn_source_destroy(source);
    CHECK(litryn_source_create(test_allocator_make(&state), "aaaa", 4, &source) == LITRYN_OK);
    {
        const litryn_source_edit cancel[] = {{0, 1, NULL, 0}, {4, 0, "a", 1}};
        const litryn_source_edit replace[] = {{0, 2, "a", 1}, {2, 2, "aaa", 3}};
        const size_t attempts = state.attempts;
        borrowed_spans before = {0};
        borrowed_spans after = {0};
        CHECK(litryn_source_visit(source, 1, 0, 4, borrow_span, &before) == LITRYN_OK);
        state.fail = true;
        CHECK(litryn_source_apply(source, 1, NULL, 0) == LITRYN_OK);
        CHECK(edit_one(source, 1, 0, NULL, 0) == LITRYN_OK);
        CHECK(edit_one(source, 4, 0, "ignored", 0) == LITRYN_OK);
        CHECK(edit_one(source, 1, 2, "aa", 2) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, cancel, 2) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, replace, 2) == LITRYN_OK);
        CHECK(litryn_source_revision(source) == 1 && state.attempts == attempts);
        CHECK(source_matches(source, "aaaa", 4));
        CHECK(litryn_source_visit(source, 1, 0, 4, borrow_span, &after) == LITRYN_OK);
        CHECK(before.count == after.count && before.bytes[0] == after.bytes[0]);
        state.fail = false;
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool invalid_batches(void)
{
    const struct
    {
        litryn_source_edit edits[2];
        size_t count;
        litryn_result result;
    } cases[] = {{{{1, 3, "X", 1}, {2, 1, "Y", 1}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{3, 0, "X", 1}, {1, 0, "Y", 1}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{1, 0, "X", 1}, {1, 0, "Y", 1}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{1, 0, NULL, 0}, {1, 0, NULL, 0}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{1, 3, NULL, 0}, {2, 0, NULL, 0}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{0, 0, "X", 1}, {7, 0, NULL, 0}}, 2, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{6, 1, NULL, 0}, {0}}, 1, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{1, SIZE_MAX, NULL, 0}, {0}}, 1, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{SIZE_MAX, 0, NULL, 0}, {0}}, 1, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{0, 0, NULL, 1}, {0}}, 1, LITRYN_ERROR_INVALID_ARGUMENT},
                 {{{0, 0, "x", SIZE_MAX}, {0}}, 1, LITRYN_ERROR_OVERFLOW},
                 {{{0, 1, "x", SIZE_MAX}, {1, 1, "x", 1}}, 2, LITRYN_ERROR_OVERFLOW}};

    test_allocator_state state = {0};
    litryn_source *source = NULL;
    CHECK(litryn_source_create(test_allocator_make(&state), "abcdef", 6, &source) == LITRYN_OK);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const size_t attempts = state.attempts;
        CHECK(litryn_source_apply(source, 1, cases[i].edits, cases[i].count) == cases[i].result);
        CHECK(source_matches(source, "abcdef", 6) && litryn_source_revision(source) == 1);
        CHECK(state.attempts == attempts);
    }
    CHECK(litryn_source_apply(source, 0, NULL, 0) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(source_matches(source, "abcdef", 6) && litryn_source_revision(source) == 1);
    CHECK(litryn_source_apply(source, 2, cases[0].edits, 1) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(source_matches(source, "abcdef", 6) && litryn_source_revision(source) == 1);
    CHECK(litryn_source_apply(source, 1, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(source_matches(source, "abcdef", 6) && litryn_source_revision(source) == 1);
    CHECK(litryn_source_apply(source, 1, cases[0].edits, SIZE_MAX) == LITRYN_ERROR_OVERFLOW);
    CHECK(source_matches(source, "abcdef", 6) && litryn_source_revision(source) == 1);
    CHECK(litryn_source_apply(NULL, 1, NULL, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(edit_one(source, 0, 6, "x", 1) == LITRYN_OK);
    {
        const litryn_source_edit huge = {0, 1, "x", SIZE_MAX};
        /* Result length fits size_t, but the append-only backing would overflow. */
        CHECK(litryn_source_apply(source, 2, &huge, 1) == LITRYN_ERROR_OVERFLOW);
        CHECK(source_matches(source, "x", 1) && litryn_source_revision(source) == 2);
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool compaction_api(void)
{
    const unsigned char raw[] = {0xef, 0xbb, 0xbf, 0, 0xff, '\r', '\n', 0xc0, 0xaf, '\r'};
    unsigned char expected[sizeof(raw)];
    test_allocator_state state = {0};
    litryn_source *source = NULL;
    size_t attempts;
    litryn_u64 revision;
    memcpy(expected, raw, sizeof(raw));
    CHECK(litryn_source_compact(NULL, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_create(test_allocator_make(&state), raw, sizeof(raw), &source) ==
          LITRYN_OK);
    attempts = state.attempts;
    CHECK(litryn_source_compact(source, 0) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_source_compact(source, 1) == LITRYN_OK);
    CHECK(state.attempts == attempts);
    {
        const unsigned char replacement[] = {0x80, 0};
        const litryn_source_edit edit = {4, 2, replacement, sizeof(replacement)};
        memcpy(expected + 4, replacement, sizeof(replacement));
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
    }
    revision = litryn_source_revision(source);
    CHECK(revision == 2 && source_matches(source, expected, sizeof(expected)));
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == revision);
    CHECK(source_matches(source, expected, sizeof(expected)));
    attempts = state.attempts;
    CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
    CHECK(state.attempts == attempts);
    CHECK(edit_one(source, sizeof(expected), 0, "!", 1) == LITRYN_OK);
    CHECK(litryn_source_revision(source) == revision + 1u);
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool create_failures(void)
{
    litryn_source *sentinel = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &sentinel) == LITRYN_OK);
    for (size_t fail = 1; fail <= 4; ++fail)
    {
        test_allocator_state state = {0};
        litryn_source *source = sentinel;
        state.fail_on_attempt = fail;
        {
            const litryn_result result =
                litryn_source_create(test_allocator_make(&state), "abc", 3, &source);
            if (result == LITRYN_OK)
            {
                CHECK(fail == 4 && source_matches(source, "abc", 3));
                litryn_source_destroy(source);
            }
            else
            {
                CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && source == sentinel);
            }
        }
        CHECK(state.live_count == 0 && state.allocations == state.deallocations);
        CHECK(!state.metadata_error);
    }
    {
        const litryn_allocator invalid = {0};
        litryn_source *source = sentinel;
        CHECK(litryn_source_create(invalid, NULL, 0, &source) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(source == sentinel);
        CHECK(litryn_source_create(litryn_allocator_system(), NULL, 1, &source) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(source == sentinel);
        CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    litryn_source_destroy(sentinel);
    return true;
}

static bool transaction_failures(void)
{
    /* Sweep every allocation until the transaction succeeds. The insertion
     * cases exercise insertion staging, replacement piece storage, then new or
     * growing add storage. Deletion tests piece staging with no insertion. */
    for (size_t scenario = 0; scenario < 3; ++scenario)
    {
        size_t failures = 0;
        bool succeeded = false;
        for (size_t fail = 1; fail <= 32; ++fail)
        {
            test_allocator_state state = {0};
            litryn_source *source = NULL;
            borrowed_spans before_spans = {0};
            unsigned char before[16];
            size_t length;
            size_t live;
            litryn_u64 revision;
            litryn_result result;
            litryn_source_edit edits[] = {{1, 2, "123456789", 9}, {6, 1, "!", 1}};
            CHECK(litryn_source_create(test_allocator_make(&state), "abcdefgh", 8, &source) ==
                  LITRYN_OK);
            if (scenario == 1)
            {
                CHECK(edit_one(source, 3, 0, "XY", 2) == LITRYN_OK);
                /* Also exercise insertion aliasing an old add-buffer span on
                 * every failure path and on the successful growth path. */
                CHECK(litryn_source_visit(source, 2, 3, 1, borrow_span, &before_spans) ==
                      LITRYN_OK);
                edits[1].insert = before_spans.bytes[0];
                edits[1].insert_length = 1;
                before_spans = (borrowed_spans){0};
            }
            else if (scenario == 2)
            {
                edits[0].insert = NULL;
                edits[0].insert_length = 0;
                edits[1].insert = NULL;
                edits[1].insert_length = 0;
            }
            length = litryn_source_length(source);
            revision = litryn_source_revision(source);
            live = state.live_count;
            CHECK(litryn_source_copy(source, revision, 0, length, before) == LITRYN_OK);
            CHECK(litryn_source_visit(source, revision, 0, length, borrow_span, &before_spans) ==
                  LITRYN_OK);
            state.fail_on_attempt = state.attempts + fail;
            result = litryn_source_apply(source, revision, edits, 2);
            if (result == LITRYN_OK)
            {
                CHECK(litryn_source_revision(source) == revision + 1);
                succeeded = true;
            }
            else
            {
                borrowed_spans after = {0};
                CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(litryn_source_revision(source) == revision &&
                      source_matches(source, before, length));
                CHECK(state.live_count == live);
                CHECK(litryn_source_visit(source, revision, 0, length, borrow_span, &after) ==
                      LITRYN_OK);
                CHECK(after.count == before_spans.count);
                for (size_t i = 0; i < after.count; ++i)
                {
                    CHECK(after.bytes[i] == before_spans.bytes[i]);
                    CHECK(after.lengths[i] == before_spans.lengths[i]);
                }
                ++failures;
                /* The same source remains usable after a staging failure. */
                state.fail_on_attempt = 0;
                CHECK(litryn_source_apply(source, revision, edits, 2) == LITRYN_OK);
            }
            CHECK(source_matches(source,
                                 scenario == 0   ? "a123456789def!h"
                                 : scenario == 1 ? "a123456789XYdXfgh"
                                                 : "adefh",
                                 scenario == 0   ? 15
                                 : scenario == 1 ? 17
                                                 : 5));
            litryn_source_destroy(source);
            CHECK(state.live_count == 0 && state.allocations == state.deallocations);
            CHECK(!state.metadata_error);
            if (succeeded)
            {
                break;
            }
        }
        CHECK(succeeded && failures >= (scenario == 2 ? 0u : 2u));
    }
    return true;
}

static litryn_u32 random_next(litryn_u32 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static bool differential_edits(void)
{
    unsigned char reference[4096] = {0};
    unsigned char next[4096];
    size_t length = 0;
    litryn_u32 random = UINT32_C(0x6d2b79f5);
    test_allocator_state state = {0};
    litryn_source *source = NULL;
    CHECK(litryn_source_create(test_allocator_make(&state), NULL, 0, &source) == LITRYN_OK);
    for (size_t step = 0; step < 10000; ++step)
    {
        litryn_source_edit edits[4];
        unsigned char insertions[4][12];
        size_t count = 0;
        size_t earliest = 0;
        size_t consumed = 0;
        size_t produced = 0;
        const litryn_u64 revision = litryn_source_revision(source);
        const size_t requested = (size_t)(random_next(&random) % 4) + 1;
        while (count < requested && earliest <= length)
        {
            const size_t start = earliest + (size_t)random_next(&random) % (length - earliest + 1);
            const size_t available = length - start;
            const size_t maximum_delete = available < 12 ? available : 12;
            const size_t deleted = (size_t)random_next(&random) % (maximum_delete + 1);
            const size_t inserted = (size_t)random_next(&random) % 13;
            for (size_t i = 0; i < inserted; ++i)
            {
                insertions[count][i] = (unsigned char)random_next(&random);
            }
            edits[count] = (litryn_source_edit){start, deleted, insertions[count], inserted};
            ++count;
            earliest = start + (deleted == 0 ? 1 : deleted);
        }
        if (length > 1024)
        {
            edits[0] = (litryn_source_edit){0, length / 2, NULL, 0};
            count = 1;
        }
        /* Independent flat reference: concatenate pre-edit retained ranges and
         * inserts. Never adjust the later edit offsets as earlier edits apply. */
        for (size_t i = 0; i < count; ++i)
        {
            const size_t retained = edits[i].start - consumed;
            CHECK(retained + edits[i].insert_length <= sizeof(next) - produced);
            memcpy(next + produced, reference + consumed, retained);
            produced += retained;
            if (edits[i].insert_length != 0)
            {
                memcpy(next + produced, edits[i].insert, edits[i].insert_length);
                produced += edits[i].insert_length;
            }
            consumed = edits[i].start + edits[i].delete_length;
        }
        CHECK(length - consumed <= sizeof(next) - produced);
        memcpy(next + produced, reference + consumed, length - consumed);
        produced += length - consumed;
        {
            const bool changed = produced != length || memcmp(next, reference, length) != 0;
            CHECK(litryn_source_apply(source, revision, edits, count) == LITRYN_OK);
            CHECK(litryn_source_revision(source) == revision + (changed ? 1u : 0u));
        }
        CHECK(source_matches(source, next, produced));
        memcpy(reference, next, produced);
        length = produced;
    }
    litryn_source_destroy(source);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

bool test_source(void)
{
    CHECK(basic_edits());
    CHECK(byte_preservation());
    CHECK(pieces_and_reads());
    CHECK(batches_and_noops());
    CHECK(invalid_batches());
    CHECK(compaction_api());
    CHECK(create_failures());
    CHECK(transaction_failures());
    CHECK(differential_edits());
    return true;
}
