#ifndef LITRYN_NEUTRAL_DELETION_CONTRACT_H
#define LITRYN_NEUTRAL_DELETION_CONTRACT_H

/* Failure atomicity deliberately compares the saved bytes, including padding. */
static bool syntax_unchanged(const unsigned char *before, const litryn_syntax_tree *tree)
{
    const unsigned char *current = (const unsigned char *)tree;
    for (size_t i = 0; i < sizeof(*tree); ++i)
    {
        if (before[i] != current[i])
        {
            return false;
        }
    }
    return true;
}

static bool deletion_contract(void)
{
    /* Hand admission/refusal cases also serve the isolated source mutants. */
    fixture f;
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    CHECK(edit(&f, 2, 2, NULL, 0, true, true));
    CHECK(f.tree->neutral_work.boundary_bytes == 4 && f.tree->neutral_work.inserted_bytes == 0);
    CHECK(edit(&f, 0, 1, NULL, 0, false, true));
    CHECK(edit(&f, 2, 1, NULL, 0, false, true));
    destroy(&f);
    CHECK(create(&f, "ab,cd", 5, litryn_allocator_system()));
    CHECK(edit(&f, 1, 1, NULL, 0, false, true));
    destroy(&f);
    CHECK(create(&f, "abc\r\n", 5, litryn_allocator_system()));
    CHECK(edit(&f, 3, 1, NULL, 0, false, true));
    destroy(&f);

    /* Consecutive plain updates must not carry proof over an unproved payload. */
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    CHECK(edit(&f, 3, 0, ",", 1, false, true));
    CHECK(edit(&f, 1, 1, NULL, 0, false, true));
    CHECK(edit(&f, 2, 1, NULL, 0, false, true));
    CHECK(edit(&f, 1, 1, NULL, 0, true, true));
    destroy(&f);

    const unsigned char near_bom[] = {0xef, 'a', 0xbb, 'x', 'z', '\r', '\n'};
    CHECK(create(&f, near_bom, sizeof(near_bom), litryn_allocator_system()));
    CHECK(edit(&f, 1, 1, NULL, 0, true, true));
    CHECK(f.tree->neutral_work.boundary_bytes == 8);
    destroy(&f);

    /* A first deletion across every physical split of this byte sequence. */
    static const unsigned char input[] = {'a', 0xc3, 0xa9, 0, 0xff, 'z', '\r', '\n'};
    for (size_t split = 1; split < sizeof(input); ++split)
    {
        CHECK(create(&f, input + split, sizeof(input) - split, litryn_allocator_system()));
        const litryn_source_edit prepend = {0, 0, input, split};
        CHECK(litryn_source_apply(f.source, 1, &prepend, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.tree, f.source, f.tokens, 2) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.conservative, f.source, f.tokens, 2) == LITRYN_OK);
        CHECK(edit(&f, 1, 4, NULL, 0, true, true));
        CHECK(f.tree->neutral_work.boundary_bytes == 6);
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        CHECK(oracle(&f));
        /* Donor lexer and source die before the independent ledger. */
        litryn_token_stream_destroy(f.tokens);
        f.tokens = NULL;
        litryn_source_destroy(f.source);
        f.source = NULL;
        CHECK(test_syntax_equal(f.tree, f.conservative));
        destroy(&f);
    }
    return true;
}

static bool deletion_associations(void)
{
    fixture f;
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    const litryn_source_edit e = {2, 2, NULL, 0};
    const litryn_text_change c = {2, 2, 0};
    const litryn_text_transition t = {1, 2, 6, 4, &c, 1};
    CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK);
    unsigned char before_tokens[sizeof(*f.tree)];
    memcpy(before_tokens, f.tree, sizeof(before_tokens));
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(syntax_unchanged(before_tokens, f.tree));
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    const litryn_u64 publication = f.tree->publication;
    for (size_t fault = 0; fault < 4; ++fault)
    {
        if (fault == 0)
        {
            f.tree->publication = UINT64_MAX;
        }
        else if (fault == 1)
        {
            ++f.tokens->latest_update->new_publication;
        }
        else if (fault == 2)
        {
            ++f.tokens->latest_update->transition.new_length;
        }
        else
        {
            f.tokens->latest_update->stream_identity = NULL;
        }
        unsigned char before[sizeof(*f.tree)];
        memcpy(before, f.tree, sizeof(before));
        litryn_syntax_evidence *out = (litryn_syntax_evidence *)(uintptr_t)1;
        const litryn_result result =
            litryn_syntax_tree_update_evidenced(f.tree, f.source, f.tokens, &t, &out);
        CHECK(result == (fault == 0 ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(out == (litryn_syntax_evidence *)(uintptr_t)1 && syntax_unchanged(before, f.tree));
        f.tree->publication = publication;
        if (fault == 1)
        {
            --f.tokens->latest_update->new_publication;
        }
        else if (fault == 2)
        {
            --f.tokens->latest_update->transition.new_length;
        }
        else if (fault == 3)
        {
            f.tokens->latest_update->stream_identity = f.tokens;
        }
    }
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(oracle(&f));
    destroy(&f);
    /* Independent full lexing has no compatible incremental descriptor: miss,
     * not an operational failure, even though the old raw proof is available. */
    CHECK(create(&f, "abcdef", 6, litryn_allocator_system()));
    CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.tree, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(!f.tree->neutral_work.local &&
          f.tree->neutral_work.reason == LITRYN_SYNTAX_NEUTRAL_LEDGER);
    CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(oracle(&f));
    destroy(&f);
    return true;
}

static bool deletion_history(void)
{
    test_allocator_state state = {0};
    fixture f;
    unsigned char bytes[256];
    for (size_t i = 0; i < sizeof(bytes); i += 8)
    {
        memcpy(bytes + i, "abcdef\n\n", 8);
    }
    CHECK(create(&f, bytes, sizeof(bytes), test_allocator_make(&state)));
    const size_t initial_records = f.tree->records.count;
    size_t maximum = 0;
    for (size_t i = 0; i < 1000; ++i)
    {
        const size_t owner = (i / 4) % 2 == 0 ? 15 : ((i / 4) * 17) % 32;
        const size_t position = owner * 8 + 2;
        const size_t step = i % 4;
        CHECK(edit(&f, position, step % 2,
                   step == 0   ? "x"
                   : step == 2 ? ","
                               : NULL,
                   step % 2 == 0 ? 1u : 0u, step < 2, i % 25 == 0));
        if (i % 37 == 0)
        {
            CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
            CHECK(oracle(&f));
        }
        CHECK(f.tree->records.count == initial_records);
        if (state.live_count > maximum)
        {
            maximum = state.live_count;
        }
    }
    CHECK(maximum < 256);
    fprintf(stderr, "mixed history: 1000 updates, %zu current records, %zu peak live allocations\n",
            initial_records, maximum);
    CHECK(test_syntax_check(f.tree, f.source, f.tokens, bytes, sizeof(bytes)));
    CHECK(oracle(&f));
    destroy(&f);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}
#endif
