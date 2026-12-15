#include "authored_check.h"
#ifndef LITRYN_NEUTRAL_DELETION_WITNESS_H
#define LITRYN_NEUTRAL_DELETION_WITNESS_H

#include "authored_update.h"
#include "neutral_deletion_facts.h"
#include "source_internal.h"

/* All complete-store/source comparisons and old proof enumeration here are cold
 * test oracles, not a suggested hot validation implementation. */
static bool deletion_witness_row(const char *name, const void *input, size_t length,
                                 const litryn_source_edit *edits, size_t count, bool eligible,
                                 bool fragmented, bool compact)
{
    fixture f;
    CHECK(create(&f, input, length, litryn_allocator_system()));
    if (fragmented)
    {
        litryn_source_destroy(f.source);
        CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &f.source) == LITRYN_OK);
        for (size_t i = 0; i < length; ++i)
        {
            const litryn_source_edit part = {0, 0, (const unsigned char *)input + length - i - 1,
                                             1};
            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &part, 1) ==
                  LITRYN_OK);
        }
        CHECK(litryn_source_tree_piece_count(f.source) == length);
        const litryn_u64 r = litryn_source_revision(f.source);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, r) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.tree, f.source, f.tokens, r) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.conservative, f.source, f.tokens, r) == LITRYN_OK);
    }
    const litryn_u64 revision = litryn_source_revision(f.source);
    if (compact)
    {
        CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
    }
    const neutral_deletion_facts old = observe_neutral(f.tree, edits[0].start);
    litryn_authored_result *before = NULL;
    litryn_authored_result *after = NULL;
    litryn_authored_result *full = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_sidecar *next = NULL;
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.tree,
                                            (litryn_source_id){11022}, &before, &sidecar,
                                            NULL) == LITRYN_OK);
    litryn_text_change changes[2];
    CHECK(count != 0 && count <= 2);
    size_t new_length = length;
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(edits[i].start <= length && edits[i].delete_length <= length - edits[i].start);
        CHECK(edits[i].delete_length <= new_length);
        new_length -= edits[i].delete_length;
        CHECK(edits[i].insert_length <= SIZE_MAX - new_length);
        new_length += edits[i].insert_length;
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    const litryn_text_transition t = {revision, revision + 1, length, new_length, changes, count};
    CHECK(litryn_text_transition_validate(&t) == LITRYN_OK);
    CHECK(litryn_source_apply(f.source, revision, edits, count) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.tree, f.source, f.tokens, &t, &evidence) ==
          LITRYN_OK);
    CHECK(f.tree->neutral_work.local == eligible);
    if (eligible)
    {
        CHECK(f.tree->neutral_work.inserted_bytes == 0 &&
              f.tree->neutral_work.boundary_bytes >= 4 &&
              f.tree->neutral_work.boundary_bytes <= 8 && f.tree->neutral_work.proof_records <= 9);
    }
    CHECK(litryn_syntax_evidence_validate(evidence, f.tree, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.conservative, f.source, f.tokens, &t) == LITRYN_OK);
    CHECK(oracle(&f));
    if (strcmp(name, "creates_bom") == 0)
    {
        /* Independent expected interpretation: three BOM bytes, then one raw x. */
        CHECK(litryn_syntax_tree_node_count(f.tree) == 4);
        CHECK(test_syntax_record(f.tree, 1).info.kind == LITRYN_SYNTAX_TRIVIA &&
              test_syntax_record(f.tree, 1).info.length == 3);
        CHECK(test_syntax_record(f.tree, 3).info.kind == LITRYN_SYNTAX_RAW_CONTENT &&
              test_syntax_record(f.tree, 3).info.start == 3 &&
              test_syntax_record(f.tree, 3).info.length == 1);
    }
    if (strcmp(name, "ascii") == 0 || strcmp(name, "short_anchors") == 0)
    {
        const char *expected = strcmp(name, "ascii") == 0 ? "abef" : "af";
        unsigned char actual[4];
        CHECK(new_length == strlen(expected));
        CHECK(litryn_source_copy(f.source, t.new_revision, 0, new_length, actual) == LITRYN_OK &&
              memcmp(actual, expected, new_length) == 0);
    }
    litryn_authored_update_measurement update;
    CHECK(litryn_authored_update(before, sidecar, f.source, f.tree, (litryn_source_id){11022}, &t,
                                 evidence, &after, &next, &update) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.tree,
                                     (litryn_source_id){11022}, &full) == LITRYN_OK);
    bool equal = false;
    CHECK(litryn_authored_result_equal(after, full, &equal) == LITRYN_OK && equal);
    const neutral_deletion_facts now = observe_neutral(f.tree, old.raw_start);
    if (eligible)
    {
        CHECK(now.proof && now.raw_start == old.raw_start && now.ending == old.ending &&
              now.raw_length == old.raw_length - changes[0].old_length);
        CHECK(!evidence->full_fallback && evidence->region_count == 1);
        CHECK(update.reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        size_t seam;
        size_t last;
        CHECK(litryn_text_transition_map_old(&t, changes[0].old_start + changes[0].old_length, 1,
                                             &seam) == LITRYN_OK &&
              seam == changes[0].old_start);
        CHECK(litryn_text_transition_map_old(&t, old.raw_start + old.raw_length - 1, 1, &last) ==
                  LITRYN_OK &&
              last + 1 == now.raw_start + now.raw_length);
    }
    printf("{\"case\":\"%s\",\"old_bytes\":%zu,\"new_bytes\":%zu,\"changes\":[", name, length,
           new_length);
    for (size_t i = 0; i < count; ++i)
    {
        printf("%s[%zu,%zu,%zu]", i == 0 ? "" : ",", changes[i].old_start, changes[i].old_length,
               changes[i].new_length);
    }
    printf("],\"old_raw\":[%zu,%zu],\"old_proof\":%s,\"ending\":%u,\"neutral_local\":%s,"
           "\"current_refusal\":%d,\"parser_region\":%zu,\"parser_records\":%zu,"
           "\"parser_full\":%s,\"regions\":%zu,\"authored_reason\":%d,"
           "\"new_raw\":[%zu,%zu],\"new_proof\":%s,\"lexical_bytes\":%zu,"
           "\"lexical_records\":%zu,\"fragmented\":%s,\"compacted\":%s}\n",
           old.raw_start, old.raw_length, old.proof ? "true" : "false", old.ending,
           eligible ? "true" : "false", (int)f.tree->neutral_work.reason, f.tree->stats.bytes,
           f.tree->stats.records, evidence->full_fallback ? "true" : "false",
           evidence->region_count, (int)update.reason, now.raw_start, now.raw_length,
           now.proof ? "true" : "false", f.tokens->stats.bytes, f.tokens->stats.records,
           fragmented ? "true" : "false", compact ? "true" : "false");
    litryn_authored_result_destroy(full);
    litryn_authored_result_destroy(after);
    litryn_authored_sidecar_destroy(next);
    litryn_authored_result_destroy(before);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_syntax_evidence_destroy(evidence);
    destroy(&f);
    return true;
}

static bool deletion_witnesses(void)
{
    static const struct
    {
        const char *name, *text;
        size_t length, start, removed;
        bool eligible;
    } cases[] = {
        {"ascii", "abcdef", 6, 2, 2, true},
        {"short_anchors", "abcdef", 6, 1, 4, true},
        {"utf8_scalar", "aéλ€😀z", 13, 3, 2, true},
        {"utf8_split", "aéλ€😀z", 13, 2, 1, true},
        {"nul_high", "a\0\xffz", 4, 1, 2, true},
        {"horizontal", "a \t b", 5, 1, 3, true},
        {"retained_horizontal", "a \t b", 5, 2, 1, true},
        {"lf", "abcdef\n", 7, 2, 2, true},
        {"cr", "abcdef\r", 7, 2, 2, true},
        {"crlf", "abcdef\r\n", 8, 2, 2, true},
        {"bom",
         "\xef\xbb\xbf"
         "abcdef",
         9, 5, 2, true},
        {"creates_bom",
         "\xef"
         "a\xbb\xbf"
         "x",
         5, 1, 1, false},
        {"first", "abcdef\n\nnext", 12, 2, 2, true},
        {"middle", "before\n\nabcdef\n\nafter", 21, 10, 2, true},
        {"last", "before\n\nabcdef", 14, 10, 2, true},
        {"rich_neighbors", "\\format{rich}\n\nabcdef\n\n\\lua{return 1}", 37, 16, 2, true},
        {"start", "abcdef", 6, 0, 1, false},
        {"end", "abcdef", 6, 5, 1, false},
        {"whole", "abcdef", 6, 0, 6, false},
        {"terminator", "abc\r\n", 5, 3, 1, false},
        {"indent", "  abcdef", 8, 4, 1, false},
        {"generic_body", "\\paragraph{abcdef}", 18, 13, 1, false},
        {"content", "{abcdef}", 8, 3, 1, false},
        {"formatted", "a\\strong{bc}d", 13, 10, 1, false},
        {"raw", "a`bc`d", 6, 3, 1, false},
        {"math", "a $ bc $ d", 10, 5, 1, false},
        {"lua", "a\\lua{return 1}d", 16, 13, 1, false},
        {"construct", "a\\format{bc}d", 13, 9, 1, false},
        {"punctuation_raw", "a,bcd", 5, 3, 1, false},
        {"soft_newline", "abc\ndef", 7, 1, 1, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const litryn_source_edit edit = {cases[i].start, cases[i].removed, NULL, 0};
        CHECK(deletion_witness_row(cases[i].name, cases[i].text, cases[i].length, &edit, 1,
                                   cases[i].eligible, i % 2 == 0, i % 3 == 0));
    }
    const litryn_source_edit multiple[] = {{1, 1, NULL, 0}, {4, 1, NULL, 0}};
    CHECK(deletion_witness_row("multiple", "abcdef", 6, multiple, 2, false, true, true));
    const litryn_source_edit shield = {1, 3, "\\*\\*", 4};
    CHECK(deletion_witness_row("shielding", "a*x*b", 5, &shield, 1, false, false, false));
    unsigned char *large = malloc(131072);
    CHECK(large != NULL);
    memset(large, 'a', 131072);
    const litryn_source_edit removal = {1, 131070, NULL, 0};
    const bool valid =
        deletion_witness_row("large_removal", large, 131072, &removal, 1, true, false, true);
    free(large);
    CHECK(valid);
    return true;
}
#endif
