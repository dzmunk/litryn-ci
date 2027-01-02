#include "authored_internal.h"
#include "test.h"
#include "test_syntax_check.h"

#include <string.h>

/* Hand-specified current-grammar acceptance; never derives expected
 * structure from another invocation of the parser under test. */
typedef struct revision_case
{
    const char *source;
    bool error;
    const char *kind;
    size_t count;
    const char *payload;
} revision_case;

static bool check_case(const revision_case *item)
{
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    const litryn_allocator allocator = litryn_allocator_system();
    const size_t length = strlen(item->source);
    size_t found = 0;
    bool payload_found = item->payload == NULL;
    bool valid = true;
    CHECK(litryn_source_create(allocator, item->source, length, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    valid = test_syntax_check(tree, source, tokens, item->source, length);
    valid = valid && ((litryn_syntax_tree_diagnostic_count(tree) != 0) == item->error);
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        litryn_syntax_node_info node;
        CHECK(litryn_syntax_tree_node(tree, i, &node) == LITRYN_OK);
        if (strcmp(litryn_syntax_kind_name(node.kind), item->kind) == 0)
        {
            ++found;
        }
        if (item->payload != NULL && strcmp(litryn_syntax_kind_name(node.kind), "LUA_PAYLOAD") == 0)
        {
            payload_found = node.length == strlen(item->payload) &&
                            memcmp(item->source + node.start, item->payload, node.length) == 0;
        }
    }

    const char *next = strstr(item->source, "\\paragraph{Next}");
    if (next != NULL)
    {
        const size_t at = (size_t)(next - item->source);
        bool separate = false;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
        {
            litryn_syntax_node_info n;
            CHECK(litryn_syntax_tree_node(tree, i, &n) == LITRYN_OK);
            if (n.kind == LITRYN_SYNTAX_CONSTRUCT)
            {
                separate = separate || n.start == at;
                valid = valid && (n.start >= at || n.start + n.length <= at);
            }
        }
        valid = valid && separate;
    }
    valid = valid && found == item->count && payload_found;
    if (!valid)
    {
        fprintf(stderr, "grammar corpus failed: %s; diagnostics=%zu, %s=%zu, payload=%d\n",
                item->source, litryn_syntax_tree_diagnostic_count(tree), item->kind, found,
                payload_found ? 1 : 0);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return valid;
}

/* Invalid value punctuation is consumed independently of the binding colon. */
static bool invalid_equals_values(void)
{
    const char *const inputs[] = {"\\example(width:=1)", "\\example(width: = 1)"};
    for (size_t n = 0; n < sizeof(inputs) / sizeof(inputs[0]); ++n)
    {
        const char *text = inputs[n];
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &source) ==
              LITRYN_OK);
        CHECK(litryn_token_stream_create(litryn_allocator_system(), &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        bool colon = false, equals = false;
        const size_t at = (size_t)(strchr(text, '=') - text);
        for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(tree, i, &node) == LITRYN_OK);
            colon = colon || (node.kind == LITRYN_SYNTAX_TOKEN && node.length == 1 &&
                              text[node.start] == ':');
            equals = equals ||
                     (node.kind == LITRYN_SYNTAX_ERROR && node.start == at && node.length == 1);
        }
        CHECK(colon && equals && litryn_syntax_tree_diagnostic_count(tree) != 0);
        CHECK(test_syntax_check(tree, source, tokens, text, strlen(text)));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

static bool prefix_history(const revision_case *item)
{
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_token_stream *full_tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_syntax_tree *full = NULL;
    CHECK(litryn_source_create(allocator, NULL, 0, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &full_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &full) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    for (size_t i = 0; i < strlen(item->source); ++i)
    {
        const litryn_u64 revision = litryn_source_revision(source);
        const litryn_source_edit edit = {i, 0, item->source + i, 1};
        const litryn_text_change change = {i, 0, 1};
        const litryn_text_transition transition = {revision, revision + 1, i, i + 1, &change, 1};
        CHECK(litryn_source_apply(source, revision, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(full_tokens, source, revision + 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(full, source, full_tokens, revision + 1) == LITRYN_OK);
        CHECK(test_syntax_check(tree, source, tokens, item->source, i + 1));
        if (!test_syntax_equal(tree, full))
        {
            fprintf(stderr, "header prefix %zu: %.*s\n", i + 1, (int)(i + 1), item->source);
            CHECK(false);
        }
        if (i % 7 == 0)
        {
            CHECK(litryn_source_compact(source, revision + 1) == LITRYN_OK);
        }
    }
    litryn_authored_result *authored = NULL;
    CHECK(litryn_authored_lower_full(allocator, source, tree, (litryn_source_id){1100},
                                     &authored) == LITRYN_OK);
    CHECK(litryn_authored_result_check(authored) == LITRYN_OK);
    litryn_authored_result_destroy(authored);
    if (strcmp(item->kind, "ARGUMENTS") == 0)
    {
        for (size_t length = strlen(item->source); length != 0; --length)
        {
            const litryn_u64 revision = litryn_source_revision(source);
            const litryn_source_edit edit = {length - 1, 1, NULL, 0};
            const litryn_text_change change = {length - 1, 1, 0};
            const litryn_text_transition transition = {revision,   revision + 1, length,
                                                       length - 1, &change,      1};
            CHECK(litryn_source_apply(source, revision, &edit, 1) == LITRYN_OK);
            CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
            CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(full_tokens, source, revision + 1) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(full, source, full_tokens, revision + 1) == LITRYN_OK);
            CHECK(test_syntax_check(tree, source, tokens, item->source, length - 1));
            CHECK(test_syntax_equal(tree, full));
        }
    }
    litryn_syntax_tree_destroy(full);
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(full_tokens);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool multiline_value(const char *text, litryn_syntax_kind expected_parent)
{
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    const litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    bool valid = litryn_syntax_tree_diagnostic_count(tree) == 0;
    size_t lua = 0;
    size_t payloads = 0;
    size_t parents = 0;
    size_t constructs = 0;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
    {
        litryn_syntax_node_info n;
        CHECK(litryn_syntax_tree_node(tree, i, &n) == LITRYN_OK);
        lua += n.kind == LITRYN_SYNTAX_LUA;
        constructs += n.kind == LITRYN_SYNTAX_CONSTRUCT;
        if (n.kind == LITRYN_SYNTAX_LUA_PAYLOAD)
        {
            ++payloads;
            valid = valid && n.length == 8 && memcmp(text + n.start, "return 1", 8) == 0;
        }
        if (n.kind == expected_parent)
        {
            size_t child;
            CHECK(litryn_syntax_tree_first_child(tree, i, &child) == LITRYN_OK);
            while (child != LITRYN_SYNTAX_NONE)
            {
                litryn_syntax_node_info c;
                CHECK(litryn_syntax_tree_node(tree, child, &c) == LITRYN_OK);
                parents += c.kind == LITRYN_SYNTAX_LUA;
                CHECK(litryn_syntax_tree_next_sibling(tree, child, &child) == LITRYN_OK);
            }
        }
    }
    valid = valid && lua == 1 && payloads == 1 && parents == 1 && constructs == 1 &&
            test_syntax_check(tree, source, tokens, text, strlen(text));
    if (!valid)
    {
        fprintf(stderr, "valid multiline Lua ownership assertion failed: %s\n", text);
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return valid;
}

/* Established complete documents, not only append-at-EOF histories. Each
 * expected spelling is independent of the incremental parser. */
static bool interior_history(void)
{
    static const char *const texts[] = {
        "Before \\strong{A.\nB.} after.",
        "Before \\strong{A.\n\nB.} after.",
        "Before \\format(font-weight: 700){A.\n\nB.} after.",
        "Before \\format(font-weight: 700){A.\nB.} after.",
        "Before \\emph{A.\r\n\r\nB.} after.",
        "Before \\strong{A.\r\rB.} after.",
        "Before \\strong{A.\r\rB. after.",
        "Before \\strong{A.\r\rB.} after.",
        "Before \\strong{A.\rB.} after.",
        "\\pair{A}",
        "\\pair{A}{B}",
        "\\pair{A}{B}{C}",
        "\\pair{A}{B}{",
        "\\pair{A}{B}{C}",
        "\\pair{A}\n\n{B}",
        "\\pair{A}\n{B}",
        "\\pair{A}\n-- note\n{B}",
        "\\pair{A}\n-- note\n\n{B}",
        "\\pair{A} --[=[keep]=] {B}",
        "\\pair{A} --[=[keep]] {B}",
        "\\pair{A} --[[keep]] {B}",
        "\\pair{A}X{B}",
        "\\pair{A}{B}",
        "\\x(v: \\g(2))",
        "\\x(v: \\g(2) + 1mm)",
        "\\x(v: \\g(2) + \\g(3) * 2)",
        "\\x(v: \\g(2) +)",
        "\\x(v: 1mm - \\g{A})",
        "\\x(v: (\\g(2) + 1mm) / 2)",
        "\\document\nA ",
        "\\document\nA {B}",
        "\\document\nA ",
        "\\document",
        "\\document\n {}",
        "\\document\n \n\\document\nB ",
        "\\strong{A}",
        "\\strong{A}{B}",
        "\\strong{A}",
        "\\lua{return 1}",
        "\\lua{return 1}{Text}",
        "\\lua{return 1}\n\n{Text}",
        "\\example(1, \\lua{return {a=1}},)\n\nAfter",
        "\\example(1,\n\\lua{return {a=1}},)\n\nAfter",
        "\\example(1,\n    \\lua{return {a=1}},)\n\nAfter",
        "\\example(1\n    \\lua{return {a=1}},)\n\nAfter",
        "\\example(1,\r\n\\lua{return {a=1}},)\n\nAfter",
        "\\example(1,\r\n\\lua-helper{return {a=1}},)\n\nAfter",
        "\\example(1,\r\n\\package.lua{return {a=1}},)\n\nAfter",
        "\\example(1,\r\\lua{return {a=1}},)\n\nAfter",
        "\\example(1,\r\\lua{return '}'},)\n\nAfter",
        "\\example(1,\r\\lua{return '}},)\n\nAfter",
        "\\example(1,\r\\lua{return [=[}]=]},)\n\nAfter",
        "\\example(1,\r\\lua{return [=[}]]},)\n\nAfter",
        "\\example(1,\r\\lua{--[=[}]=]\nreturn 1},)\n\nAfter",
        "\\example(1,\r\\lua{--[=[}]]\nreturn 1},)\n\nAfter",
        "\\example(1,\r\\lua{return {a=1},)\n\nAfter",
        "\\example(1,\r\\lua{return {a=1}},)\n\nAfter",
        "\\example(1\n\\paragraph{Next}",
        "\\example(1)\n\\paragraph{Next}",
        "\\newline\n()",
        "\\newline\n\n()",
        "\\newline\n(\n)",
        "\\newline\n(",
        "\\newline\n",
        "\\newline\n()",
        "\\strong\r\n{A}",
        "\\strong\r\n \t\r\n{A}",
        "\\strong\r\n{A}",
        "\\strong\r\n()\r\n{A}",
        "\\strong\r\n()\r\n\r\n{A}",
        "\\strong\r\n()--\r\n--\r\n--\r\n{A}",
        "\\brand\n--header\n{A}",
        "\\brand\n--header\n\n{A}",
        "\\brand\n--header\n{A}",
        "\\brand{A}",
        "\\brand {A}",
        "\\brand{A}",
        "\\brand(){A}",
        "\\brand() {A}",
        "\\brand(){A}",
        "\\brand{A}{B}",
        "\\brand{A} {B}",
        "\\brand{A}{B}",
        "\\newline ()",
        "\\newline()",
        "\\strong {A}",
        "\\strong{A}",

        "\\widget{A}\nNext.",
        "\\widget{A} -- note\nNext.",
        "\\widget{A} --[[note]]\nNext.",
        "\\widget{A} --[=[note]]\nNext.",
        "\\widget{A} --[=[note]=]\nNext.",
        "\\widget{A} --[=[note]=] tail\nNext.",
        "\\widget{A} --[=[note]=]\nNext.",
        "\\widget{A}\nNext.",
        "\\widget{A} --[[note\n]]\nNext.",
        "\\widget{A} --[[note\n]\nNext.",
        "\\widget{A} --[[note\n]]\nNext.",
        "\\widget{A} -- note\r\nNext.",
        "\\widget{A} -- note\rNext.",
        "some--[[note]]thing\n\nTail",
        "some--[=[note]]thing\n\nTail",
        "some--[=[note]=]thing\n\nTail",
        "some--[=note]=]thing\n\nTail",
        "some-\n-[=note]=]thing\n\nTail",
        "some-- note\nthing\n\nTail",
        "some\n-- note\nthing\n\nTail",
        "some\n\n-- note\nthing\n\nTail",
        "= A--[[\n]]B\nC",
        "= A--[[\n]=]B\nC",
        "= A--[=[\n]=]B\nC",
        "- A\n-- note\n- B",
        "- A\n-- note\n\n- B",
        "> A\n--\n--\n--\n> B",
        "Hello\n-- note\n\\thing()\nTail",
        "Hello\n-- note\nxthing()\nTail",
        "Hello\n-- note\n\\thing()\nTail",
        "- A\n-- note\n- B",
        "- A\n-- note\nx B",
        "> A\n-- note\n> B",
        "> A\n-- note\nx B",
    };
    const litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_token_stream *full_tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_syntax_tree *full = NULL;
    CHECK(litryn_source_create(a, texts[0], strlen(texts[0]), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &full_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &full) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
    for (size_t i = 1; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        const size_t old_length = strlen(texts[i - 1]);
        const size_t length = strlen(texts[i]);
        size_t prefix = 0;
        size_t suffix = 0;
        while (prefix < old_length && prefix < length && texts[i - 1][prefix] == texts[i][prefix])
        {
            ++prefix;
        }
        while (suffix < old_length - prefix && suffix < length - prefix &&
               texts[i - 1][old_length - suffix - 1] == texts[i][length - suffix - 1])
        {
            ++suffix;
        }
        const litryn_u64 revision = litryn_source_revision(source);
        const litryn_source_edit edit = {prefix, old_length - prefix - suffix, texts[i] + prefix,
                                         length - prefix - suffix};
        const litryn_text_change change = {prefix, edit.delete_length, edit.insert_length};
        const litryn_text_transition transition = {revision, revision + 1, old_length,
                                                   length,   &change,      1};
        CHECK(litryn_source_apply(source, revision, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(full_tokens, source, revision + 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(full, source, full_tokens, revision + 1) == LITRYN_OK);
        CHECK(test_syntax_check(tree, source, tokens, texts[i], length));
        CHECK(test_syntax_equal(tree, full));
        litryn_authored_result *incremental = NULL;
        litryn_authored_result *canonical = NULL;
        CHECK(litryn_authored_lower_full(a, source, tree, (litryn_source_id){1100}, &incremental) ==
              LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, source, full, (litryn_source_id){1100}, &canonical) ==
              LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_result_equal(incremental, canonical, &equal) == LITRYN_OK && equal);
        litryn_authored_result_destroy(incremental);
        litryn_authored_result_destroy(canonical);
        CHECK(litryn_source_compact(source, revision + 1) == LITRYN_OK);
    }
    litryn_syntax_tree_destroy(full);
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(full_tokens);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool multiline_recovery(void)
{
    static const struct
    {
        const char *before;
        const char *after;
        litryn_syntax_kind parent;
    } contexts[] = {
        {"\\example(", ",\n)", LITRYN_SYNTAX_POSITIONAL_ARGUMENT},
        {"\\example(1,", ",\n)", LITRYN_SYNTAX_POSITIONAL_ARGUMENT},
        {"\\example(width:", ",\n)", LITRYN_SYNTAX_BINDING},
        {"\\example(values: [", ",])", LITRYN_SYNTAX_SEQUENCE},
        {"\\example(values: (field:", ",))", LITRYN_SYNTAX_BINDING},
    };

    static const char *const newlines[] = {"\n", "\r\n", "\r"};
    static const char *const indentation[] = {"", "  ", "    "};
    bool valid = true;
    for (size_t c = 0; c < sizeof(contexts) / sizeof(contexts[0]); ++c)
    {
        for (size_t n = 0; n < 3; ++n)
        {
            for (size_t i = 0; i < 3; ++i)
            {
                /* Column-zero/equal-indent argument and sequence values reach restart
                 * with line_prefix still true, with or without a comment line before
                 * them; retain both to test distinct continuation paths. */
                for (size_t comment = 0; comment < 2; ++comment)
                {
                    char text[256];
                    const int count =
                        snprintf(text, sizeof(text), "  %s%s%s%s\\lua%s{return 1}%s",
                                 contexts[c].before, newlines[n], indentation[i],
                                 comment == 0 ? "" : "-- value\n", "", contexts[c].after);
                    CHECK(count > 0 && (size_t)count < sizeof(text));
                    valid = multiline_value(text, contexts[c].parent) && valid;
                    const revision_case test = {text, false, "LUA", 1, "return 1"};
                    valid = prefix_history(&test) && valid;
                }
            }
        }
    }
    valid = multiline_value("\\example(\n\\lua{return 1},\n)", LITRYN_SYNTAX_POSITIONAL_ARGUMENT) &&
            valid;
    valid = multiline_value("\\example(values: [\n\\lua{return 1},\n])", LITRYN_SYNTAX_SEQUENCE) &&
            valid;
    static const revision_case errors[] = {
        {"\\example(1\n\\lua{return 2}\n)", true, "LUA", 1, "return 2"},
        {"\\example(width: 1 + \\lua{return 2})", true, "BINARY", 1, "return 2"},
        {"\\example(\n\\lua-helper{x}", true, "LUA", 0, NULL},
        {"\\example(\n\\luatex{x}", true, "LUA", 0, NULL},
        {"\\example(\n\\package.lua{x}", true, "LUA", 0, NULL},
        {"\\example(1\n\\paragraph{Next}", true, "CONSTRUCT", 2, NULL},
        {"\\example(\n\\* )", true, "CONSTRUCT", 1, NULL},
        {"\\example(\n\\lua(x){return 1},)", true, "LUA", 1, "return 1"},
        {"\\example(\n\\lua(),)", true, "LUA", 1, NULL},
        {"\\example()\n{Text}", false, "STANDALONE_CONSTRUCT", 1, NULL},
        /* At the root each declaration is a statement, wherever it stands on its line. */
        {"\\style(a) \\style(b)\\page(p)", false, "STANDALONE_CONSTRUCT", 3, NULL},
        {"Words \\style(a) more", false, "STANDALONE_CONSTRUCT", 1, NULL},
        {"Words \\style(a) more", false, "PARAGRAPH", 2, NULL},
    };
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i)
    {
        valid = check_case(&errors[i]) && prefix_history(&errors[i]) && valid;
    }
    return valid;
}

/* Independent source ownership, including negative lookahead. */
static bool header_ownership(void)
{
    static const struct
    {
        const char *source;
        litryn_syntax_kind kind;
        size_t length, arguments;
    } cases[] = {
        {"\\newline text", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\newline()text", LITRYN_SYNTAX_NEWLINE, 10, 1},
        {"\\newline\n()text", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\newline ()text", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\newline\n\n()", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\newline\r\n \t\r\n()", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\newline(", LITRYN_SYNTAX_NEWLINE, 9, 1},
        {"\\newline\n(", LITRYN_SYNTAX_NEWLINE, 8, 0},
        {"\\brand text", LITRYN_SYNTAX_CONSTRUCT, 6, 0},
        {"\\brand() (2026)", LITRYN_SYNTAX_CONSTRUCT, 8, 1},
        {"\\brand (2026)", LITRYN_SYNTAX_CONSTRUCT, 6, 0},
        {"\\brand{A}", LITRYN_SYNTAX_CONSTRUCT, 9, 0},
        {"\\brand {A}", LITRYN_SYNTAX_CONSTRUCT, 10, 0},
        {"\\brand\n-- [header] \n{A}", LITRYN_SYNTAX_CONSTRUCT, 6, 0},
        {"\\brand --[[header]]\n{A}", LITRYN_SYNTAX_CONSTRUCT, 6, 0},
        {"\\strong(){A} tail", LITRYN_SYNTAX_STRONG, 12, 1},
        {"\\strong\n()\n{A} tail", LITRYN_SYNTAX_STRONG, 7, 0},
        {"\\strong {A}", LITRYN_SYNTAX_STRONG, 11, 0},
        {"\\strong() {A}", LITRYN_SYNTAX_STRONG, 13, 1},
        {"\\strong\n\n{A}", LITRYN_SYNTAX_STRONG, 7, 0},
        {"\\strong()\n\n{A}", LITRYN_SYNTAX_STRONG, 9, 1},
        {"\\strong\n\t", LITRYN_SYNTAX_STRONG, 7, 0},
    };

    for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); ++n)
    {
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_allocator a = litryn_allocator_system();
        const size_t length = strlen(cases[n].source);
        CHECK(litryn_source_create(a, cases[n].source, length, &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        bool found = false;
        size_t arguments = 0;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(tree, i, &node) == LITRYN_OK);
            if (node.kind == cases[n].kind && node.start == 0)
            {
                CHECK(node.length == cases[n].length);
                found = true;
            }
            arguments += node.kind == LITRYN_SYNTAX_ARGUMENTS;
        }
        CHECK(found && arguments == cases[n].arguments);
        CHECK(test_syntax_check(tree, source, tokens, cases[n].source, length));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

/* An edit next to a command keeps full-parse equality and leaves unrelated commands
 * reusable, whether the inserted opener attaches or stays prose (behind a
 * comment or blank line). This witness bounds the reparsed region as the surrounding
 * document grows: to 1001 copies of the pattern, or with `fewer` to 101. */
static bool suffix_locality(const char *pattern, const char *insert, bool fewer)
{
    char *text = NULL;
    const litryn_allocator a = litryn_allocator_system();
    /* Keep fixed neighbors on both sides, independent of unrelated owner count. */
    const size_t sizes[] = {1, 101, 1001};
    size_t first_work = 0;
    for (size_t n = 0; n < (fewer ? 2u : 3u); ++n)
    {
        const size_t count = sizes[n];
        const size_t width = strlen(pattern);
        const size_t length = (count + 2) * width;
        CHECK(litryn_allocate(a, length, 1, (void **)&text) == LITRYN_OK);
        for (size_t i = 0; i < count + 2; ++i)
        {
            memcpy(text + i * width, pattern, width);
        }
        const size_t at = (count / 2 + 1) * width + width - 3;
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_token_stream *full_tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        litryn_syntax_tree *full = NULL;
        CHECK(litryn_source_create(a, text, length, &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &full_tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &full) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        const size_t added = strlen(insert);
        const litryn_source_edit edit = {at, 1, insert, added};
        const litryn_text_change change = {at, 1, added};
        const litryn_text_transition transition = {1, 2, length, length - 1 + added, &change, 1};
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update(tree, source, tokens, &transition) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(full_tokens, source, 2) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(full, source, full_tokens, 2) == LITRYN_OK);
        CHECK(test_syntax_equal(tree, full));
        CHECK(!tree->stats.full_fallback && tree->stats.bytes < 4 * width);
        if (n == 0)
        {
            first_work = tree->stats.bytes;
        }
        printf("suffix locality unrelated=%zu owner_bytes=%zu reparsed_bytes=%zu fallback=%u\n",
               count - 1, width, tree->stats.bytes, (unsigned)tree->stats.full_fallback);
        CHECK(tree->stats.bytes == first_work);
        litryn_syntax_tree_destroy(full);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(full_tokens);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
        litryn_deallocate(a, text, length, 1);
    }
    return true;
}

/* A paragraph of many constructs, all on one line, asks at each where a line begins: what it
 * reads for that grows with the constructs, not with their number times the line. */
static bool construct_lines_linear(void)
{
    static const char pattern[] = "words \\footnote{A note of a few words.} and \\strong{more} ";
    const size_t width = sizeof(pattern) - 1;
    const litryn_allocator a = litryn_allocator_system();
    static const size_t counts[2] = {50, 400};
    for (size_t n = 0; n < 2; ++n)
    {
        char *text = NULL;
        const size_t length = counts[n] * width;
        CHECK(litryn_allocate(a, length, 1, (void **)&text) == LITRYN_OK);
        for (size_t i = 0; i < counts[n]; ++i)
        {
            memcpy(text + i * width, pattern, width);
        }
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        CHECK(litryn_source_create(a, text, length, &source) == LITRYN_OK &&
              litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
              litryn_syntax_tree_create(a, &tree) == LITRYN_OK &&
              litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK &&
              litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        printf("construct lines constructs=%zu bytes=%zu line_bytes=%zu\n", 2 * counts[n], length,
               tree->test_line_bytes);
        CHECK(tree->test_line_bytes >= counts[n] && tree->test_line_bytes <= 8 * counts[n]);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
        litryn_deallocate(a, text, length, 1);
    }
    return true;
}

static bool header_locality(void)
{
    CHECK(suffix_locality("\\brandx\n\n", "()", false));
    CHECK(suffix_locality("\\pair \t\r\n  x\n\n", "{B}", false));
    CHECK(suffix_locality("\\strong()\n  x\n\n", "{B}", false));
    CHECK(suffix_locality("\\pair{}x\n\n", "{B}", false));
    CHECK(suffix_locality("\\brand\n-- comment\nx\n\n", "()", false));
    CHECK(suffix_locality("\\component\n-- comment\nx\n\n", "()", false));
    CHECK(suffix_locality("\\slot\n-- comment\nx\n\n", "(body)", false));
    /* At the sanitizer size the patterns of 256 groups, whose full parse at 1001 copies is most
     * of this test's time, grow to 101 copies; the others still reach 1001 (docs/VALIDATION.md
     * "Sanitizer sizes"). */
    const bool reduced = test_size_reduced();
    const size_t groups[] = {1, 32, 256};
    const size_t gaps[] = {1, 100, 1000};
    for (size_t g = 0; g < 3; ++g)
        for (size_t n = 0; n < 3; ++n)
        {
            char pattern[4096];
            size_t used = 5;
            memcpy(pattern, "\\pair", used);
            for (size_t i = 0; i < groups[g]; ++i)
            {
                memcpy(pattern + used, "{}", 2);
                used += 2;
            }
            memcpy(pattern + used, " -- [", 5);
            used += 5;
            memset(pattern + used, 'a', gaps[n]);
            used += gaps[n];
            memcpy(pattern + used, "]\nx\n\n", 6);
            CHECK(suffix_locality(pattern, "{B}", reduced && groups[g] == 256));
        }
    return true;
}

/* Options touch the name. A braced body also attaches across horizontal
 * whitespace and one line ending, but never across a comment or blank line. */
static bool command_headers(void)
{
    const char *const names[] = {"space",  "newline", "blankline",       "strong", "emph",
                                 "strike", "unknown", "package.unknown", "lua",    "format"};
    const char *const gaps[] = {"",
                                " \t ",
                                "\n",
                                "\r\n  ",
                                "\r\t",
                                "\n -- [header]\n ",
                                "\n--header\n",
                                "\n--\n--\n--\n\t"};
    bool valid = true;
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n)
    {
        for (size_t g = 0; g < sizeof(gaps) / sizeof(gaps[0]); ++g)
        {
            for (size_t args = 0; args < 2; ++args)
            {
                char text[256];
                const char *body = n < 3 ? "" : n == 8 ? "{return '}'}" : "{A}";
                const int count =
                    snprintf(text, sizeof(text), "\\%s%s%s%s%s", names[n], args ? gaps[g] : "",
                             args ? "(\n\n)" : "", *body ? gaps[g] : "", body);
                CHECK(count > 0 && (size_t)count < sizeof(text));
                const bool options = args && g == 0;
                const bool attached = (!args || options) && g < 5;
                const bool requires_body = n >= 3 && n != 6 && n != 7;
                const revision_case item = {text, !attached && requires_body, "ARGUMENTS", options,
                                            n == 8 && attached ? "return '}'" : NULL};
                valid = check_case(&item) && prefix_history(&item) && valid;
            }
        }
    }
    static const revision_case barriers[] = {
        {"\\newline\n\n()", false, "ARGUMENTS", 0, NULL},
        {"\\newline\r\n \t\r\n()", false, "ARGUMENTS", 0, NULL},
        {"\\space\r\t\r()", false, "ARGUMENTS", 0, NULL},
        {"\\strong\n\n{A}", true, "STRONG", 1, NULL},
        {"\\emph()\r\n \r\n{A}", true, "EMPHASIS", 1, NULL},
        {"\\newline(", true, "ARGUMENTS", 1, NULL},
        {"\\newline\n(", false, "ARGUMENTS", 0, NULL},
        {"\\strong(weight: 2){A}", true, "STRONG", 1, NULL},
        {"\\strong\n(weight: 2)\n{A}", true, "ARGUMENTS", 0, NULL},
        {"\\strong {A}", false, "STRONG", 1, NULL},
        {"\\strong() \t\r\n  {A}", false, "STRONG", 1, NULL},
        {"\\emph\t\r {A}", false, "EMPHASIS", 1, NULL},
        {"\\strong [[A]]", true, "STRONG", 1, NULL},
        {"\\strong\n-- note\n{A}", true, "STRONG", 1, NULL},
        {"\\space(1)", true, "SPACE", 1, NULL},
        {"\\space\n(1)", false, "SPACE", 1, NULL},
        {"\\newline(){A}", true, "SPACE", 1, NULL},
        {"\\newline()\n{A}", true, "SPACE", 1, NULL},
        {"\\brand() (2026)", false, "ARGUMENTS", 1, NULL},
        {"\\brand (2026)", false, "ARGUMENTS", 0, NULL},
        {"A\\newline (Aside)", false, "ARGUMENTS", 0, NULL},
        {"A\\newline()(Aside)", false, "ARGUMENTS", 1, NULL},
        {"\\blanklineTest \\newlinetest \\stronger", false, "ARGUMENTS", 0, NULL},
        {"= \\strong{A}", false, "STRONG", 1, NULL},
        {"= \\strong\n{A}", false, "STRONG", 1, NULL},
        {"- \\newline()", false, "ARGUMENTS", 1, NULL},
        {"- \\newline\n()", false, "ARGUMENTS", 0, NULL},
        {"> \\newline()", false, "ARGUMENTS", 1, NULL},
        {"> \\newline\n()", false, "ARGUMENTS", 0, NULL},
    };
    for (size_t i = 0; i < sizeof(barriers) / sizeof(barriers[0]); ++i)
    {
        valid = check_case(&barriers[i]) && prefix_history(&barriers[i]) && valid;
    }
    return valid;
}

/* A text command that takes one body (LANGUAGE §12 "Bodies") is incomplete without it, its opening
 * brace missing where its name or its options end; named as a value it needs none, and a command a
 * document may declare says for itself whether it takes one. */
static bool bodies_are_asked_for(void)
{
    static const char *const names[] = {
        "strong", "emph",     "strike",   "underline", "format",      "color",   "nobreak",
        "block",  "quote",    "title",    "author",    "heading",     "link",    "verb",
        "list",   "verbatim", "equation", "item",      "figure",      "caption", "table",
        "row",    "cell",     "footnote", "endnote",   "\\undeclared"};
    bool valid = true;
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n)
    {
        const bool declared = names[n][0] != '\\';
        const char *const name = names[n] + !declared;
        char text[64];
        CHECK(snprintf(text, sizeof(text), "Text \\%s, text.", name) > 0);
        /* A compact command's body is there with neither of its braces. */
        const size_t missing = !declared ? 0u : n < 4 ? 2u : 1u;
        const revision_case bare = {text, declared, "MISSING", missing, NULL};
        valid = check_case(&bare) && prefix_history(&bare) && valid;
        CHECK(snprintf(text, sizeof(text), "\\%s{text}", name) > 0);
        const revision_case whole = {text, false, "MISSING", 0, NULL};
        valid = check_case(&whole) && prefix_history(&whole) && valid;
        CHECK(snprintf(text, sizeof(text), "\\style(for: \\%s, weight: 700)", name) > 0);
        const revision_case named = {text, false, "MISSING", 0, NULL};
        valid = check_case(&named) && prefix_history(&named) && valid;
    }
    return valid;
}

static bool content_argument_ownership(void)
{
    static const struct
    {
        const char *source;
        size_t start, length, inputs, options;
    } rows[] = {
        {"\\pair", 0, 5, 0, 0},
        {"\\pair()", 0, 7, 0, 1},
        {"\\pair \t\r\n  {A}", 0, 14, 1, 0},
        {"\\pair()\n{A}", 0, 11, 1, 1},
        {"\\pair() \t\n \n{A}", 0, 7, 0, 1},
        {"\\pair \t\n  [[A]]", 0, 5, 0, 0},
        {"\\pair\n-- note\n{A}", 0, 5, 0, 0},
        {"\\pair{}{B}", 0, 7, 1, 0}, /* One body; {B} is text. */
        {"\\pair(){}{} ", 0, 9, 1, 1},
        {"\\pair{A}\n\n{B}", 0, 8, 1, 0},
        {"\\pair{A}\r\n \t\r\n{B}", 0, 8, 1, 0},
        {"\\pair{A}\r\t\r{B}", 0, 8, 1, 0},
        {"\\pair{A}, {B}", 0, 8, 1, 0},
        {"\\pair{A} text {B}", 0, 8, 1, 0},
        {"\\pair{A}(note){B}", 0, 8, 1, 0},
        {"\\pair{A}\\{literal\\}", 0, 8, 1, 0},
        {"\\pair{A} -- note\nNext.", 0, 8, 1, 0},
        {"= \\pair{A}{B}", 2, 8, 1, 0},
        {"- \\pair{A}{B}", 2, 8, 1, 0},
        {"> \\pair{A}{B}", 2, 8, 1, 0},
        {"= \\pair{A}\n{B}", 2, 8, 1, 0},
        {"\\pair{A} {B}", 0, 8, 1, 0},
    };

    const char *gaps[] = {"",   " \t",         "\n",           "\r\n",
                          "\r", "\n-- note\n", "\n--\n--\n--", "\n -- ==[ ]] ]=] ]==\n "};
    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]) + sizeof(gaps) / sizeof(gaps[0]); ++r)
    {
        char source_text[128];
        size_t start;
        size_t extent;
        size_t inputs;
        size_t options;
        if (r < sizeof(rows) / sizeof(rows[0]))
        {
            snprintf(source_text, sizeof(source_text), "%s", rows[r].source);
            start = rows[r].start;
            extent = rows[r].length;
            inputs = rows[r].inputs;
            options = rows[r].options;
        }
        else
        {
            snprintf(source_text, sizeof(source_text), "\\pair{A}%s{B}",
                     gaps[r - sizeof(rows) / sizeof(rows[0])]);
            /* Attached or not, {B} is never a second input. */
            start = 0;
            extent = 8;
            inputs = 1;
            options = 0;
        }
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        const litryn_allocator a = litryn_allocator_system();
        CHECK(litryn_source_create(a, source_text, strlen(source_text), &source) == LITRYN_OK);
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &tree) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(tree, source, tokens, 1) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(tree); ++i)
        {
            litryn_syntax_node_info info;
            CHECK(litryn_syntax_tree_node(tree, i, &info) == LITRYN_OK);
            if (info.kind != LITRYN_SYNTAX_CONSTRUCT || info.start != start)
                continue;
            if (info.length != extent)
                fprintf(stderr, "input extent row=%zu actual=%zu expected=%zu\n", r, info.length,
                        extent);
            CHECK(info.length == extent);
            size_t child;
            size_t actual_inputs = 0;
            size_t actual_options = 0;
            CHECK(litryn_syntax_tree_first_child(tree, i, &child) == LITRYN_OK);
            while (child != LITRYN_SYNTAX_NONE)
            {
                CHECK(litryn_syntax_tree_node(tree, child, &info) == LITRYN_OK);
                actual_inputs += info.kind == LITRYN_SYNTAX_CONTENT;
                actual_options += info.kind == LITRYN_SYNTAX_ARGUMENTS;
                CHECK(litryn_syntax_tree_next_sibling(tree, child, &child) == LITRYN_OK);
            }
            CHECK(actual_inputs == inputs && actual_options == options);
            found = true;
        }
        CHECK(found && test_syntax_check(tree, source, tokens, source_text, strlen(source_text)));
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
    }
    return true;
}

int main(void)
{
    static const revision_case cases[] = {
        /* An inline body ends before its paragraph's blank line: its closer is missing there, and
         * the later `}` is stray (FRONTEND "Unclosed inline bodies"). */
        {"Before\n\\strong{A.\n\nB.} after.", true, "STRONG", 1, NULL},
        {"\\format{Text}", false, "CONSTRUCT", 1, NULL},
        {"\\format{A}{B}", false, "CONTENT", 2, NULL}, /* One body; {B} is text. */
        {"\\format", true, "MISSING", 1, NULL},
        {"before \\format{a\n\nb} after", true, "CONTENT", 1, NULL},
        {"\\format{a\n\nb}", true, "CONTENT", 1, NULL},
        {"\\component", false, "CONSTRUCT", 1, NULL},
        {"\\component(title: {T}){A}{B}", true, "CONTENT", 3, NULL}, /* CONTENT_VALUE */
        {"\\slot(body)\n-- note\nNext.", false, "STANDALONE_CONSTRUCT", 1, NULL},
        {"\\slot(name: \"body\"){A}{B}", false, "CONTENT", 2, NULL},
        {"\\component(){A}{B}", false, "CONTENT", 2, NULL},
        {"\\component\n--note\n()\n-- =[gap]= \n{A}{B}", false, "ARGUMENTS", 0, NULL},
        {"\\vendor.component{A}{B}", false, "CONTENT", 2, NULL},
        {"\\pair{A}{B}", false, "CONTENT", 2, NULL},
        {"\\pair(){}{}{}", false, "CONTENT", 3, NULL},
        {"\\pair(label: {Caption}){A}{B}", true, "CONTENT", 3, NULL},
        {"\\pair{\\strong{A}}{B}", false, "CONTENT", 2, NULL},
        {"\\pair{A}(note){B}", false, "CONTENT", 2, NULL},
        {"\\pair{A}\\{literal\\}", false, "CONTENT", 1, NULL},
        {"\\pair{A}{", true, "CONTENT", 2, NULL},
        {"\\pair{A}{B", true, "CONTENT", 2, NULL},
        {"\\strong{A}{B}", false, "CONTENT", 1, NULL}, /* Its body is compact. */
        {"\\document{A}{B}", true, "CONTENT", 2, NULL},
        {"\\strong{{A}{B}}", true, "STRONG", 1, NULL}, /* Two bare groups in its text. */
        {"\\x{a {b} c}", true, "CONTENT", 2, NULL},    /* BARE_GROUP in text. */
        {"\\x{\\pair{A}{B}}", true, "CONTENT", 3, NULL},
        {"\\x{a \\{b\\} c}", false, "CONTENT", 1, NULL},
        {"\\package.lua{A}{B}", false, "CONTENT", 2, NULL},
        {"\\lua{return 1}{Text}", false, "CONTENT", 1, "return 1"},
        {"\\lua{return 1}\n\n{Text}", false, "CONTENT", 1, "return 1"},
        {"\\function{Some content}", false, "CONSTRUCT", 1, NULL},
        {"\\script{Some content}", false, "CONSTRUCT", 1, NULL},
        {"a := b", false, "RAW_CONTENT", 1, NULL},
        {"\\x(v: \":=\")", false, "STRING", 1, NULL},
        {"pre\\format(font-weight: 700){fix}es", false, "CONSTRUCT", 1, NULL},
        {"\\paragraph{}", false, "CONTENT", 1, NULL},
        {"\\_ literal underscore", false, "PROSE_ESCAPE", 1, NULL},
        {"\\component _hidden(body: Content){}", false, "ARGUMENTS", 0, NULL},
        {"\\lua{return '\\\n}' }\n\nAfter", false, "PARAGRAPH", 1, "return '\\\n}' "},
        {"\\lua{return 4 // 2}\n\nAfter", false, "PARAGRAPH", 1, "return 4 // 2"},

        {"\\paragraph(){}", false, "ARGUMENTS", 1, NULL},
        {"\\future.box(title: {Title}){a\\format{b}c}", true, "CONTENT", 3, NULL},
        {"\\br()text", false, "ARGUMENTS", 1, NULL},
        {"\\brtext", false, "ARGUMENTS", 0, NULL},
        {"\\br{A}{B}", false, "CONTENT", 2, NULL},
        {"\\br{\\br{A}}{B}", false, "CONSTRUCT", 2, NULL},
        {"\\br\n-- [note]\n{A}{B}", false, "CONTENT", 2, NULL},
        {"\\br\n-- note\nFollowing text.", false, "STANDALONE_CONSTRUCT", 1, NULL},
        /* In code a mid-line -- is a comment, so the command stands alone; in
         * text it is prose, so the command is not alone on its line. */
        {"\\br -- note\nFollowing text.", false, "STANDALONE_CONSTRUCT", 1, NULL},
        /* Only the \story itself stands alone. */
        {"\\story{\\br -- note\nFollowing text.}", false, "STANDALONE_CONSTRUCT", 1, NULL},
        {"\\story{Before \\br -- note\nFollowing text.}", false, "STANDALONE_CONSTRUCT", 1, NULL},
        {"\\br(", true, "CONSTRUCT", 1, NULL},
        {"\\br{A}{", true, "CONTENT", 2, NULL},
        {"C:\\\\tmp\\\\file", false, "PROSE_ESCAPE", 2, NULL},
        {"@old[text] 1 + 2", false, "CONSTRUCT", 0, NULL},
        {"\\\\format\\{hello\\} \\[literal\\]", false, "PROSE_ESCAPE", 5, NULL},
        {"\\x(width: 10cm + 2mm)", false, "BINARY", 1, NULL},
        {"\\x(width: (10cm + 2mm) / 2)", false, "BINARY", 2, NULL},
        {"\\x(a: [], b: (), c: [1], d: (1 + 2))", false, "GROUP", 1, NULL},
        {"\\x(a: 0.01cm * -2 + +3%)", false, "BINARY", 2, NULL},
        {"\\x(a := 1)", true, "BINDING", 1, NULL},
        {"\\x(a: x + 1)", false, "SYMBOL", 1, NULL},
        /* `auto` is an ordinary name; strings escape only \" \\ \n \t and \u{…}. */
        {"\\x(a: auto)", false, "SYMBOL", 1, NULL},
        {"\\x(s: \"a\\rb\")", true, "STRING", 1, NULL},
        {"\\x(s: \"a\\0b\")", true, "STRING", 1, NULL},
        {"\\x(n: 1e3)", false, "QUANTITY", 1, NULL},
        {"\\x(a: 1 % 2)", true, "BINARY", 0, NULL},
        {"\\x(a: (one))", true, "GROUP", 0, NULL},
        {"\\x(a: 1 +)", true, "BINARY", 1, NULL},
        {"\\package.lua{Text}", false, "CONTENT", 1, NULL},
        {"\\lua{return { a = { 1, 2 }, text = \"}\" }}", false, "LUA", 1,
         "return { a = { 1, 2 }, text = \"}\" }"},
        {"\\x(width: \\lua(){ return units.cm(10) })", false, "LUA", 1, " return units.cm(10) "},
        {"\\lua{local a = '}'; -- }\nreturn a}", false, "LUA", 1, "local a = '}'; -- }\nreturn a"},
        {"\\lua{--[==[ } ]=] ]==]\nreturn [=[ } ]] ]=]}", false, "LUA", 1,
         "--[==[ } ]=] ]==]\nreturn [=[ } ]] ]=]"},
        {"\\lua{ return \"\\\"}\\\\\\z\r\n x\" }", false, "LUA", 1,
         " return \"\\\"}\\\\\\z\r\n x\" "},
        {"\\lua{return [=[\\format{X} @name[Y] :=]=]}", false, "LUA", 1,
         "return [=[\\format{X} @name[Y] :=]=]"},
        {"\\lua{x = {1}", true, "LUA", 1, "x = {1}"},
        {"\\lua{--[=[ }\n\\paragraph{owned}", true, "LUA", 1, "--[=[ }\n\\paragraph{owned}"},
        {"\\lua{return \"unfinished\n}\n\nAfter", true, "PARAGRAPH", 1, "return \"unfinished\n"},
        {"\\lua(x){return 1}", true, "LUA", 1, "return 1"},
        {"\\warning(body: Content){\\box{\\slot(body)}}", false, "CONSTRUCT", 3, NULL},
    };
    bool valid = content_argument_ownership() && construct_lines_linear() && header_locality() &&
                 header_ownership() && command_headers() && bodies_are_asked_for() &&
                 multiline_recovery() && interior_history() && invalid_equals_values();
    valid = valid && strcmp(litryn_authored_kind_name(LITRYN_AUTHORED_LUA), "Lua") == 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        valid = check_case(&cases[i]) && prefix_history(&cases[i]) && valid;
    }
    return valid ? 0 : 1;
}
