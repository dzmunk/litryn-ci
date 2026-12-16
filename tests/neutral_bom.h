#include "authored_check.h"
#ifndef LITRYN_NEUTRAL_BOM_H
#define LITRYN_NEUTRAL_BOM_H
#include "authored_update.h"

/* Exact bytes: these are parser tests, never passed through a text decoder. */
static bool bom_regressions(void)
{
    const unsigned char insertion[] = {0xef, 0xbf, 'x'};
    const unsigned char deletion[] = {0xef, 'a', 0xbb, 0xbf, 'x'};
    const unsigned char bb = 0xbb;
    for (size_t mode = 0; mode < 12; ++mode)
    {
        fixture f;
        const bool remove = mode % 2 != 0;
        const bool empty = mode % 4 >= 2;
        const size_t length = (remove ? sizeof(deletion) : sizeof(insertion)) - (empty ? 1u : 0u);
        CHECK(create(&f, remove ? deletion : insertion, length, litryn_allocator_system()));
        if (mode >= 4)
        {
            litryn_source_destroy(f.source);
            CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &f.source) == LITRYN_OK);
            const unsigned char *input = remove ? deletion : insertion;
            for (size_t i = length; i != 0; --i)
            {
                const litryn_source_edit piece = {0, 0, input + i - 1, 1};
                CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &piece, 1) ==
                      LITRYN_OK);
            }
            if (mode >= 8)
            {
                CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                      LITRYN_OK);
            }
            CHECK(litryn_token_stream_lex(f.tokens, f.source, litryn_source_revision(f.source)) ==
                  LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(f.tree, f.source, f.tokens,
                                           litryn_source_revision(f.source)) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(f.conservative, f.source, f.tokens,
                                           litryn_source_revision(f.source)) == LITRYN_OK);
        }
        const litryn_u64 revision = litryn_source_revision(f.source);
        const litryn_source_edit e = {1, remove ? 1u : 0u, remove ? NULL : &bb, remove ? 0u : 1u};
        const litryn_text_change c = {1, e.delete_length, e.insert_length};
        const litryn_text_transition t = {revision, revision + 1, length, empty ? 3u : 4u, &c, 1};
        CHECK(litryn_source_apply(f.source, revision, &e, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) == LITRYN_OK);
        CHECK(!f.tree->neutral_work.local);
        if (!remove)
        {
            CHECK(f.tree->neutral_work.reason == LITRYN_SYNTAX_NEUTRAL_PREFIX);
        }
        /* Hand oracle must catch omitted prefix classification before differential checks. */
        CHECK(test_syntax_record(f.tree, 1).info.kind == LITRYN_SYNTAX_TRIVIA);
        CHECK(test_syntax_record(f.tree, 1).info.start == 0 &&
              test_syntax_record(f.tree, 1).info.length == 3);
        CHECK(litryn_syntax_tree_node_count(f.tree) == (empty ? 2u : 4u));
        if (!empty)
        {
            CHECK(test_syntax_record(f.tree, 2).info.kind == LITRYN_SYNTAX_PARAGRAPH &&
                  test_syntax_record(f.tree, 2).info.start == 3);
            CHECK(test_syntax_record(f.tree, 3).info.kind == LITRYN_SYNTAX_RAW_CONTENT &&
                  test_syntax_record(f.tree, 3).info.start == 3 &&
                  test_syntax_record(f.tree, 3).info.length == 1);
        }
        const unsigned char expected[] = {0xef, 0xbb, 0xbf, 'x'};
        CHECK(test_syntax_check(f.tree, f.source, f.tokens, expected, t.new_length));
        CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
        CHECK(oracle(&f));
        litryn_authored_result *actual = NULL;
        litryn_authored_result *full = NULL;
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.tree,
                                         (litryn_source_id){11}, &actual) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.conservative,
                                         (litryn_source_id){11}, &full) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_result_equal(actual, full, &equal) == LITRYN_OK && equal);
        litryn_authored_result_destroy(actual);
        litryn_authored_result_destroy(full);
        destroy(&f);
    }
    /* Existing preamble, non-root BOM-like bytes, partial/near prefixes, and
     * short input stay ordinary eligible insertions. */
    const unsigned char inputs[][7] = {
        {0xef, 0xbb, 0xbf, 'a', 'b', 'c'},
        {'a', 0xef, 0xbf, 'x'},
        {0xef, 'x'},
        {0xee, 0xbf, 'x'},
        {'a', 'x'},
    };
    const size_t lengths[] = {6, 4, 2, 3, 2};
    const size_t starts[] = {4, 2, 1, 1, 1};
    for (size_t i = 0; i < 5; ++i)
    {
        fixture f;
        CHECK(create(&f, inputs[i], lengths[i], litryn_allocator_system()));
        CHECK(edit(&f, starts[i], 0, &bb, 1, true, true));
        CHECK(f.tree->neutral_work.boundary_bytes <= 6);
        destroy(&f);
    }
    return true;
}
#endif
