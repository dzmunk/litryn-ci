#include "litryn/change.h"
#include "test.h"
#include "test_syntax_check.h"
#include "token_store.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static litryn_u32 next_random(litryn_u32 *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static bool same_tokens(const litryn_token_stream *a, const litryn_token_stream *b)
{
    CHECK(a->source_revision == b->source_revision && a->source_length == b->source_length);
    CHECK(litryn_token_stream_count(a) == litryn_token_stream_count(b));
    for (size_t i = 0; i < litryn_token_stream_count(a); ++i)
    {
        litryn_token x;
        litryn_token y;
        CHECK(litryn_token_stream_get(a, i, &x) == LITRYN_OK &&
              litryn_token_stream_get(b, i, &y) == LITRYN_OK);
        CHECK(x.kind == y.kind && x.start == y.start && x.length == y.length &&
              x.punctuation == y.punctuation);
    }
    return true;
}

/* Where a later update begins or ends an island, a whole parse of the text would stand as this
 * tree says it does. */
static bool same_restart_points(const litryn_syntax_tree *a, const litryn_syntax_tree *b)
{
    CHECK(a->records.count == b->records.count);
    for (size_t i = 0; i < a->records.count; ++i)
    {
        const litryn_syntax_record *x = litryn_syntax_record_at(a, i);
        const litryn_syntax_record *y = litryn_syntax_record_at(b, i);
        CHECK(x->type == y->type);
        if (x->type == LITRYN_SYNTAX_RECORD_NODE)
        {
            CHECK(x->as.node.kind != LITRYN_SYNTAX_CONTENT ||
                  (x->as.node.closing_indent == y->as.node.closing_indent &&
                   x->as.node.closing_wrong == y->as.node.closing_wrong));
        }
        else if (x->type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
        {
            const litryn_syntax_checkpoint c = x->as.checkpoint;
            const litryn_syntax_checkpoint d = y->as.checkpoint;
            CHECK(c.indentation == d.indentation && c.construct_indent == d.construct_indent &&
                  c.lookahead_dependency == d.lookahead_dependency &&
                  c.lookahead_reach == d.lookahead_reach);
            CHECK(c.closers[0] == d.closers[0] && c.closers[1] == d.closers[1] &&
                  c.depth == d.depth && c.frame_count == d.frame_count);
            CHECK(c.previous == d.previous && c.flow == d.flow && c.line_start == d.line_start &&
                  c.line_prefix == d.line_prefix && c.content_start == d.content_start);
            CHECK(c.root == d.root && c.code == d.code && c.row == d.row);
        }
    }
    return true;
}

typedef struct pipeline
{
    litryn_source *source;
    litryn_token_stream *full_tokens, *tokens;
    litryn_syntax_tree *full_tree, *tree;
} pipeline;

static bool initialize(pipeline *p, const void *bytes, size_t length, bool fragmented)
{
    const litryn_allocator a = litryn_allocator_system();
    *p = (pipeline){0};
    CHECK(litryn_source_create(a, fragmented ? NULL : bytes, fragmented ? 0 : length, &p->source) ==
          LITRYN_OK);
    if (fragmented)
    {
        const unsigned char *input = bytes;
        for (size_t i = length; i != 0; --i)
        {
            const litryn_source_edit e = {0, 0, input + i - 1, 1};
            CHECK(litryn_source_apply(p->source, litryn_source_revision(p->source), &e, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(a, &p->full_tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &p->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &p->full_tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &p->tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(p->tokens, p->source, litryn_source_revision(p->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(p->tree, p->source, p->tokens,
                                   litryn_source_revision(p->source)) == LITRYN_OK);
    return true;
}

static void destroy(pipeline *p)
{
    litryn_syntax_tree_destroy(p->tree);
    litryn_syntax_tree_destroy(p->full_tree);
    litryn_token_stream_destroy(p->tokens);
    litryn_token_stream_destroy(p->full_tokens);
    litryn_source_destroy(p->source);
}

static bool update_changes(pipeline *p, const litryn_source_edit *edits, size_t count,
                           litryn_text_change *changes);

static bool update(pipeline *p, const litryn_source_edit *edits, size_t count)
{
    void *changes = NULL;
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(count != 0 && count <= SIZE_MAX / sizeof(litryn_text_change));
    CHECK(litryn_allocate(allocator, count * sizeof(litryn_text_change),
                          _Alignof(litryn_text_change), &changes) == LITRYN_OK);
    const bool done = update_changes(p, edits, count, changes);
    litryn_deallocate(allocator, changes, count * sizeof(litryn_text_change),
                      _Alignof(litryn_text_change));
    return done;
}

static bool update_changes(pipeline *p, const litryn_source_edit *edits, size_t count,
                           litryn_text_change *changes)
{
    void *bytes = NULL;
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_text_transition t = {
        litryn_source_revision(p->source), 0, litryn_source_length(p->source), 0, changes, count};
    for (size_t i = 0; i < count; ++i)
    {
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    CHECK(litryn_source_apply(p->source, t.old_revision, edits, count) == LITRYN_OK);
    t.new_revision = litryn_source_revision(p->source);
    t.new_length = litryn_source_length(p->source);
    if (t.new_revision == t.old_revision)
    {
        return true;
    }
    CHECK(litryn_token_stream_lex(p->full_tokens, p->source, t.new_revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(p->full_tree, p->source, p->full_tokens, t.new_revision) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_update(p->tokens, p->source, &t) == LITRYN_OK);
    if (!same_tokens(p->full_tokens, p->tokens))
    {
        if (p->tokens->latest_update != NULL)
        {
            fprintf(stderr, "lexical regions %zu\n", p->tokens->latest_update->region_count);
            for (size_t i = 0; i < p->tokens->latest_update->region_count; ++i)
            {
                const litryn_lexical_region r =
                    litryn_lexical_update_regions_const(p->tokens->latest_update)[i];
                fprintf(stderr,
                        "region %zu changes %zu+%zu old tokens %zu..%zu bytes %zu+%zu "
                        "new tokens %zu..%zu bytes %zu+%zu\n",
                        i, r.change_first, r.change_count, r.old_first, r.old_end, r.old_start,
                        r.old_length, r.new_first, r.new_end, r.new_start, r.new_length);
            }
        }
        for (size_t i = 0; i < count; ++i)
        {
            fprintf(stderr, "edit %zu -%zu +%zu\n", edits[i].start, edits[i].delete_length,
                    edits[i].insert_length);
        }
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_token_stream *v = k == 0 ? p->full_tokens : p->tokens;
            fprintf(stderr, "%s\n", k == 0 ? "full" : "incremental");
            for (size_t i = 0; i < litryn_token_stream_count(v); ++i)
            {
                litryn_token token;
                CHECK(litryn_token_stream_get(v, i, &token) == LITRYN_OK);
                fprintf(stderr, "%zu %s %zu+%zu\n", i, litryn_token_kind_name(token.kind),
                        token.start, token.length);
            }
        }
        return false;
    }
    CHECK(litryn_syntax_tree_update(p->tree, p->source, p->tokens, &t) == LITRYN_OK);
    CHECK(test_syntax_equal(p->full_tree, p->tree));
    CHECK(same_restart_points(p->full_tree, p->tree));
    if (t.new_length != 0)
    {
        CHECK(litryn_allocate(allocator, t.new_length, 1, &bytes) == LITRYN_OK);
    }
    CHECK(litryn_source_copy(p->source, t.new_revision, 0, t.new_length, bytes) == LITRYN_OK);
    CHECK(test_syntax_check(p->tree, p->source, p->tokens, bytes, t.new_length));
    if (bytes != NULL)
    {
        litryn_deallocate(allocator, bytes, t.new_length, 1);
    }
    return true;
}

static bool transitions(void)
{
    const litryn_text_change changes[] = {{2, 2, 1}, {6, 0, 3}, {8, 1, 0}};
    litryn_text_transition t = {1, 2, 10, 11, changes, 3};
    size_t mapped = 999;
    CHECK(litryn_text_transition_validate(&t) == LITRYN_OK);
    CHECK(litryn_text_transition_map_old(&t, 4, 2, &mapped) == LITRYN_OK && mapped == 3);
    CHECK(litryn_text_transition_map_old(&t, 6, 2, &mapped) == LITRYN_OK && mapped == 8);
    CHECK(litryn_text_transition_map_old(&t, 9, 1, &mapped) == LITRYN_OK && mapped == 10);
    CHECK(litryn_text_transition_map_new(&t, 10, 1, &mapped) == LITRYN_OK && mapped == 9);
    mapped = 999;
    CHECK(litryn_text_transition_map_old(&t, 3, 1, &mapped) == LITRYN_ERROR_INVALID_ARGUMENT &&
          mapped == 999);
    CHECK(litryn_text_transition_map_old(&t, 6, 0, &mapped) == LITRYN_ERROR_INVALID_ARGUMENT &&
          mapped == 999);
    CHECK(litryn_text_transition_map_old(&t, 1, 7, &mapped) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_text_transition_map_new(&t, 6, 1, &mapped) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_text_transition_map_old(&t, SIZE_MAX, 1, &mapped) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_text_transition_map_new(&t, 0, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    t.new_revision = 3;
    CHECK(litryn_text_transition_validate(&t) == LITRYN_ERROR_REVISION_MISMATCH);
    t.old_revision = UINT64_MAX;
    t.new_revision = 0;
    CHECK(litryn_text_transition_validate(&t) == LITRYN_ERROR_REVISION_MISMATCH);
    t = (litryn_text_transition){1, 2, 10, 12, changes, 3};
    CHECK(litryn_text_transition_validate(&t) == LITRYN_ERROR_INVALID_ARGUMENT);
    t.count = SIZE_MAX;
    CHECK(litryn_text_transition_validate(&t) == LITRYN_ERROR_OVERFLOW);
    {
        const litryn_text_change huge = {1, 0, SIZE_MAX};
        t = (litryn_text_transition){1, 2, 1, SIZE_MAX, &huge, 1};
        CHECK(litryn_text_transition_validate(&t) == LITRYN_ERROR_OVERFLOW);
    }
    CHECK(litryn_text_transition_validate(NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

static bool focused(void)
{
    const char *cases[] = {
        "\\figure(width: 70%)\n\\later{x}\n",
        "\\figure(width: \\lua{return page.width / 2})\n\\later{x}\n",
        "\\thing(layout: (width: 70%, height: 10cm * 9 / 16,))\n\\later{x}\n",
        "\\lua{function half(x) return x / 2 end}\n\\later{x}\n",
        "\\warning(kind: notice){\\call(value: one)}\n\\later{x}\n",
        "\\figure(\n width: half(\n height: 2cm,\n)\n\\later{x}\n",
        "\\document\n\n\\figure(x: \"unterminated\n y: 2)\n\\later{x}\n}\n",
        "\\a   \\b\n\\later{x}\n",
        "\\identifier 01 :== -> == != <= >= ***\r\n",
        "a/b / --candidate\r\n-- [closed]\n \"q\\\"x\" tail\n\\later{x}\n",
        "--[[ unterminated\n@later[x]\n",
        "\"unterminated\r\n\\later{x}\n",
        "{\n\\a(x: \\lua{local x =\n x})\n\\later{x}\n}",
        "",
        "\xef\xbb\xbf\\x{x}",
        "  -- note\n--[[ multi\nline ]]\nhttps://example.com\n",
        "\\warning(kind: notice){\nParagraph\n\nParagraph \\call(value: one).\n}\n"};
    const char *insertions[] = {"x", " ", "\"", "/", "*", ":", "=",  "-",  ">",  "(",
                                ")", "[", "]",  "{", "}", ",", "\r", "\n", "\\", "\0"};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        const size_t length = strlen(cases[c]);
        for (size_t i = 0; i <= length; ++i)
        {
            pipeline p;
            const litryn_source_edit edit = {i, i < length ? 1u : 0u, insertions[i % 20], 1};
            CHECK(initialize(&p, cases[c], length, c % 3 == 0));
            if (!update(&p, &edit, 1))
            {
                fprintf(stderr, "focused case %zu offset %zu\n", c, i);
                return false;
            }
            /* Repair by full replacement through incremental paths too. */
            {
                const litryn_source_edit repair = {0, litryn_source_length(p.source), cases[c],
                                                   length};
                if (!update(&p, &repair, 1))
                {
                    fprintf(stderr, "repair case %zu offset %zu\n", c, i);
                    return false;
                }
            }
            destroy(&p);
        }
    }
    return true;
}

/* Comment status depends on the bytes since the line start, so edits before a
 * -- on its line, line-ending insertions/deletions and BOM edits must agree
 * with full reconstruction. */
static bool comment_prefix_edits(void)
{
    const char *cases[] = {"x --y\n\\later{x}\n",
                           "  --y\nx\n",
                           "a\n-- [b]\n --c\nd\n",
                           "Run tool --help\n-- note\nend",
                           "\xef\xbb\xbf--a\nb --c\r\n\t-- d\re",
                           "\\x(a: 1,\n -- n\n b: 2) --[[t\n]] e",
                           "a \\\n --b\nc \\\r-- d\n"};
    const char *insertions[] = {"x", " ", "\t", "\n", "\r", "-", "\\", ""};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        const size_t length = strlen(cases[c]);
        for (size_t i = 0; i <= length; ++i)
            for (size_t k = 0; k < sizeof(insertions) / sizeof(insertions[0]); ++k)
                for (size_t remove = 0; remove < 2; ++remove)
                {
                    if (remove && i == length)
                        continue;
                    pipeline p;
                    const litryn_source_edit edit = {i, remove, insertions[k],
                                                     strlen(insertions[k])};
                    if (!remove && edit.insert_length == 0)
                        continue;
                    CHECK(initialize(&p, cases[c], length, (c + i) % 2 == 0));
                    if (!update(&p, &edit, 1))
                    {
                        fprintf(stderr,
                                "comment prefix case %zu offset %zu insert %zu remove %zu\n", c, i,
                                k, remove);
                        return false;
                    }
                    destroy(&p);
                }
    }
    return true;
}

/* Literal groups are opaque and may own through EOF. Creating, closing,
 * re-leveling or detaching a group at every offset must agree with full
 * reconstruction, including groups reached through a header gap. */
static bool literal_group_edits(void)
{
    const char *cases[] = {"a \\x[[b }]] c\n\nd\n",
                           "\\x\n[=[\n-- e\n]] ]=]\nf {g}\n",
                           "\\strong[[h]]{i}\n\\y(t: [[j)]], k: 1)\n",
                           "\\x{\\y[[}]]} [l]] m\n\n\\z[[n\n",
                           "\\verbatim{\na {b}\n  c\n  }\nd\n",
                           "\\x{\\verbatim[=[\r\n\r\na]]\r\n\t]=] b}\n",
                           "a \\verb{b\n\n{c\n}} d\n\ne\n",
                           "\\x(y: [[\n\n]])\n\\equation{\n{\n}\n\n}\n"};
    const char *insertions[] = {"[", "]", "=", "\n", "{", "}", "x", ""};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        const size_t length = strlen(cases[c]);
        for (size_t i = 0; i <= length; ++i)
            for (size_t k = 0; k < sizeof(insertions) / sizeof(insertions[0]); ++k)
                for (size_t remove = 0; remove < 2; ++remove)
                {
                    if (remove && i == length)
                        continue;
                    pipeline p;
                    const litryn_source_edit edit = {i, remove, insertions[k],
                                                     strlen(insertions[k])};
                    if (!remove && edit.insert_length == 0)
                        continue;
                    CHECK(initialize(&p, cases[c], length, (c + i) % 2 == 0));
                    if (!update(&p, &edit, 1))
                    {
                        fprintf(stderr, "literal group case %zu offset %zu insert %zu remove %zu\n",
                                c, i, k, remove);
                        return false;
                    }
                    destroy(&p);
                }
    }
    return true;
}

/* A row's `|` separators (LANGUAGE §8) reparse as a full parse does: added, removed, escaped,
 * and the row's name changed so that its body is no longer a row's. */
static bool table_cell_edits(void)
{
    const char *cases[] = {"\\p{\\table{\n  \\row{a | b}\n  \\row{\\cell{c} | d}\n}}\n",
                           "\\p{x \\row{a\\|b} y\n\n\\row{|}}\n"};
    const char *insertions[] = {"|", "\\", "w", "{", "}", "\n", ""};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
    {
        const size_t length = strlen(cases[c]);
        for (size_t i = 0; i <= length; ++i)
            for (size_t k = 0; k < sizeof(insertions) / sizeof(insertions[0]); ++k)
                for (size_t remove = 0; remove < 2; ++remove)
                {
                    if ((remove && i == length) || (!remove && !insertions[k][0]))
                        continue;
                    pipeline p;
                    const litryn_source_edit edit = {i, remove, insertions[k],
                                                     strlen(insertions[k])};
                    CHECK(initialize(&p, cases[c], length, (c + i) % 2 == 0));
                    if (!update(&p, &edit, 1))
                    {
                        fprintf(stderr, "table case %zu offset %zu insert %zu remove %zu\n", c, i,
                                k, remove);
                        return false;
                    }
                    destroy(&p);
                }
    }
    return true;
}

static bool adjacent_changes(void)
{
    pipeline p;
    const char input[] = "abcdef \\x{x}\n";
    const litryn_source_edit edits[] = {{1, 2, "X", 1}, {3, 2, "YZ", 2}};
    CHECK(initialize(&p, input, sizeof(input) - 1, true));
    CHECK(update(&p, edits, 2));
    destroy(&p);
    return true;
}

static bool lexical_islands_and_metadata(void)
{
    enum
    {
        PARAGRAPHS = 512,
        WIDTH = 8
    };

    unsigned char bytes[PARAGRAPHS * WIDTH];
    pipeline p;
    for (size_t i = 0; i < PARAGRAPHS; ++i)
        memcpy(bytes + i * WIDTH, "Alpha.\n\n", WIDTH);
    CHECK(initialize(&p, bytes, sizeof(bytes), true));
    {
        const litryn_source_edit edits[] = {{1, 1, "X", 1},
                                            {(PARAGRAPHS - 2u) * WIDTH + 1u, 1, "Y", 1}};
        CHECK(update(&p, edits, 2));
        CHECK(p.tokens->latest_update != NULL && p.tokens->stats.lexical_regions == 2 &&
              p.tokens->stats.lexical_merges == 0 && p.tokens->stats.bytes < 32 &&
              p.tokens->stats.records < 16 && p.tokens->stats.change_entries < 24);
        CHECK(p.tree->stats.secondary_publication.payload_records_copied < 16);
        {
            const litryn_lexical_region *regions =
                litryn_lexical_update_regions_const(p.tokens->latest_update);
            CHECK(regions[0].change_first == 0 && regions[0].change_count == 1 &&
                  regions[1].change_first == 1 && regions[1].change_count == 1 &&
                  regions[0].old_end <= regions[1].old_first &&
                  regions[0].new_end <= regions[1].new_first);
        }
    }
    destroy(&p);

    CHECK(initialize(&p, "\\identifier(x)\n", 15, true));
    {
        const litryn_source_edit edits[] = {{3, 1, "X", 1}, {7, 1, "Y", 1}};
        CHECK(update(&p, edits, 2));
        CHECK(p.tokens->stats.lexical_regions == 1 && p.tokens->stats.lexical_merges >= 1 &&
              p.tokens->latest_update->region_count == 1);
    }
    destroy(&p);

    {
        unsigned char quoted[260];
        memset(quoted, 'a', sizeof(quoted));
        quoted[0] = '"';
        quoted[sizeof(quoted) - 3u] = '"';
        quoted[sizeof(quoted) - 2u] = '.';
        quoted[sizeof(quoted) - 1u] = '\n';
        CHECK(initialize(&p, quoted, sizeof(quoted), true));
        {
            const litryn_source_edit edits[] = {{20, 1, "b", 1}, {220, 1, "c", 1}};
            CHECK(update(&p, edits, 2));
            CHECK(p.tokens->stats.lexical_regions == 1 && p.tokens->stats.lexical_merges >= 1 &&
                  p.tokens->stats.bytes > 220);
        }
        destroy(&p);
    }
    {
        unsigned char plain[260];
        memset(plain, 'q', sizeof(plain));
        plain[sizeof(plain) - 1u] = '\n';
        CHECK(initialize(&p, plain, sizeof(plain), true));
        {
            const litryn_source_edit edits[] = {{0, 0, "\"", 1}, {sizeof(plain) - 1u, 0, "\"", 1}};
            CHECK(update(&p, edits, 2));
            CHECK(p.tokens->stats.lexical_regions == 1 && p.tokens->stats.lexical_merges >= 1 &&
                  p.tokens->stats.bytes > 250);
        }
        {
            const litryn_source_edit edits[] = {{0, 1, NULL, 0}, {sizeof(plain), 1, NULL, 0}};
            CHECK(update(&p, edits, 2));
            CHECK(p.tokens->stats.lexical_regions == 1 && p.tokens->stats.lexical_merges >= 1 &&
                  p.tokens->stats.bytes >= sizeof(plain));
        }
        destroy(&p);
    }
    return true;
}

static bool lexical_metadata_lifecycle(void)
{
    const char old_bytes[] = "Alpha.\n\nBeta.\n\nGamma.\n";
    const litryn_source_edit edits[] = {{1, 1, "X", 1}, {17, 1, "Y", 1}};
    const litryn_text_change changes[] = {{1, 1, 1}, {17, 1, 1}};
    const litryn_text_transition transition = {
        1, 2, sizeof(old_bytes) - 1u, sizeof(old_bytes) - 1u, changes, 2};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_token_stream *oracle_tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_syntax_tree *oracle_tree = NULL;
    litryn_syntax_tree before;
    CHECK(litryn_source_create(litryn_allocator_system(), old_bytes, sizeof(old_bytes) - 1u,
                               &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &oracle_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &oracle_tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_OK);
    CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
    CHECK(tokens->latest_update != NULL && tokens->latest_update->region_count == 2);
    CHECK(litryn_source_compact(source, 2) == LITRYN_OK);
    memcpy(&before, tree, sizeof(before));
    ++litryn_lexical_update_regions(tokens->latest_update)[1].new_end;
    CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memcmp(&before, tree, sizeof(before)) == 0);
    --litryn_lexical_update_regions(tokens->latest_update)[1].new_end;
    CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(oracle_tokens, source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(oracle_tree, source, oracle_tokens, 2) == LITRYN_OK);
    CHECK(test_syntax_equal(tree, oracle_tree));
    litryn_syntax_tree_destroy(tree);
    litryn_syntax_tree_destroy(oracle_tree);
    litryn_token_stream_destroy(tokens);
    litryn_token_stream_destroy(oracle_tokens);
    litryn_source_destroy(source);

    CHECK(litryn_source_create(litryn_allocator_system(), old_bytes, sizeof(old_bytes) - 1u,
                               &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_OK);
    CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK &&
          tokens->latest_update != NULL);
    CHECK(litryn_token_stream_lex(tokens, source, 2) == LITRYN_OK && tokens->latest_update == NULL);
    CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
    litryn_token_stream_destroy(tokens);
    CHECK(litryn_syntax_tree_ledger_count(tree) != 0);
    litryn_syntax_tree_destroy(tree);
    litryn_source_destroy(source);

    CHECK(litryn_source_create(litryn_allocator_system(), old_bytes, sizeof(old_bytes) - 1u,
                               &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_OK);
    {
        litryn_token_stream old_tokens = *tokens;
        tokens->test_retain_failure = 1;
        old_tokens.test_retain_failure = 1;
        CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_ERROR_LIMIT);
        CHECK(memcmp(&old_tokens, tokens, sizeof(old_tokens)) == 0);
        tokens->test_retain_failure = 0;
        CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
    }
    {
        size_t *const failures[] = {&tree->test_record_retain_failure,
                                    &tree->test_ledger_retain_failure};
        for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i)
        {
            *failures[i] = 1;
            const litryn_syntax_tree old_tree = *tree;
            CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) ==
                  LITRYN_ERROR_LIMIT);
            CHECK(memcmp(&old_tree, tree, sizeof(old_tree)) == 0);
            *failures[i] = 0;
        }
        CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
    }
    litryn_token_stream_destroy(tokens);
    CHECK(litryn_syntax_tree_ledger_count(tree) != 0);
    litryn_syntax_tree_destroy(tree);
    litryn_source_destroy(source);
    return true;
}

static bool replace_case(const char *before, const char *after)
{
    const size_t before_length = strlen(before);
    const size_t after_length = strlen(after);
    size_t prefix = 0;
    size_t suffix = 0;
    pipeline p;
    litryn_source_edit edit;
    while (prefix < before_length && prefix < after_length && before[prefix] == after[prefix])
    {
        ++prefix;
    }
    while (suffix < before_length - prefix && suffix < after_length - prefix &&
           before[before_length - suffix - 1u] == after[after_length - suffix - 1u])
    {
        ++suffix;
    }
    edit = (litryn_source_edit){prefix, before_length - prefix - suffix, after + prefix,
                                after_length - prefix - suffix};
    CHECK(initialize(&p, before, before_length, true));
    CHECK(update(&p, &edit, 1));
    destroy(&p);
    return true;
}

static bool block_transitions(void)
{
    static const char *pairs[][2] = {
        {"before \\format{a\nb} after", "before \\format{a\n\nb} after"},
        {"\\format{a\n\nb}", "before \\format{a\n\nb}"},
        {"\\format(font-size: 9pt){x}", "\\scope(font-size: 9pt){x}"},
        {"\\format{a}", "\\format{a}{b}"},
        {"\\format{a}\n\n{b}", "\\format{a}\n-- [note] \n{b}"},
        {"\\format(font-weight: 700){a}", "\\format(font-weight: 400){a}"},
        {"\\document\n\\paragraph{Body} ", "\\paragraph{\\paragraph{Body}}"},
        {"First.\nSecond.\n", "First.\n\nSecond.\n"},
        {"ordinary text\n", "= ordinary text\n"},
        {"-- note\nAfter\n", "/ note\nAfter\n"},
        {"\\figure(x: 1)\n", "\\figure(x: 1) trailing\n"},
        /* Text of the first line that becomes the source's byte order mark. */
        {"\xef"
         "abc",
         "\xef\xbb\xbf"
         "abc"},
        {"\\document\nBeforeAfter ", "\\document\nBefore\\paragraph{}After "}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        CHECK(replace_case(pairs[i][0], pairs[i][1]));
        CHECK(replace_case(pairs[i][1], pairs[i][0]));
    }
    return true;
}

static bool inline_transitions(void)
{
    static const char *pairs[][2] = {
        {"\\paragraph{before \\format{inside} after}",
         "\\paragraph{before\n\\format{inside}\nafter}"},
        {"\\paragraph{before \\format{inside} after}",
         "\\paragraph{before\r\n\\format{inside}\r\nafter}"},
        {"\\paragraph{before \\widget{inside} after}",
         "\\paragraph{before\r\\widget{inside}\rafter}"},
        {"\\paragraph{before\n\\format{inside}\nafter}",
         "\\document\nbefore\n\\format{inside}\nafter "},
        {"\\paragraph{before\n\\format{inside}\nafter}", "\\box{before\n\\format{inside}\nafter}"},
        {"\\strong", "\\strong{body}"},
        {"\\strong{body}", "\\strong(a: 1){body}"},
        {"\\strong{body}", "\\stronger{body}"},
        {"\\strong{body}", "\\vendor.strong{body}"},
        {"\\strong{before \\emph{kept}}", "\\strong{before \\emph{kept}"},
        {"\\strong{before \\paragraph{kept} after}", "\\strong{before \\paragraph{kept} after"},
        {"\\strong{before\n\\format{inside}\nafter}",
         "\\strong{before\n\\paragraph{inside}\nafter}"},
        {"$ * ` text", "\\emph{$ * ` text}"},
        {"plain text\n", "\\emph{plain text}\n"},
        {"plain text\n", "\\strong{plain text}\n"},
        {"plain text\n", "\\strong{plain text}\n"},
        {"\\emph{plain text}\n", "\\emph{plain text\n"},
        {"\\strong{outer inner outer}\n", "\\strong{outer \\emph{inner} outer}\n"},
        {"\\emph{plain text}\n", "\\strong{plain text}\n"},
        {"\\emph{plain text}\n", "\\strong{plain text}\n"},
        {"\\strong{plain text}\n", "\\strong{\\emph{plain text}}\n"},
        {"\\strong{plain text}\n", "\\strong{\\emph{plain text}\n"},
        {"\\strong{\\emph{plain text}}\n", "\\strong{plain text}\n"},
        {"\\strong{before after}", "\\strong{before \\paragraph{kept} after}"},
        {"*plain text*\n", "* plain text*\n"},
        {"a*plain text*\n", "a.*plain text*\n"},
        {"This is one\ncontinued here.\n", "This is \\emph{one\ncontinued} here.\n"},
        {"*plain text*\n", "\\*plain text*\n"},
        {"\\box{\nraw } text\n]\n", "\\box{\n`raw ] text`\n}\n"},
        {"\\box{\n$ x }\n", "\\box{\n$ x \\] y $\n}\n"}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        CHECK(replace_case(pairs[i][0], pairs[i][1]));
        CHECK(replace_case(pairs[i][1], pairs[i][0]));
    }
    {
        pipeline p;
        const char text[] = "\\box{\n\\emph{inside}\n}\nAfter\n";
        const litryn_source_edit edits[] = {{7, 2, "strong", 6}, {20, 1, "Z", 1}};
        CHECK(initialize(&p, text, sizeof(text) - 1u, true));
        CHECK(update(&p, edits, 2));
        destroy(&p);
    }
    return true;
}

/* The trials randomized() checks at the sanitizer size: with the other tests here they reach every
 * line and branch of src/ that all 40 do (docs/VALIDATION.md "Sanitizer sizes"). The others still
 * draw their edits, so each listed trial is the one the full size checks. */
static const size_t sanitizer_trials[] = {0, 2, 7, 10, 13, 14, 15, 21, 27, 33, 36};

static bool sanitizer_trial(size_t trial)
{
    for (size_t k = 0; k < sizeof(sanitizer_trials) / sizeof(*sanitizer_trials); ++k)
    {
        if (sanitizer_trials[k] == trial)
            return true;
    }
    return false;
}

static bool randomized(void)
{
    litryn_u32 random = UINT32_C(0x6d2b79f5);
    const unsigned char alphabet[] = "\\abc-name012 .,:=+-*/%<>!(){}{}\"\\\r\n\t\0\xff\x80";
    const char *seeds[] = {
        "\\document\n\n\\figure(width: 70%)\n\\x(x: \\lua{if n > 2 then return 1 else return 2 "
        "end})\n\\call(value: one) ",
        "\\warning(kind: notice){\n\\box(width: \\lua{return "
        "params.width}){\\call(value: one)}\n}\n\\later{x}",
        "\\x(\n width: half(\n height: 2,\n text: \"unterminated\n y: 1)\n\\later{x}",
        "\\x(x: \\lua{local a = (1 +\n 2)\n return a})\r\n-- [note]\n \\later{x}",
        "\\a   \\b\r\n{{{{{{ \\vendor.call(x: (), y: [one], z: 1e3) }}}}}}",
        "\\card(kind: notice){\nText\n\n\\call(value: one)\n}\n\\card{Text}\n"};
    const bool reduced = test_size_reduced();
    for (size_t trial = 0; trial < 40; ++trial)
    {
        const bool checked = !reduced || sanitizer_trial(trial);
        pipeline p;
        unsigned char raw[128];
        for (size_t i = 0; i < sizeof(raw); ++i)
        {
            raw[i] = (unsigned char)next_random(&random);
        }
        const char *seed = seeds[trial % (sizeof(seeds) / sizeof(seeds[0]))];
        /* The source's length, which is all a trial's draws depend on. */
        size_t length = trial % 4 == 0 ? sizeof(raw) : strlen(seed);
        if (checked && trial % 4 == 0)
        {
            CHECK(initialize(&p, raw, sizeof(raw), true));
        }
        else if (checked)
        {
            CHECK(initialize(&p, seed, length, trial % 3 == 0));
        }
        for (size_t step = 0; step < 100; ++step)
        {
            litryn_source_edit edits[3];
            unsigned char insertion[3][8];
            CHECK(!checked || length == litryn_source_length(p.source));
            const size_t count = length >= 9 && step % 4 == 0 ? 3u : 1u;
            size_t next_length = length;
            for (size_t i = 0; i < count; ++i)
            {
                const size_t low = i * length / count;
                const size_t high = count == 1 ? length : (i + 1) * length / count - 1;
                const size_t start = low + (size_t)next_random(&random) % (high - low + 1);
                const size_t available = high - start;
                const size_t deleted =
                    (size_t)next_random(&random) % ((available < 6 ? available : 6) + 1);
                const size_t added = (size_t)next_random(&random) % 9;
                for (size_t j = 0; j < added; ++j)
                {
                    insertion[i][j] = alphabet[next_random(&random) % (sizeof(alphabet) - 1)];
                }
                edits[i] = (litryn_source_edit){start, deleted, insertion[i], added};
                next_length = next_length - deleted + added;
            }
            length = next_length;
            if (checked && !update(&p, edits, count))
            {
                fprintf(stderr, "incremental seed 0x6d2b79f5 trial %zu step %zu\n", trial, step);
                return false;
            }
        }
        if (checked)
        {
            destroy(&p);
        }
    }
    return true;
}

static bool mixed_input_randomized(void)
{
    litryn_u32 random = UINT32_C(0x42a9d17b);
    const char *blocks[] = {"Paragraph alpha \\call(x) omega.\n",
                            "First physical line\nsecond physical line.\n",
                            "\\strong{bold \\emph{nested}} ordinary.\n",
                            "-- comment\n",
                            "--[=[ block\ncomment ]=]\n",
                            "\\call(value: (size: 12pt,)){Content}{Second}\n",
                            "\\lua{local x = [=[ } ]=]; return x}\n",
                            "\\call(missing:, broken: (one))\n",
                            "\n"};
    const unsigned char insertions[] = "=\\-`$>/[](){}/* \t\r\nabc012.\0\xff";
    for (size_t trial = 0; trial < 16; ++trial)
    {
        unsigned char source[8192];
        size_t length = 0;
        pipeline p;
        const size_t blocks_count = 20u + next_random(&random) % 20u;
        for (size_t i = 0; i < blocks_count; ++i)
        {
            const char *block = blocks[next_random(&random) % (sizeof(blocks) / sizeof(blocks[0]))];
            const size_t block_length = strlen(block);
            CHECK(block_length <= sizeof(source) - length);
            memcpy(source + length, block, block_length);
            length += block_length;
        }
        CHECK(initialize(&p, source, length, trial % 2u == 0));
        for (size_t step = 0; step < 50; ++step)
        {
            litryn_source_edit edits[2];
            unsigned char added[2][6];
            const size_t current = litryn_source_length(p.source);
            const size_t count = current >= 4 && step % 5u == 0 ? 2u : 1u;
            for (size_t i = 0; i < count; ++i)
            {
                const size_t low = i * current / count;
                const size_t high = count == 1 ? current : (i + 1u) * current / count - 1u;
                const size_t start = low + next_random(&random) % (high - low + 1u);
                const size_t available = high - start;
                const size_t deleted =
                    next_random(&random) % ((available < 4u ? available : 4u) + 1u);
                const size_t inserted = next_random(&random) % 7u;
                for (size_t j = 0; j < inserted; ++j)
                {
                    added[i][j] = insertions[next_random(&random) % (sizeof(insertions) - 1u)];
                }
                edits[i] = (litryn_source_edit){start, deleted, added[i], inserted};
            }
            if (!update(&p, edits, count))
            {
                fprintf(stderr, "mixed input seed 0x42a9d17b trial %zu step %zu\n", trial, step);
                return false;
            }
        }
        destroy(&p);
    }
    return true;
}

static bool inline_randomized(void)
{
    litryn_u32 random = UINT32_C(0x91e10da5);
    const unsigned char alphabet[] = "\\`$ @[]**********()/\t\r\nabc012.,!\0\xff\x80";
    const char seed[] = "\\box{\n"
                        "Before \\strong{outer \\emph{inner} outer} and `[raw ] @ref(y)`.\n"
                        "$  @ref(z) [opaque} \\] x  $\n"
                        "\\emph{After {nested \\strong{Content}} and \\ref(real)}.\n"
                        "}\n";
    for (size_t trial = 0; trial < 8; ++trial)
    {
        pipeline p;
        CHECK(initialize(&p, seed, sizeof(seed) - 1, trial % 2u == 0));
        for (size_t step = 0; step < 40; ++step)
        {
            unsigned char inserted[8];
            const size_t length = litryn_source_length(p.source);
            const size_t start = next_random(&random) % (length + 1u);
            const size_t available = length - start;
            const size_t deleted = next_random(&random) % ((available < 6u ? available : 6u) + 1u);
            const size_t added = next_random(&random) % 9u;
            litryn_source_edit edit;
            for (size_t i = 0; i < added; ++i)
            {
                inserted[i] = alphabet[next_random(&random) % (sizeof(alphabet) - 1u)];
            }
            edit = (litryn_source_edit){start, deleted, inserted, added};
            if (!update(&p, &edit, 1))
            {
                fprintf(stderr, "inline incremental seed 0x91e10da5 trial %zu step %zu\n", trial,
                        step);
                return false;
            }
        }
        destroy(&p);
    }
    return true;
}

static bool reuse_and_association(void)
{
    unsigned char bytes[32768];
    const unsigned char pattern[] = "\\figure(width: 70%)\n";
    const size_t n = sizeof(pattern) - 1;
    pipeline p;
    size_t length = 0;
    memcpy(bytes, "\\document\n\n", 11);
    length = 11;
    for (size_t i = 0; i < 600; ++i)
    {
        memcpy(bytes + length, pattern, n);
        length += n;
    }
    memcpy(bytes + length, "}\n", 2);
    length += 2;
    CHECK(initialize(&p, bytes, length, false));
    for (size_t i = 0; i < 3; ++i)
    {
        const size_t at = 11 + (i == 0 ? 2 : i == 1 ? 300 : 595) * n + 15;
        const litryn_source_edit e = {at, 1, "5", 1};
        CHECK(update(&p, &e, 1));
        CHECK(!p.tokens->stats.full_fallback && p.tokens->stats.bytes < length / 10);
        CHECK(p.tokens->stats.reused_records > litryn_token_stream_count(p.tokens) / 2);
        CHECK(p.tokens->stats.reused_views > 10);
        CHECK(!p.tree->stats.full_fallback && p.tree->stats.bytes < length / 10);
        CHECK(p.tree->stats.reused_records > litryn_syntax_tree_node_count(p.tree) / 2);
        CHECK(p.tree->stats.reused_views > 10);
    }
    /* Length-changing early edit shifts every later query without rewriting
     * later nodes, diagnostic origins or ledger entries. */
    {
        const litryn_source_edit e = {11 + 2 * n + 15, 1, "1234", 4};
        CHECK(update(&p, &e, 1));
        CHECK(!p.tree->stats.full_fallback && p.tree->stats.bytes < length / 10);
    }
    {
        const litryn_source_edit e[] = {{11 + 10 * n + 15, 1, "6", 1},
                                        {11 + 20 * n + 18, 1, "6", 1}};
        CHECK(update(&p, e, 2));
        CHECK(!p.tree->stats.full_fallback && p.tree->stats.reused_records > 100);
    }
    /* Intentionally worst-case lexical opening owns through EOF. */
    {
        const litryn_source_edit e = {0, 0, "\"", 1};
        CHECK(update(&p, &e, 1));
        CHECK(p.tokens->stats.bytes == litryn_source_length(p.source));
    }
    destroy(&p);
    CHECK(initialize(&p, "\\a(x: 1)\n\\b{x}\n", 16, false));
    {
        const litryn_source_edit edit = {6, 1, "2", 1};
        const litryn_text_change change = {6, 1, 1};
        litryn_text_transition t = {1, 2, 16, 16, &change, 1};
        CHECK(litryn_source_apply(p.source, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(p.tree, p.source, p.tokens, &t) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(p.tree->source_revision == 1 && p.tokens->source_revision == 1);
        t.old_length = 15;
        CHECK(litryn_token_stream_update(p.tokens, p.source, &t) == LITRYN_ERROR_INVALID_ARGUMENT);
        t.old_length = 16;
        t.old_revision = 2;
        t.new_revision = 3;
        CHECK(litryn_token_stream_update(p.tokens, p.source, &t) == LITRYN_ERROR_REVISION_MISMATCH);
        t.old_revision = 1;
        t.new_revision = 2;
        CHECK(litryn_token_stream_update(p.tokens, p.source, &t) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(p.tree, p.source, p.tokens, &t) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(p.tree, p.source, p.tokens, &t) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_token_stream_update(p.tokens, p.source, &t) == LITRYN_ERROR_REVISION_MISMATCH);
    }
    destroy(&p);
    return true;
}

/* Formatting each of many adjacent paragraphs of a story wraps every one: each paragraph's island
 * reaches into the next one's, so they make one island, parsed once and not again from its start
 * for each paragraph it takes in. With a heading between each pair the islands stay apart. */
static bool adjacent_paragraph_formats(void)
{
    const size_t count = test_size_reduced() ? 800 : 3200;
    const litryn_allocator allocator = litryn_allocator_system();
    const size_t capacity = 16 + count * 96;
    void *memory = NULL;
    void *edit_memory = NULL;
    CHECK(litryn_allocate(allocator, capacity, 1, &memory) == LITRYN_OK);
    CHECK(litryn_allocate(allocator, 2 * count * sizeof(litryn_source_edit),
                          _Alignof(litryn_source_edit), &edit_memory) == LITRYN_OK);
    char *bytes = memory;
    litryn_source_edit *edits = edit_memory;
    for (int headed = 0; headed < 2; ++headed)
    {
        size_t length = (size_t)snprintf(bytes, capacity, "\\story(s){\n");
        for (size_t i = 0; i < count; ++i)
        {
            if (headed && i % 2 == 0)
            {
                length += (size_t)snprintf(bytes + length, capacity - length,
                                           "\\heading{Part %zu}\n\n", i / 2);
            }
            const size_t start = length;
            length += (size_t)snprintf(bytes + length, capacity - length,
                                       "Paragraph %zu holds a few plain words.", i);
            edits[2 * i] = (litryn_source_edit){start, 0, "\\strong{", 8};
            edits[2 * i + 1] = (litryn_source_edit){length, 0, "}", 1};
            length += (size_t)snprintf(bytes + length, capacity - length, "\n\n");
        }
        length += (size_t)snprintf(bytes + length, capacity - length, "}\n");
        CHECK(length < capacity);
        pipeline p;
        CHECK(initialize(&p, bytes, length, false));
        CHECK(update(&p, edits, 2 * count));
        CHECK(!p.tree->stats.full_fallback && p.tree->stats.reparsed_bytes == 0 &&
              p.tree->stats.bytes <= litryn_source_length(p.source));
        destroy(&p);
    }
    litryn_deallocate(allocator, edit_memory, 2 * count * sizeof(litryn_source_edit),
                      _Alignof(litryn_source_edit));
    litryn_deallocate(allocator, memory, capacity, 1);
    return true;
}

static bool block_reuse(void)
{
    const char pattern[] = "First paragraph alpha with ordinary words.\n"
                           "Second physical line alpha beta gamma.\n"
                           "Third physical line with more ordinary words.\n\n";
    const size_t pattern_length = sizeof(pattern) - 1;
    /* 2 MiB; at the sanitizer size, whose full parses for the oracle are most of this test's time,
     * 256 KiB, which reaches the same lines and branches across as many blocks as the edits need
     * (docs/VALIDATION.md "Sanitizer sizes"). */
    const size_t size = test_size_reduced() ? 256u * 1024u : 2u * 1024u * 1024u;
    const size_t repetitions = size / pattern_length + 1u;
    const size_t length = repetitions * pattern_length;
    const litryn_allocator allocator = litryn_allocator_system();
    void *memory = NULL;
    unsigned char *bytes = NULL;
    pipeline p;
    CHECK(litryn_allocate(allocator, length, 1, &memory) == LITRYN_OK);
    bytes = memory;
    for (size_t i = 0; i < repetitions; ++i)
    {
        memcpy(bytes + i * pattern_length, pattern, pattern_length);
    }
    CHECK(initialize(&p, bytes, length, false));
    litryn_deallocate(allocator, bytes, length, 1);
    {
        const size_t clusters[] = {0, repetitions / 2u, repetitions - 2u};
        const size_t offsets[] = {4, 27, 83};
        for (size_t i = 0; i < 3; ++i)
        {
            const size_t at = clusters[i] * pattern_length + offsets[i];
            const litryn_source_edit edit = {at, 1, "Z", 1};
            CHECK(update(&p, &edit, 1));
            CHECK(!p.tokens->stats.full_fallback && p.tokens->stats.bytes < length / 16u);
            CHECK(!p.tree->stats.full_fallback && p.tree->stats.bytes < length / 16u);
            CHECK(p.tree->stats.reused_records > litryn_syntax_tree_node_count(p.tree) * 3u / 4u);
            CHECK(p.tree->stats.reused_views > 16);
        }
    }
    destroy(&p);
    {
        const size_t raw_length = 65536;
        const size_t total = raw_length + 20;
        void *raw_memory = NULL;
        unsigned char *raw = NULL;
        size_t closer;
        CHECK(litryn_allocate(allocator, total, 1, &raw_memory) == LITRYN_OK);
        raw = raw_memory;
        memcpy(raw, "```\n", 4);
        memset(raw + 4, 'x', raw_length);
        raw[4 + raw_length] = '\n';
        closer = 5 + raw_length;
        memcpy(raw + closer, "```\nAfter\n", 10);
        CHECK(initialize(&p, raw, closer + 10, false));
        litryn_deallocate(allocator, raw, total, 1);
        {
            const litryn_source_edit edit = {closer, 3, "``", 2};
            CHECK(update(&p, &edit, 1));
            CHECK(p.tree->stats.bytes > raw_length);
        }
        destroy(&p);
    }
    return true;
}

static bool inline_reuse(void)
{
    const char prefix[] =
        "Paragraph *formatted\r\ntext* \\@ `code payload` $ math payload $ tail. ";
    unsigned char pattern[4096];
    const size_t pattern_length = sizeof(pattern);
    const size_t repetitions = (2u * 1024u * 1024u) / pattern_length + 1u;
    const size_t length = repetitions * pattern_length;
    const litryn_allocator allocator = litryn_allocator_system();
    void *memory = NULL;
    unsigned char *bytes = NULL;
    pipeline p;
    const size_t offsets[] = {10u, 26u, 10u, 26u};
    const size_t paragraphs[] = {2u, repetitions / 2u, repetitions - 3u, repetitions / 2u + 3u};
    memset(pattern, 'x', sizeof(pattern));
    memcpy(pattern, prefix, sizeof(prefix) - 1u);
    pattern[sizeof(pattern) - 2u] = '\n';
    pattern[sizeof(pattern) - 1u] = '\n';
    CHECK(litryn_allocate(allocator, length, 1, &memory) == LITRYN_OK);
    bytes = memory;
    for (size_t i = 0; i < repetitions; ++i)
    {
        memcpy(bytes + i * pattern_length, pattern, pattern_length);
    }
    CHECK(initialize(&p, bytes, length, false));
    litryn_deallocate(allocator, bytes, length, 1);
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
    {
        const size_t at = paragraphs[i] * pattern_length + offsets[i];
        const litryn_source_edit edit = {at, 1, "Z", 1};
        CHECK(update(&p, &edit, 1));
        CHECK(!p.tree->stats.full_fallback);
        CHECK(p.tree->stats.bytes < length / 16u);
        CHECK(p.tree->stats.reused_records > litryn_syntax_tree_node_count(p.tree) * 3u / 4u);
        CHECK(p.tree->stats.reused_views > 16u);
    }
    destroy(&p);
    return true;
}

static bool incremental_failures(void)
{
    unsigned char bytes[8192];
    const char pattern[] = "Paragraph \\strong{outer \\emph{inner} outer} \\@ punctuation.\n"
                           "-- note\n\\lua{local text = [=[ } ]=]; return text}\n"
                           "\\call(value: [one, two]){Nested.}\n"
                           "\\strong{unfinished.\n";
    const size_t n = sizeof(pattern) - 1;
    const size_t length = n * 4;
    litryn_source *source = NULL;
    litryn_source *old_source = NULL;
    litryn_token_stream *baseline_tokens = NULL;
    litryn_syntax_tree *baseline_tree = NULL;
    const litryn_source_edit edits[] = {{n + 10, 1, ":= bad(\n", 8}, {n * 3 + 10, 1, "2", 1}};
    const litryn_text_change changes[] = {{n + 10, 1, 8}, {n * 3 + 10, 1, 1}};
    const litryn_text_transition t = {1, 2, length, length + 7, changes, 2};
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = (unsigned char)pattern[i % n];
    }
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &source) == LITRYN_OK);
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &old_source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &baseline_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &baseline_tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(baseline_tokens, old_source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(baseline_tree, old_source, baseline_tokens, 1) == LITRYN_OK);
    CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_OK);
    for (size_t phase = 0; phase < 2; ++phase)
    {
        size_t failures = 0;
        bool succeeded = false;
        for (size_t nth = 1; nth < 512; ++nth)
        {
            test_allocator_state state = {0};
            litryn_token_stream *tokens = NULL;
            litryn_syntax_tree *tree = NULL;
            litryn_syntax_tree before_tree;
            litryn_token_stream before_tokens;
            litryn_result result;
            size_t live;
            CHECK(litryn_token_stream_create(phase == 0 ? test_allocator_make(&state)
                                                        : litryn_allocator_system(),
                                             &tokens) == LITRYN_OK);
            CHECK(litryn_syntax_tree_create(phase == 1 ? test_allocator_make(&state)
                                                       : litryn_allocator_system(),
                                            &tree) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(tokens, old_source, 1) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(tree, old_source, tokens, 1) == LITRYN_OK);
            if (phase == 1)
            {
                CHECK(litryn_token_stream_update(tokens, source, &t) == LITRYN_OK);
            }
            memcpy(&before_tree, tree, sizeof(before_tree));
            memcpy(&before_tokens, tokens, sizeof(before_tokens));
            live = state.live_count;
            state.fail_on_attempt = state.attempts + nth;
            result = phase == 0 ? litryn_token_stream_update(tokens, source, &t)
                                : litryn_syntax_tree_update(tree, source, tokens, &t);
            state.fail_on_attempt = 0;
            if (result == LITRYN_OK)
            {
                succeeded = true;
            }
            else
            {
                CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && state.live_count == live &&
                      !state.metadata_error);
                CHECK(memcmp(tree, &before_tree, sizeof(before_tree)) == 0);
                CHECK(memcmp(tokens, &before_tokens, sizeof(before_tokens)) == 0);
                CHECK(test_syntax_equal(tree, baseline_tree));
                if (phase == 0)
                {
                    CHECK(same_tokens(tokens, baseline_tokens));
                }
                ++failures;
                /* Alternate retry and destruction immediately after failure. */
                if (nth % 2 == 0)
                {
                    CHECK((phase == 0
                               ? litryn_token_stream_update(tokens, source, &t)
                               : litryn_syntax_tree_update(tree, source, tokens, &t)) == LITRYN_OK);
                }
            }
            /* Full replacement after partial sharing must release every block. */
            if (nth % 3 == 0)
            {
                CHECK(litryn_token_stream_lex(tokens, source, 2) == LITRYN_OK);
                CHECK(litryn_syntax_tree_parse(tree, source, tokens, 2) == LITRYN_OK);
            }
            litryn_token_stream_destroy(tokens); /* CST owns its own ledger. */
            if (tree->source_revision != 0)
            {
                litryn_token token;
                CHECK(litryn_syntax_tree_ledger_token(tree, 0, &token) == LITRYN_OK);
            }
            litryn_syntax_tree_destroy(tree);
            CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
                  !state.metadata_error);
            if (succeeded)
            {
                break;
            }
        }
        CHECK(succeeded && failures > 3);
    }
    litryn_syntax_tree_destroy(baseline_tree);
    litryn_token_stream_destroy(baseline_tokens);
    litryn_source_destroy(source);
    litryn_source_destroy(old_source);
    return true;
}

static bool compaction_compatibility(void)
{
    const unsigned char malformed[] = {0xef, 0xbb, 0xbf, '\\', 'd',  'o',  'c',  'u', 'm',
                                       'e',  'n',  't',  '{',  '\n', '"',  'u',  'n', 't',
                                       'e',  'r',  'm',  'i',  'n',  'a',  't',  'e', 'd',
                                       '\r', '\n', '`',  '`',  '`',  '\n', 0xff, 0,   '\n'};
    pipeline p;
    litryn_token_stream token_state;
    litryn_syntax_tree tree_state;
    litryn_u64 revision;
    CHECK(initialize(&p, malformed, sizeof(malformed), true));
    revision = litryn_source_revision(p.source);
    memcpy(&token_state, p.tokens, sizeof(token_state));
    memcpy(&tree_state, p.tree, sizeof(tree_state));
    CHECK(test_syntax_check(p.tree, p.source, p.tokens, malformed, sizeof(malformed)));
    CHECK(litryn_source_compact(p.source, revision) == LITRYN_OK);
    CHECK(litryn_source_revision(p.source) == revision);
    CHECK(memcmp(&token_state, p.tokens, sizeof(token_state)) == 0);
    CHECK(memcmp(&tree_state, p.tree, sizeof(tree_state)) == 0);
    CHECK(test_syntax_check(p.tree, p.source, p.tokens, malformed, sizeof(malformed)));
    for (size_t round = 0; round < 8u; ++round)
    {
        const unsigned char byte = (unsigned char)(0x90u + round);
        const size_t at = litryn_source_length(p.source) / 2u;
        const litryn_source_edit edit = {at, round % 3u == 2u ? 1u : 0u, &byte, 1};
        const litryn_u64 before = litryn_source_revision(p.source);
        CHECK(update(&p, &edit, 1));
        CHECK(litryn_source_revision(p.source) == before + 1u);
        revision = litryn_source_revision(p.source);
        CHECK(litryn_source_compact(p.source, revision) == LITRYN_OK);
        CHECK(litryn_source_revision(p.source) == revision);
        CHECK(p.tree->source_revision == revision && p.tokens->source_revision == revision);
    }
    {
        void *bytes = NULL;
        const size_t length = litryn_source_length(p.source);
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, &bytes) == LITRYN_OK);
        CHECK(litryn_source_copy(p.source, litryn_source_revision(p.source), 0, length, bytes) ==
              LITRYN_OK);
        CHECK(test_syntax_check(p.tree, p.source, p.tokens, bytes, length));
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    destroy(&p);
    for (size_t fail = 1; fail <= 3u; ++fail)
    {
        test_allocator_state state = {0};
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_source_edit edit = {0, 0, malformed, sizeof(malformed)};
        litryn_u64 current;
        CHECK(litryn_source_create(test_allocator_make(&state), NULL, 0, &source) == LITRYN_OK);
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
        current = litryn_source_revision(source);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, current) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, current) == LITRYN_OK);
        state.fail_on_attempt = state.attempts + fail;
        CHECK(litryn_source_compact(source, current) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(test_syntax_check(tree, source, tokens, malformed, sizeof(malformed)));
        state.fail_on_attempt = 0;
        CHECK(litryn_source_compact(source, current) == LITRYN_OK);
        CHECK(test_syntax_check(tree, source, tokens, malformed, sizeof(malformed)));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }
    return true;
}

static bool retained_placement_dependency(void)
{
    const char source[] = "\\call words\n--before\n\\figure(x: 1)\n--after\nTail text.\n";
    for (size_t fragmented = 0; fragmented < 2; ++fragmented)
    {
        pipeline p;
        CHECK(initialize(&p, source, sizeof(source) - 1, fragmented != 0));
        const litryn_source_edit tail = {(size_t)(strstr(source, "Tail") - source), 1, "N", 1};
        CHECK(update(&p, &tail, 1));
        const litryn_source_edit command = {(size_t)(strstr(source, "figure") - source), 6,
                                            "word tail", 9};
        CHECK(update(&p, &command, 1));
        size_t paragraphs = 0;
        size_t standalone = 0;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(p.tree); ++i)
        {
            litryn_syntax_node_info n;
            CHECK(litryn_syntax_tree_node(p.tree, i, &n) == LITRYN_OK);
            paragraphs += n.kind == LITRYN_SYNTAX_PARAGRAPH;
            standalone += n.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT;
        }
        CHECK(paragraphs == 1 && standalone == 0);
        destroy(&p);
    }
    return true;
}

/* Minimized randomized witnesses. Each step must reproduce the full parse:
 * edits inside nested Content or after a dependency owner must not leave a
 * following checkpoint's relative lookahead distance stale or skip the
 * predecessor that inspected the edited line. */
static bool lookahead_dependency_spans(void)
{
    static const struct
    {
        const char *source;
        size_t length;

        struct
        {
            size_t start, removed;
            const char *inserted;
            size_t inserted_length;
        } edits[5];

        size_t steps[5]; /* Edits per step; zero ends the sequence. */
    } cases[] = {
        {"\0{a}\n--[=[\n]=]\n\\lua{[}\ngd ",
         26,
         {{2, 1, "(\0", 2},
          {27, 0,
           "(>\0"
           "1",
           4},
          {25, 2, "b", 1},
          {10, 1, "`", 1},
          {21, 1, "`{*", 3}},
         {1, 1, 1, 2, 0}},
        {"\0{{}a\n\\l\n}\n--[=[\n]=]\n\\lua{[}\ngd ",
         32,
         {{4, 1, "(\0", 2},
          {33, 0,
           "(>\0"
           "1",
           4},
          {31, 2, "b", 1},
          {16, 1, "`", 1},
          {27, 1, "`{*", 3}},
         {1, 1, 1, 2, 0}},
        {".\n\\a{}\n--/c}m", 13, {{9, 2, "\n{", 2}}, {1, 0}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        pipeline p;
        CHECK(initialize(&p, cases[i].source, cases[i].length, false));
        size_t at = 0;
        for (size_t step = 0; cases[i].steps[step] != 0; ++step)
        {
            litryn_source_edit edits[2];
            for (size_t k = 0; k < cases[i].steps[step]; ++k, ++at)
            {
                edits[k] = (litryn_source_edit){
                    cases[i].edits[at].start, cases[i].edits[at].removed,
                    cases[i].edits[at].inserted, cases[i].edits[at].inserted_length};
            }
            CHECK(update(&p, edits, cases[i].steps[step]));
        }
        destroy(&p);
    }
    return true;
}

/* A longer or shorter command moves the following standalone command without
 * changing its first byte. Its attachment probe must still lead back to the
 * right line, including on the next edit, which can make that byte a brace. */
static bool moved_command_probe(const char *source, bool bounded)
{
    const size_t gap = (size_t)(strstr(source, "Reach") - source);
    const size_t next = (size_t)(strstr(source, "\\paginate") - source);
    pipeline p;
    CHECK(initialize(&p, source, strlen(source), true));
    const litryn_source_edit edits[] = {
        {gap, 0, "Lower ", 6},      {gap, 6, NULL, 0},      {gap, 0, "A", 1},
        {next + 1, 0, "{Body}", 6}, {next + 1, 6, NULL, 0},
    };
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(update(&p, &edits[i], 1));
        if (bounded && i < 3)
        {
            CHECK(!p.tree->stats.full_fallback &&
                  p.tree->stats.bytes <= next + edits[i].insert_length);
        }
    }
    destroy(&p);
    return true;
}

/* A long body of each kind that holds paragraphs or a literal's lines, and what one more of them
 * is. */
static const struct
{
    const char *open, *each, *shut;
    const char *breaks; /* What parts a paragraph of it in two, */
    const char *parts;  /* and what ends the body before one and begins another there. */
} long_bodies[] = {
    {"\\paginate(a){\n", "Some plain words.\n\n", "}\n", "\n\n", "}\n\\paginate(b){\n"},
    {"\\paginate(a){\nBefore.\n\n\\block(style: x){\n", "Some plain words.\n\n", "Last.}\n}\n",
     "\n\n", "}\nBetween.\n\n\\block(style: x){\n"},
    {"\\paginate(a){\n\\quote{\n", "Some plain words.\n\n", "Last.}\n}\n", "\n\n", "}\n\\quote{\n"},
    {"\\paginate(a){\n\\list{\n", "\\item{Some plain words.}\n", "}\n}\n", "}\n\\item{",
     "}\nBetween.\n\n\\list{\n"},
    {"\\paginate(a){\n\\list{\n\\item{", "Some plain words.\n\n", "Last.}\n}\n}\n", "\n\n",
     "}\n\\item{"},
    {"\\paginate(a){\n\\block(style: x){\\list{\n\\item{Before\n\n\\list{\n",
     "\\item{Some plain words.}\n", "}\n}\n}}\n}\n", "}\n\\item{", "}\nBetween.\n\n\\list{\n"},
    {"\\paginate(a){\nBefore\\footnote{", "Some plain words.\n\n", "Last.}\n}\n", "\n\n",
     "} between\\footnote{"},
    {"\\paginate(a){\n\\table{\\row{\\cell{", "Some plain words.\n\n", "Last.} | b}}\n}\n", "\n\n",
     "} | \\cell{"},
    {"\\page{\\frame(width: 2in){", "Some plain words.\n\n", "Last.}}\n", "\n\n",
     "}\n\\frame(width: 2in){"},
    {"\\let(x){", "Some plain words.\n\n", "Last.}\n", "\n\n", "}\n\\let(y){"},
    {"\\paginate(a){\n\\verbatim{\n", "Some {plain} words;\n", "}\n}\n", "\n",
     "}\nBetween.\n\n\\verbatim{\n"},
    {"\\paginate(a){\n\\quote{\\verbatim[=[", "  Some [[plain]] words;\r\n", "  ]=]}\n}\n", "\r\n",
     "]=]\nBetween.\n\n\\verbatim[=["},
    {"\\paginate(a){\nSome \\verb{", "Some plain words.\n", "} after.\n}\n", "\n",
     "} between \\verb{"},
    {"\\paginate(a){\n\\equation{\n", "x &= \\text{plain} \\\\\n", "}\n}\n", "\n",
     "}\n\\equation{\n"},
    {"\\paginate(a){\n\\foo(a: [[\n", "Some plain words.\n", "]], b: 1)\n}\n", "\n",
     "]])\n\\foo(a: [[\n"},
};

/* A letter, a break and its removal in the middle of a long body, and the body parted in two there
 * and made one again, read what they change again and not the body, whatever kind of body it is and
 * whatever holds it. */
static bool body_reuse(void)
{
    static const size_t counts[] = {200, 2000};
    static char bytes[2000 * 32 + 256];
    for (size_t i = 0; i < sizeof(long_bodies) / sizeof(*long_bodies); ++i)
    {
        size_t read[2][6];
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t each = strlen(long_bodies[i].each);
            const size_t word =
                (size_t)(strstr(long_bodies[i].each, "plain") - long_bodies[i].each);
            size_t length = (size_t)snprintf(bytes, sizeof(bytes), "%s", long_bodies[i].open);
            const size_t at = length + counts[k] / 2 * each + word;
            for (size_t j = 0; j < counts[k]; ++j, length += each)
            {
                memcpy(bytes + length, long_bodies[i].each, each);
            }
            length +=
                (size_t)snprintf(bytes + length, sizeof(bytes) - length, "%s", long_bodies[i].shut);
            pipeline p;
            CHECK(initialize(&p, bytes, length, false));
            const size_t broken = strlen(long_bodies[i].breaks);
            const size_t parted = strlen(long_bodies[i].parts);
            const litryn_source_edit edits[] = {{at, 0, "x", 1},
                                                {at, 1, "", 0},
                                                {at, 0, long_bodies[i].breaks, broken},
                                                {at, broken, "", 0},
                                                {at - word, 0, long_bodies[i].parts, parted},
                                                {at - word, parted, "", 0}};
            for (size_t j = 0; j < sizeof(edits) / sizeof(*edits); ++j)
            {
                CHECK(update(&p, &edits[j], 1));
                CHECK(!p.tree->stats.full_fallback && p.tree->stats.bytes < 16 * each);
                read[k][j] = p.tree->stats.bytes + p.tree->stats.reparsed_bytes;
            }
            destroy(&p);
        }
        CHECK(memcmp(read[0], read[1], sizeof(read[0])) == 0);
    }
    return true;
}

/* A closer typed in the middle of a long literal, an opener there and one before a long text: each
 * reads what it makes other text of, or what stands between other braces, and what stands beside
 * that. Taken away again it reads as much. */
static bool literal_ends(void)
{
    static const struct
    {
        const char *open, *shut, *typed;
        bool first; /* Typed before the first line, not at the middle one. */
    } cases[] = {
        {"\\paginate(a){\nBefore.\n\n\\verbatim{\n", "}\n\nAfter.\n}\n", "}\n", false},
        {"\\paginate(a){\nBefore.\n\n\\verbatim[[\n", "]]\n\nAfter.\n}\n", "]]\n", false},
        {"\\paginate(a){\nBefore.\n\n\\verbatim{\n", "}\n\nAfter.\n}\n", "{\n", false},
        {"\\paginate(a){\nBefore.\n\n", "}\n\nAfter.\n}\n", "\\verbatim{\n", true},
    };

    static const char line[] = "Some plain words.\n";
    static const size_t counts[] = {100, 1000};
    static char bytes[1000 * sizeof(line) + 128];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            size_t length = (size_t)snprintf(bytes, sizeof(bytes), "%s", cases[i].open);
            const size_t at = length + (cases[i].first ? 0 : counts[k] / 2 * (sizeof(line) - 1));
            for (size_t j = 0; j < counts[k]; ++j, length += sizeof(line) - 1)
            {
                memcpy(bytes + length, line, sizeof(line) - 1);
            }
            const size_t rest = length - at;
            length += (size_t)snprintf(bytes + length, sizeof(bytes) - length, "%s", cases[i].shut);
            pipeline p;
            CHECK(initialize(&p, bytes, length, false));
            const size_t typed = strlen(cases[i].typed);
            const litryn_source_edit edits[] = {{at, 0, cases[i].typed, typed}, {at, typed, "", 0}};
            for (size_t j = 0; j < 2; ++j)
            {
                CHECK(update(&p, &edits[j], 1));
                CHECK(p.tree->stats.bytes + p.tree->stats.reparsed_bytes <
                      3 * rest + 16 * sizeof(line));
            }
            destroy(&p);
        }
    }
    return true;
}

/* What is put or taken away before the first line of a literal may be a line ending of its
 * opener's, or the rest of one. */
static bool literal_begins(void)
{
    static const struct
    {
        const char *before, *after, *put;
        size_t taken;
    } cases[] = {{"\\equation{", "x\n\n", "\n", 0},     {"\\verb{", "x\ny}\n", "\n", 0},
                 {"\\verb[[", "x\ny]]\n", "", 1},       {"\\verbatim{\r", "x\ny}\n", "\n", 0},
                 {"\\verbatim{\n", "x\ny}\n", "\n", 0}, {"\\verbatim{\r", "x\ny}\n", "", 1}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char bytes[64];
        const size_t at = strlen(cases[i].before);
        const int length = snprintf(bytes, sizeof(bytes), "%s%s", cases[i].before, cases[i].after);
        const litryn_source_edit edit = {at, cases[i].taken, cases[i].put, strlen(cases[i].put)};
        pipeline p;
        CHECK(initialize(&p, bytes, (size_t)length, false));
        CHECK(update(&p, &edit, 1));
        destroy(&p);
    }
    return true;
}

/* A long paragraph: what is round it, what of it recurs, and whether its body holds it alone. */
static const struct
{
    const char *open, *each, *shut;
    bool alone;
} long_paragraphs[] = {
    {"\\paginate(a){\n", "Some \\strong{bold} and plain words, \\emph{more} of them, ",
     "the end.\n\nNext.\n}\n", false},
    {"\\paginate(a){\n", "\\strong{Some} words of a line\nthat goes on, a plain \\(x^2\\) in it\n",
     "the end.\n}\n", false},
    {"\\paginate(a){\n", "Some verse and x^{2}, plain\\newline()\n", "the end.\n\nNext.\n}\n",
     false},
    {"\\paginate(a){\n",
     "Some\\footnote{\\strong{A} plain note.\n\nMore.} words \\ref(a) \\ref(b), ", "the end.\n}\n",
     false},
    {"\\paginate(a){\n\\list{\n\\item{",
     "Some \\color(red){red} words, plain\\tab \\strong{b} too, ",
     "the end.}\n\\item{Next.}\n}\n}\n", false},
    {"\\paginate(a){\n\\table{\\row{\\cell{",
     "Some \\foo(a: {\\strong{b} words}) and plain ones -- noted\n", "the end.} | c}}\n}\n", false},
    {"\\paginate(a){\n\\quote{", "Some \\strong{bold} and plain words,\n\\emph{more} of them, ",
     "the end.\n\nNext.}\n}\n", false},
    {"\\paginate(a){\n\\block(style: x){\n",
     "\\foo(a) and plain\\footnote{\\strong{A} note.\n\nMore.}\nwords x^{2}\n", "the end.\n}\n}\n",
     false},
    {"\\paginate(a){\nSome \\format(size: 9pt){",
     "Some \\strong{bold} and plain words,\n\\emph{more} of them, ", "the end.} Next.\n}\n", true},
    {"\\paginate(a){\n\\heading(1){", "Some \\ref(a) and plain \\(x^2\\) words, ",
     "the end.}\n\nNext.\n}\n", true},
    {"\\paginate(a){\n\\quote{Some \\link(\"a\"){", "Some \\tab plain \\color(red){words},\n",
     "the end.} Next.}\n}\n", true},
    {"\\paginate(a){\nSome \\strong{", "Some \\emph{slanted} and plain words,\nx^{2} of them, ",
     "the end.} Next.\n}\n", true},
    {"\\paginate(a){\n\\quote{Some \\underline{Its \\emph{",
     "Some \\ref(a) and plain \\color(red){words}, ", "the end.}} Next.}\n}\n", true},
};

/* A letter in the middle of a long paragraph, a command written and taken away there, and, where
 * its body holds others, the paragraph parted in two and made one again read what stands beside
 * them again and not the paragraph, whatever its commands are and whatever holds it. */
static bool paragraph_reuse(void)
{
    static const size_t counts[] = {100, 1000};
    static char bytes[1000 * 80 + 256];
    for (size_t i = 0; i < sizeof(long_paragraphs) / sizeof(*long_paragraphs); ++i)
    {
        size_t read[2][8][2] = {{{0}}};
        const char *each = long_paragraphs[i].each;
        const size_t width = strlen(each);
        const size_t word = (size_t)(strstr(each, "plain") - each);
        for (size_t k = 0; k < 2; ++k)
        {
            size_t length = (size_t)snprintf(bytes, sizeof(bytes), "%s", long_paragraphs[i].open);
            const size_t at = length + counts[k] / 2 * width + word;
            for (size_t j = 0; j < counts[k]; ++j, length += width)
            {
                memcpy(bytes + length, each, width);
            }
            length += (size_t)snprintf(bytes + length, sizeof(bytes) - length, "%s",
                                       long_paragraphs[i].shut);
            pipeline p;
            CHECK(initialize(&p, bytes, length, false));
            const litryn_source_edit edits[] = {
                {at, 0, "x", 1},        {at, 1, "", 0},     {at, 5, "\\strong{plain}", 14},
                {at, 14, "plain", 5},   {at, 0, "(", 1},    {at, 1, "", 0},
                {at - 1, 1, "\n\n", 2}, {at - 1, 2, " ", 1}};
            for (size_t j = 0; j < (long_paragraphs[i].alone ? 6u : 8u); ++j)
            {
                CHECK(update(&p, &edits[j], 1));
                CHECK(!p.tree->stats.full_fallback && p.tree->stats.bytes < 8 * width);
                read[k][j][0] = p.tree->stats.bytes + p.tree->stats.reparsed_bytes;
                read[k][j][1] = p.tree->stats.records;
            }
            destroy(&p);
        }
        CHECK(memcmp(read[0], read[1], sizeof(read[0])) == 0);
    }
    return true;
}

/* A body opened round paragraphs that stand, or closed before some it held, and both undone: what
 * is read again ends where the text reads as it did, and nowhere before. */
static bool bodies_opened_and_closed(void)
{
    static const struct
    {
        const char *source, *at;
        size_t past, removed;
        const char *inserted;
    } cases[] = {
        /* A body's last line begins further in, with nothing after it that is read by that. */
        {"\\paginate(a){\nOne.\n\n\\block(style: x){Two.\n\nThree four.}\n\nFive.\n}\n", " four.",
         0, 0, "\n\n"},
        /* A body in arguments whose text ends in a formula that is not closed, or no longer: after
         * a fault a blank line ends the arguments. */
        {"\\call(\\quote{a}\n\n b: 1)\n", "}", 0, 0, "\\("},
        {"\\call(\\quote{\\quote{a}} \\quote{b}\n\n b: 1)\n", "b}", 1, 0, "\\("},
        {"\\quote{a}\n\n{b}\n", "}", 0, 0, "\\("},
        /* A command's first argument, with the body behind it read by looking past that: the
         * command's name says how far in the body's lines may begin. */
        {"\\call(a {b\nwords c}}\n\n{d\n\ne}\n", "words", 0, 5, "x"},
        /* Text written on the line a body opens on, which nothing followed before: far from the
         * line's beginning, on the source's first, and where the text is a command that does not
         * end. */
        {"\\paginate(a){\n  \\quote{\nTwo.}\n}\n", "\nTwo", 0, 0, "x"},
        {"\\paginate(a){\n  \\quote{x\nTwo.}\n}\n", "x\n", 0, 1, ""},
        {"\\paginate(a){\n\t One, two, three, four, five, six, seven, eight, nine, ten, eleven, "
         "twelve, thirteen, fourteen, fifteen, sixteen, seventeen, eighteen, nineteen, twenty, "
         "and then thirty, forty, fifty, sixty, seventy, eighty, ninety, one hundred, two "
         "hundred, three hundred, four hundred, five hundred.\\footnote{\nTwo.}\n}\n",
         "\nTwo", 0, 0, "x"},
        {"\xef\xbb\xbf  \\paginate(a){\nOne.\n}\n", "\nOne", 0, 0, "x"},
        {"  \\paginate(a){\nOne.\n}\n", "\nOne", 0, 0, "\\foo("},
        /* A command that begins a line of a paragraph, which goes on before it only where the
         * command does not stand alone there: its arguments get longer. */
        {"\\paginate(a){\n\\quote{One\n\\ref(a)\n\\widget(\n b\n\\footnote{}\n", "foot", 0, 4, "-"},
        {"\\paginate(a){\n\\heading(1){One\n\\ref(a)\n\\widget(\n b\n\\footnote{}\n", "foot", 0, 4,
         "-"},
        {"\\paginate(a){\nOne\n\\ref(a)\n\\widget(\n b\n\\footnote{}\n", "foot", 0, 4, "-"},
        /* A command's arguments end before a line that begins no further in than its own. */
        {"\\paginate(a){\n\\table{\\row{\\cell{x} | \\foo(\n \\bar{y})}}\n}\n", "x}", 1, 0, "\n  "},
        {"\\paginate(a){\n\\quote{One\\footnote{x} \\foo(\n \\bar{y}) z}\n}\n", "x}", 1, 0, "\n  "},
        {"\\paginate(a){\nOne\\footnote{x} \\foo(\n \\bar{y}) z\n}\n", "x}", 1, 0, "\n  "},
        /* What stands on lines of its own in a mark has no restart point: what is looked ahead at
         * there counts from the last point before it, and read again it has none either. */
        {"\\strong{o\\t\n\\s\ng\n--\n\\r\\(", "o", 0, 0, "x"},
        {"\\strong{o\\t\n\\s\ng\n--\n\\r\\(", "t", 1, 0, "u"},
        {"\\strong{{h}\\t\n\\i\n\\ref()\n\\w}", "h", 0, 0, "xyz"},
        {"\\paginate(a){\nOne.\n\nTwo.\n\nThree.\n}\n\nAfter.\n", "Two", 0, 0,
         "\\block(style: x){"},
        {"\\paginate(a){\nOne.\n\n\\block(style: x){Two.\n\nThree.}\n\nFour.\n}\n", "Two.", 4, 0,
         "}"},
        {"\\paginate(a){\nOne.\n\n\\block(style: x){Two.\n\nThree.}\n\nFour.\n}\n", "Three.}", 6, 1,
         ""},
        {"\\paginate(a){\n\\list{\n\\item{One.}\n\\item{Two.}\n\\item{Three.}\n}\n}\n", "Two.}", 4,
         1, ""},
        {"\\paginate(a){\n\\list{\n\\item{One.}\n\\item{Two.}\n\\item{Three.}\n}\nFour.\n}\n",
         "Two.}", 5, 0, "}"},
        {"\\paginate(a){\n\\list{\n\\item{One.}\n\\item{Two.}\n\\item{Three.}\n}\nFour.\n}\n",
         "\\item{Two.", 0, 0, "\\list{"},
        {"\\paginate(a){\n\\list{\n\\item{One.\n\n\\list{\n\\item{Two.}\n}\n}\n\\item{Three.}\n}"
         "\nFour.\n}\n",
         "Two.}\n", 6, 1, ""},
        {"\\paginate(a){\nOne.\\footnote{Two.\n\nThree.}\n\nFour.\n}\n", "Three.}", 6, 1, ""},
        {"\\paginate(a){\n\\table{\\row{\\cell{One.\n\nTwo.} | b}\n\\row{c | d}}\n}\n", "Two.}", 4,
         1, ""},
        {"\\paginate(a){\n\\table{\\row{\\cell{One.\n\nTwo.} | b}\n\\row{c | d}}\n}\n", "One.", 4,
         0, "}"},
        /* An empty body, the source's own child's and one inside a body. */
        {"\\paginate(a){}\n\nAfter.\n", "}", 0, 0, "One.\n\nTwo."},
        {"\\paginate(a){\nOne.\n\n\\block(style: x){}\n\nTwo.\n}\n", "}\n\nTwo", 0, 0,
         "Three.\n\nFour."},
        /* Literal bodies of commands that hold code, and comments of nothing but their dashes. */
        {"\\paginate(a){\n\\list[[x]]\n\n\\table{\\row[[y]]}\n\nOne.\n}\n", "x", 0, 0, "z\n\n"},
        {"\\paginate(a){\n--\nOne.\n\n--\r\nTwo.\n}\n", "One", 3, 0, "\n\n"},
        /* What is said of a construct round the body spans it, or stands past it: bodies the
         * construct does not take. */
        {"\\paginate(a){\nOne \\page-number{Two.\n\nThree.}{Four.} five.\n\nSix.\n}\n", "Two", 3, 0,
         "\n\n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        pipeline p;
        const char *source = cases[i].source;
        const size_t at = (size_t)(strstr(source, cases[i].at) - source) + cases[i].past;
        const size_t inserted = strlen(cases[i].inserted);
        CHECK(initialize(&p, source, strlen(source), i % 2 != 0));
        const litryn_source_edit edits[] = {{at, cases[i].removed, cases[i].inserted, inserted},
                                            {at, inserted, source + at, cases[i].removed}};
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(update(&p, &edits[k % 2], 1));
        }
        destroy(&p);
    }
    return true;
}

static bool inserted_twice(const char *source, const char *const inserted[2], size_t first,
                           size_t second)
{
    const litryn_source_edit edits[] = {{first, 0, inserted[0], strlen(inserted[0])},
                                        {second, 0, inserted[1], strlen(inserted[1])}};
    pipeline p;
    CHECK(initialize(&p, source, strlen(source), false));
    const bool same = update(&p, edits, 2);
    if (!same)
    {
        fprintf(stderr, "%s\nwith insertions at %zu and %zu\n", source, first, second);
    }
    destroy(&p);
    return same;
}

/* Two insertions at every two places of a short text. Where the first writes just before a child
 * of a body that is read as it was, the second is read again from behind what the first wrote. */
static bool insertions_at_every_two_places(void)
{
    static const char *const sources[] = {
        "\\paginate(a){\nA\n\n\\list{\n\\item{b}\n\\item{c}\n}\n}\n",
        "\\heading{A}\nB\n\n\\quote{\nC\n\nD\n}\n",
        "\\table{\n\\row{a | b}\n\\row{c | \\cell{d}}\n}\n",
    };
    static const char *const insertions[][2] = {
        {"\n", "x"},
        {"\n\n", "\n"},
        {"x\n\n", "|"},
        {"\\item{y}\n", "\\item{z}\n"},
        /* What a table's commands write in one edit: a row, and a change in a cell behind it. */
        {"\\row{y | z}\n", "x"}};
    const size_t step = test_size_reduced() ? 5 : 1;
    for (size_t i = 0; i < sizeof(sources) / sizeof(*sources); ++i)
    {
        const size_t length = strlen(sources[i]);
        for (size_t first = 0; first < length; ++first)
        {
            for (size_t second = first + 1; second <= length; second += step)
            {
                const size_t kind = (first + second) % (sizeof(insertions) / sizeof(*insertions));
                CHECK(inserted_twice(sources[i], insertions[kind], first, second));
                CHECK(inserted_twice(sources[i], insertions[0], first, second));
            }
        }
    }
    return true;
}

/* Openers, closers and breaks written and taken away anywhere in `seed`, at up to three places at
 * once, half of the edits undone at once so that the text keeps its shape. */
static bool edited_at_random(const char *seed, litryn_u32 start_at)
{
    static const char *const insertions[] = {
        "x",       "\n\n",        "\n",           "{",          "}",      "}}",     "\\block{",
        "\\verb{", "\\verbatim{", "\\verbatim[[", "  ",         "\n  ",   "]=]\n",  "\r",
        "\\list{", "\\item{",     "\\quote{",     "\\strong{",  "[[",     "]]",     "|",
        "-- c\n",  "--[=[",       "]=]",          " ",          "\\call", "\\lua{", "\\item{y}\n",
        "\\\\",    "\\footnote{", "\\(",          "\\)",        "\r\n",   "",       "(",
        ")",       "_{",          "\\newline()",  "\\figure(a)"};
    litryn_u32 random = start_at;
    const size_t rounds = test_size_reduced() ? 200 : 4000;
    pipeline p;
    CHECK(initialize(&p, seed, strlen(seed), true));
    for (size_t round = 0; round < rounds; ++round)
    {
        const size_t length = litryn_source_length(p.source);
        const size_t wanted = next_random(&random) % 3 != 0 ? 1 : 2 + next_random(&random) % 2;
        litryn_source_edit edits[3];
        litryn_source_edit back[3];
        char removed[3][12];
        size_t count = 0;
        size_t moved = 0; /* Modular. */
        for (size_t from = 0; count < wanted && from <= length; ++count)
        {
            const size_t start = from + next_random(&random) % (length - from + 1);
            const size_t available = length - start < 12 ? length - start : 12;
            const size_t deleted =
                next_random(&random) % 2 != 0 ? next_random(&random) % (available + 1) : 0;
            const char *inserted =
                insertions[next_random(&random) % (sizeof(insertions) / sizeof(*insertions))];
            CHECK(litryn_source_copy(p.source, litryn_source_revision(p.source), start, deleted,
                                     removed[count]) == LITRYN_OK);
            edits[count] = (litryn_source_edit){start, deleted, inserted, strlen(inserted)};
            back[count] =
                (litryn_source_edit){start + moved, strlen(inserted), removed[count], deleted};
            moved += strlen(inserted) - deleted;
            from = start + deleted + 1;
        }
        const bool undo = next_random(&random) % 8 != 0;
        if (!update(&p, edits, count) || (undo && !update(&p, back, count)))
        {
            fprintf(stderr, "seed 0x%x round %zu of:\n%s", (unsigned)start_at, round, seed);
            return false;
        }
        if (round % 200 == 199)
        {
            destroy(&p);
            CHECK(initialize(&p, seed, strlen(seed), round % 400 == 399));
        }
    }
    destroy(&p);
    return true;
}

/* Bodies inside bodies, and long paragraphs of commands of every kind: on one line and on several,
 * with notes, comments and things that are wrong in them, with a node of their own and without; and
 * literals of every kind. */
static bool bodies_and_paragraphs_at_random(void)
{
    CHECK(edited_at_random(
        "\\paginate(a){\nOne.\n\n\\block(style: x){Two\n\n\\list{\n\\item{three}\n"
        "\\item{four\n\nfive\n\n\\list{\n\\item{six \\strong{seven}}\n\\item{eight}\n}\n}\n"
        "\\item{nine}\n}\n\nten\\footnote{eleven\n\ntwelve}}\n\n\\quote{thirteen\n\n-- note\n"
        "fourteen}\n\n\\table{\\row{a | b}\n\\row{\\cell{c\n\nd} | e}}\n\nFifteen.\n}\n\nAfter.\n",
        UINT32_C(0x3c6ef372)));
    CHECK(edited_at_random(
        "\\paginate(a){\nOne \\strong{two} three, \\emph{four \\strong{five}} six \\ref(a) "
        "\\ref(b) "
        "\\color(red){seven} eight^{2} \\(x + y\\) nine\\footnote{ten \\strong{eleven}\n\ntwelve} "
        "\\widget(a: 1, b: {text \\emph{c}}) thirteen \\foo[[d]] y_{3} \\strong{last} words.\n}\n",
        UINT32_C(0xa54ff53a)));
    CHECK(edited_at_random(
        "\\paginate(a){\n\\list{\n\\item{One \\strong{two}\n\\emph{three} four\\tab \\space(thin) "
        "five\n"
        "  \\strong{six} -- note\n-- more\n\\ref(a)\n\\widget(\n b: 1) seven\\newline()\n"
        "\\call(c eight \\strong{nine}\n\\foo(d) \\emph{ten}\\newline()\\space\n\\strong{eleven} "
        "x^{2}\n\nLast \\strong{one}.}\n}\n}\n",
        UINT32_C(0x510e527f)));
    CHECK(edited_at_random(
        "\\paginate(a){\n\\heading(1){One \\strong{two} three \\ref(a) \\emph{four} five}\n\n"
        "\\quote{Six \\strong{seven}\neight \\emph{nine} \\widget(a: 1)\n\\call(b) "
        "ten\n\\foo(c)\n\n"
        "\\strong{eleven} twelve\\footnote{thirteen \\emph{fourteen}}}\n\n"
        "\\block(style: x){\\format(size: 9pt){fifteen \\strong{sixteen} seventeen\n\\ref(b) x^{2} "
        "\\widget(d)} eighteen \\(y\\)\n\\image(\"a\", anchor: top)\n}\n\nLast \\color(red){words "
        "\\emph{are}\n\\link(\"u\"){these \\strong{and} \\ref(c)} more} here.\n}\n",
        UINT32_C(0x9b05688c)));
    CHECK(edited_at_random(
        "\\paginate(a){\nOne.\n\n\\verbatim{\nif (a) {\n    b[c[0]] = 1;\n}\n\n  else {}\n  }\n\n"
        "\\quote{Two \\verb{x {y}\nz} three\n\n\\verbatim(style: s)[=[\n\\strong{four}\n]] five\n"
        "\t]=]}\n\n\\equation{\n\\frac{a}{b} \\\\\n{c}\n}\n\n\\foo(a: [[six\n\n}\n]], b: 1) "
        "seven\n}\n\n"
        "\\let(x)[[eight\nnine]]\n",
        UINT32_C(0x1f83d9ab)));
    return true;
}

static bool append_inside_content(void)
{
    static const char document[] = "\\paginate(body){First.\n\nSecond.\n\nThird.\n\nLast.}\n";
    static const char *const additions[] = {
        "!", "\n\nNext.", "\n\n\\blankline", "\n\n\\strong{Word}", " text", "\n\n"};
    pipeline p;
    CHECK(initialize(&p, document, sizeof(document) - 1, true));
    size_t closer = sizeof(document) - 3;
    for (size_t i = 0; i < sizeof(additions) / sizeof(*additions); ++i)
    {
        const litryn_source_edit edit = {closer, 0, additions[i], strlen(additions[i])};
        CHECK(update(&p, &edit, 1));
        CHECK(!p.tree->stats.full_fallback && p.tree->stats.reused_records);
        closer += edit.insert_length;
    }
    /* A new closer can end the body early. The existing one must
     * not certify a restart that would leave the wrong body. */
    const litryn_source_edit close = {closer, 0, "}more", 5};
    CHECK(update(&p, &close, 1));
    destroy(&p);
    return true;
}

bool test_incremental(void)
{
    CHECK(append_inside_content());
    CHECK(body_reuse());
    CHECK(literal_begins());
    CHECK(literal_ends());
    CHECK(paragraph_reuse());
    CHECK(bodies_opened_and_closed());
    CHECK(insertions_at_every_two_places());
    CHECK(bodies_and_paragraphs_at_random());
    CHECK(moved_command_probe("\\style(body, font-size: 10pt)\n"
                              "\\document(style: body, header: {The Reach})\n"
                              "\\paginate(text){First paragraph.\n\n"
                              "Second paragraph.\n\nThird paragraph.}\n",
                              true));
    CHECK(moved_command_probe("\\document(header: {Reach}) \t\r\n"
                              "\\paginate(text){Body.}\r\n",
                              true));
    /* A probe crossing a checkpoint into indentation must not be certified
     * as ending at that checkpoint. Check a fresh parse after every edit. */
    CHECK(moved_command_probe("\\document(header: {Reach})\n  \\paginate(text){Body.}\n", false));
    CHECK(retained_placement_dependency());
    CHECK(transitions());
    CHECK(focused());
    CHECK(comment_prefix_edits());
    CHECK(literal_group_edits());
    CHECK(table_cell_edits());
    CHECK(adjacent_changes());
    CHECK(lexical_islands_and_metadata());
    CHECK(lexical_metadata_lifecycle());
    CHECK(block_transitions());
    CHECK(inline_transitions());
    CHECK(randomized());
    CHECK(lookahead_dependency_spans());
    CHECK(mixed_input_randomized());
    CHECK(inline_randomized());
    CHECK(reuse_and_association());
    CHECK(block_reuse());
    CHECK(adjacent_paragraph_formats());
    CHECK(inline_reuse());
    CHECK(incremental_failures());
    CHECK(compaction_compatibility());
    return true;
}
