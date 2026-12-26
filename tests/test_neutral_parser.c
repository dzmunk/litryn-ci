#include "test.h"
#include "test_syntax_check.h"
#include <stdlib.h>
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *tree, *conservative;
} fixture;

/* A tree on `allocator`; its stream on it too when `shared`, so the tree's token ledger shares the
 * stream's blocks rather than copying them. */
static bool create_on(fixture *f, const void *bytes, size_t size, litryn_allocator allocator,
                      bool shared)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, size, &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(shared ? allocator : litryn_allocator_system(), &f->tokens) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f->tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->conservative) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->tree, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->conservative, f->source, f->tokens, 1) == LITRYN_OK);
    f->conservative->test_disable_neutral = true;
    return true;
}

static bool create(fixture *f, const void *bytes, size_t size, litryn_allocator allocator)
{
    return create_on(f, bytes, size, allocator, false);
}

static void destroy(fixture *f)
{
    litryn_syntax_tree_destroy(f->conservative);
    litryn_syntax_tree_destroy(f->tree);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool oracle(fixture *f)
{
    const litryn_u64 rev = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    unsigned char *bytes = malloc(length == 0 ? 1 : length);
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    CHECK(bytes != NULL);
    CHECK(litryn_source_copy(f->source, rev, 0, length, bytes) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, f->source, rev) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, f->source, tokens, rev) == LITRYN_OK);
    CHECK(test_syntax_equal(tree, f->tree));
    CHECK(test_syntax_equal(tree, f->conservative));
    CHECK(test_syntax_check(f->tree, f->source, tokens, bytes, length));
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    free(bytes);
    return true;
}

static bool edit(fixture *f, size_t at, size_t deleted, const void *bytes, size_t size, bool local,
                 bool audit)
{
    const litryn_u64 rev = litryn_source_revision(f->source);
    const size_t old = litryn_source_length(f->source);
    const litryn_source_edit e = {at, deleted, bytes, size};
    const litryn_text_change c = {at, deleted, size};
    const litryn_text_transition t = {rev, rev + 1, old, old - deleted + size, &c, 1};
    unsigned char *expected = malloc(t.new_length == 0 ? 1 : t.new_length);
    CHECK(expected != NULL);
    CHECK(litryn_source_copy(f->source, rev, 0, at, expected) == LITRYN_OK);
    if (size != 0)
        memcpy(expected + at, bytes, size);
    CHECK(litryn_source_copy(f->source, rev, at + deleted, old - at - deleted,
                             expected + at + size) == LITRYN_OK);
    CHECK(litryn_source_apply(f->source, rev, &e, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &t) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    const litryn_result status =
        litryn_syntax_tree_update_evidenced(f->tree, f->source, f->tokens, &t, &evidence);
    if (status != LITRYN_OK)
    {
        fprintf(stderr, "update status=%d rev=%llu\n", (int)status, (unsigned long long)rev);
    }
    CHECK(status == LITRYN_OK);
    CHECK(f->tree->neutral_work.local == local);
    if (local)
    {
        CHECK(f->tree->neutral_work.inserted_bytes == size);
        CHECK(f->tree->neutral_work.boundary_bytes <= 8);
        CHECK(f->tree->neutral_work.proof_records <= 9);
        CHECK(f->tree->stats.records <= 3);
        CHECK(evidence->region_count == 1);
    }
    CHECK(litryn_syntax_evidence_validate(evidence, f->tree, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f->conservative, f->source, f->tokens, &t) == LITRYN_OK);
    CHECK(test_syntax_equal(f->tree, f->conservative));
    CHECK(test_syntax_check(f->tree, f->source, f->tokens, expected, t.new_length));
    CHECK(f->tree->source_revision == rev + 1);
    if (audit)
        CHECK(oracle(f));
    litryn_syntax_evidence_destroy(evidence);
    free(expected);
    return true;
}

static bool positive_size(const unsigned char *input, size_t size)
{
    static const unsigned char payload[] = {'X',  0xc3, 0xa9, 0xce, 0xbb, 0xe2, 0x82,
                                            0xac, 0xf0, 0x9f, 0x98, 0x80, 0,    0xff};
    for (size_t position = 0; position < 3; ++position)
    {
        fixture f;
        CHECK(create(&f, input, size, litryn_allocator_system()));
        const size_t at = position == 0 ? 1 : position == 1 ? size / 2 : size - 1;
        CHECK(edit(&f, at, 0, payload, sizeof(payload), true, true));
        CHECK(litryn_syntax_tree_node_count(f.tree) == 3);
        CHECK(test_syntax_record(f.tree, 2).info.kind == LITRYN_SYNTAX_RAW_CONTENT);
        CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
        CHECK(edit(&f, at + 1, 0, "more words", 10, true, true));
        destroy(&f);
    }
    return true;
}

static bool positives(void)
{
    const size_t sizes[] = {32, 1024, 16384, 131072, 1048576};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
    {
        unsigned char *input = malloc(sizes[i]);
        CHECK(input != NULL);
        memset(input, 'a', sizes[i]);
        const bool success = positive_size(input, sizes[i]);
        free(input);
        CHECK(success);
    }
    const char *surroundings[] = {"aaa\n\nbbb\n\nccc", "aaa\r\n\r\nbbb\r\n\r\nccc",
                                  "aaa\r\rbbb\r\rccc"};
    for (size_t i = 0; i < 3; ++i)
    {
        fixture f;
        const char *middle = strstr(surroundings[i], "bbb");
        CHECK(create(&f, surroundings[i], strlen(surroundings[i]), litryn_allocator_system()));
        CHECK(edit(&f, (size_t)(middle - surroundings[i]) + 1, 0, "abc", 3, true, true));
        CHECK(edit(&f, 1, 0, "xyz", 3, true, true));
        destroy(&f);
    }
    return true;
}

static bool fallbacks(void)
{
    static const char *payloads[] = {"*", "***", "`",  "``", "$",    "\\", "\\",    "[", "]", "(",
                                     ")", "//",  "--", "\n", "\r\n", "#",  "Xabc*", "-", ":"};
    for (size_t i = 0; i < sizeof(payloads) / sizeof(payloads[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
        CHECK(edit(&f, 3, 0, payloads[i], strlen(payloads[i]), false, true));
        destroy(&f);
    }
    const char *shapes[] = {"*abcdef*",
                            "***abcdef",
                            "`abcdef`",
                            "$ x $",
                            "\\format{abcdef}",
                            "\\document\nabcdef ",
                            "\\paragraph{abcdef}",
                            "  abcdef",
                            "abc\ndef",
                            "abc $5 def",
                            "abc \\x def",
                            "abc \\* def"};
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, shapes[i], strlen(shapes[i]), litryn_allocator_system()));
        CHECK(edit(&f, strlen(shapes[i]) / 2, 0, "X", 1, false, true));
        destroy(&f);
    }
    fixture f;
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    CHECK(edit(&f, 0, 0, "X", 1, false, true));
    CHECK(edit(&f, 7, 0, "X", 1, false, true));
    CHECK(edit(&f, 3, 0, "*", 1, false, true));
    CHECK(edit(&f, 3, 1, NULL, 0, false, true));
    CHECK(edit(&f, 3, 0, "X", 1, true, true));
    destroy(&f);
    return true;
}

static bool failures(void)
{
    /* Modes 6 to 11 repeat 0 to 5 with the stream on the tree's failing allocator: the ledger then
     * shares the stream's blocks, and every failure still leaves both as they were. */
    for (size_t mode = 0; mode < 12; ++mode)
    {
        test_allocator_state state = {0};
        fixture f;
        CHECK(create_on(&f, "aaa\n\nbbbbbbbbbbbb\n\nccc", 22, test_allocator_make(&state),
                        mode >= 6));
        const bool deletion = mode % 6 >= 3;
        const litryn_source_edit e = {10, deletion ? 1u : 0u, deletion ? NULL : "X",
                                      deletion ? 0u : 1u};
        const litryn_text_change c = {10, e.delete_length, e.insert_length};
        const litryn_text_transition t = {1, 2, 22, deletion ? 21u : 23u, &c, 1};
        CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
        size_t failures_count = 0;
        bool success = false;
        for (size_t nth = 1; nth < 256; ++nth)
        {
            if (mode % 3 == 0)
            {
                state.fail_on_attempt = state.attempts + nth;
            }
            else if (mode % 3 == 1)
            {
                f.tree->test_neutral_retain_failure = nth;
            }
            else
                f.tree->test_ledger_retain_failure = nth;
            const litryn_syntax_tree before = *f.tree;
            const size_t live = state.live_count;
            litryn_syntax_evidence *out = NULL;
            const litryn_result result =
                litryn_syntax_tree_update_evidenced(f.tree, f.source, f.tokens, &t, &out);
            state.fail_on_attempt = 0;
            if (result == LITRYN_OK)
            {
                CHECK(out != NULL && f.tree->neutral_work.local);
                litryn_syntax_evidence_destroy(out);
                success = true;
                break;
            }
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY || result == LITRYN_ERROR_LIMIT);
            CHECK(out == NULL && memcmp(&before, f.tree, sizeof(before)) == 0);
            CHECK(test_syntax_equal(f.tree, f.conservative));
            CHECK(state.live_count == live && !state.metadata_error);
            ++failures_count;
        }
        CHECK(success && failures_count != 0);
        CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
        CHECK(oracle(&f));
        CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) != LITRYN_OK);
        destroy(&f);
        CHECK(state.live_count == 0 && !state.metadata_error);
        CHECK(state.allocations == state.deallocations);
    }
    return true;
}

static bool proof_failures(bool deletion, bool terminal_fault)
{
    test_allocator_state state = {0};
    fixture f;
    CHECK(create(&f, "abcdef", 6, test_allocator_make(&state)));
    /* Same-revision canonical replacement is atomic, including fresh proof. */
    size_t failures_count = 0;
    for (size_t nth = 1; nth < 256; ++nth)
    {
        const litryn_syntax_tree before = *f.tree;
        const size_t live = state.live_count;
        state.fail_on_attempt = state.attempts + nth;
        const litryn_result status = litryn_syntax_tree_parse(f.tree, f.source, f.tokens, 1);
        state.fail_on_attempt = 0;
        if (status == LITRYN_OK)
            break;
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&before, f.tree, sizeof(before)) == 0 && live == state.live_count);
        ++failures_count;
    }
    CHECK(failures_count != 0);
    /* Rebuild unique test-owned records with an inconsistent proof, without
     * modifying shared payload memory. Its structural check must reject it. */
    litryn_syntax_tree scratch = {0};
    CHECK(litryn_syntax_storage_init(&scratch, f.tree->allocator) == LITRYN_OK);
    litryn_blocks replacement = scratch.records;
    for (size_t i = 0; i < f.tree->records.count; ++i)
    {
        litryn_syntax_record r = *litryn_syntax_record_at(f.tree, i);
        if (r.type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
        {
            CHECK(r.as.checkpoint.neutral_raw);
            if (terminal_fault)
            {
                r.as.checkpoint.neutral_ending = 3;
            }
            else
            {
                r.as.checkpoint.line_start = false;
            }
        }
        CHECK(litryn_blocks_append(&replacement, &r) == LITRYN_OK);
    }
    CHECK(litryn_blocks_finish(&replacement) == LITRYN_OK);
    scratch.records = (litryn_blocks){0};
    litryn_syntax_storage_destroy(&scratch);
    litryn_blocks original = f.tree->records;
    f.tree->records = replacement;
    const litryn_source_edit e = {3, deletion ? 1u : 0u, deletion ? NULL : "X", deletion ? 0u : 1u};
    const litryn_text_change c = {3, e.delete_length, e.insert_length};
    const litryn_text_transition t = {1, 2, 6, deletion ? 5u : 7u, &c, 1};
    CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    const litryn_syntax_tree before = *f.tree;
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memcmp(&before, f.tree, sizeof(before)) == 0);
    litryn_blocks_destroy(&f.tree->records);
    f.tree->records = original;
    litryn_text_change wrong_change = {2, e.delete_length, e.insert_length};
    litryn_text_transition wrong = t;
    wrong.changes = &wrong_change;
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &wrong) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.tree, f.source, f.tokens, &t, &evidence) ==
          LITRYN_OK);
    CHECK(f.tree->neutral_work.local);
    CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(oracle(&f));
    CHECK(litryn_syntax_tree_parse(f.tree, f.source, f.tokens, 2) == LITRYN_OK);
    CHECK(litryn_syntax_evidence_validate(evidence, f.tree, &t) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_syntax_evidence_destroy(evidence);
    destroy(&f);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool fragmented_batch(void)
{
    fixture f;
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    const litryn_source_edit edits[] = {{1, 0, "a", 1}, {4, 0, "b", 1}};
    const litryn_text_change changes[] = {{1, 0, 1}, {4, 0, 1}};
    const litryn_text_transition t = {1, 2, 6, 8, changes, 2};
    CHECK(litryn_source_apply(f.source, 1, edits, 2) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(!f.tree->neutral_work.local);
    CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(oracle(&f));
    /* Normal canonical construction from fragmented source, then first local
     * insertion. Neither the certificate nor update depends on piece identity. */
    CHECK(litryn_syntax_tree_parse(f.tree, f.source, f.tokens, 2) == LITRYN_OK);
    CHECK(edit(&f, 3, 0, "X", 1, true, true));
    CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
    CHECK(oracle(&f));
    CHECK(edit(&f, 3, 0, "Y", 1, true, true));
    destroy(&f);
    return true;
}

static bool history(void)
{
    test_allocator_state state = {0};
    fixture f;
    unsigned char input[16384];
    memset(input, 'a', sizeof(input));
    CHECK(create(&f, input, sizeof(input), test_allocator_make(&state)));
    size_t maximum = 0;
    for (size_t i = 0; i < 1000; ++i)
    {
        const size_t length = litryn_source_length(f.source);
        CHECK(edit(&f, i % 2 == 0 ? length / 2 : 1 + (i * 7919) % (length - 1), 0, "abc", 3, true,
                   i % 100 == 0));
        CHECK(f.tree->records.count == 4);
        if (state.live_count > maximum)
            maximum = state.live_count;
    }
    CHECK(maximum < 64);
    CHECK(oracle(&f));
    destroy(&f);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

/* Simulate the unsound assumption that an arbitrary RAW leaf can be preserved
 * by metadata-only insertion: same-length plain and formatting interpretations
 * must differ. The deliberate failed equality exits normally with status 1. */
static bool negative_control(void)
{
    fixture plain;
    fixture formatted;
    CHECK(create(&plain, "aabaa", 5, litryn_allocator_system()));
    CHECK(create(&formatted, "a*baa", 5, litryn_allocator_system()));
    const bool equal = test_syntax_equal(plain.tree, formatted.tree);
    destroy(&plain);
    destroy(&formatted);
    CHECK(equal);
    return true;
}

#include "neutral_bom.h"
#include "neutral_deletion_contract.h"
#include "neutral_deletion_witness.h"

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--deletion-contract") == 0)
    {
        return deletion_contract() && deletion_associations() && deletion_history() ? EXIT_SUCCESS
                                                                                    : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--bom") == 0)
    {
        return bom_regressions() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--deletion-witness") == 0)
    {
        return deletion_witnesses() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
        return negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    return deletion_contract() && deletion_associations() && deletion_history() &&
                   deletion_witnesses() && bom_regressions() && positives() && fallbacks() &&
                   failures() && proof_failures(false, false) && proof_failures(true, false) &&
                   proof_failures(true, true) && fragmented_batch() && history()
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
