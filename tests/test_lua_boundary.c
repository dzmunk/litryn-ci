#include "lua_cases.h"
#include "test.h"
#include "test_syntax_check.h"
#include <string.h>

/* A \\lua setup and a \\command body share one Lua boundary: the prefix is everything up to
 * and including the opening brace. */
static bool check_body(const char *prefix, const char *payload, bool complete, bool error,
                       bool histories)
{
    char text[16384];
    const size_t open = strlen(prefix);
    const size_t payload_length = strlen(payload);
    CHECK(open + payload_length + 32 < sizeof(text));
    memcpy(text, prefix, open);
    memcpy(text + open, payload, payload_length);
    size_t length = open + payload_length;
    if (complete)
    {
        const char suffix[] = "}\n\n\\paragraph{Next}";
        memcpy(text + length, suffix, sizeof(suffix));
        length += sizeof(suffix) - 1;
    }
    text[length] = '\0';
    const litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_token_stream *full_tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_syntax_tree *full = NULL;
    CHECK(litryn_source_create(a, histories ? NULL : text, histories ? 0 : length, &source) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &full_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &full) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK);
    if (histories)
        for (size_t i = 0; i < length; ++i)
        {
            const litryn_u64 rev = litryn_source_revision(source);
            litryn_source_edit edit = {.start = i, .insert = text + i, .insert_length = 1};
            const litryn_text_change change = {i, 0, 1};
            const litryn_text_transition transition = {rev, rev + 1, i, i + 1, &change, 1};
            CHECK(litryn_source_apply(source, rev, &edit, 1) == LITRYN_OK);
            CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
            CHECK(litryn_syntax_tree_update(syntax, source, tokens, &transition) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(full_tokens, source, rev + 1) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(full, source, full_tokens, rev + 1) == LITRYN_OK);
            CHECK(test_syntax_equal(syntax, full));
            CHECK(test_syntax_check(syntax, source, tokens, text, i + 1));
            if (i % 5 == 0)
                CHECK(litryn_source_compact(source, rev + 1) == LITRYN_OK);
        }
    CHECK((litryn_syntax_tree_diagnostic_count(syntax) != 0) == error);
    size_t payloads = 0;
    bool following = !complete;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(syntax); ++i)
    {
        litryn_syntax_node_info n;
        CHECK(litryn_syntax_tree_node(syntax, i, &n) == LITRYN_OK);
        if (n.kind == LITRYN_SYNTAX_LUA_PAYLOAD)
        {
            CHECK(n.start == open && n.length == payload_length);
            ++payloads;
        }
        if (n.kind == LITRYN_SYNTAX_LUA_BODY)
            CHECK(n.start == open - 1 && n.length == payload_length + (complete ? 2u : 1u));
        if (n.kind == LITRYN_SYNTAX_CONSTRUCT && n.start == open + payload_length + 3)
            following = true;
    }
    CHECK(payloads == 1 && following && test_syntax_check(syntax, source, tokens, text, length));
    if (histories)
        for (size_t i = length; i != 0; --i)
        {
            const litryn_u64 rev = litryn_source_revision(source);
            const litryn_source_edit edit = {.start = i - 1, .delete_length = 1};
            const litryn_text_change change = {i - 1, 1, 0};
            const litryn_text_transition transition = {rev, rev + 1, i, i - 1, &change, 1};
            CHECK(litryn_source_apply(source, rev, &edit, 1) == LITRYN_OK);
            CHECK(litryn_token_stream_update(tokens, source, &transition) == LITRYN_OK);
            CHECK(litryn_syntax_tree_update(syntax, source, tokens, &transition) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(full_tokens, source, rev + 1) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(full, source, full_tokens, rev + 1) == LITRYN_OK);
            CHECK(test_syntax_equal(syntax, full) &&
                  test_syntax_check(syntax, source, tokens, text, i - 1));
        }
    litryn_syntax_tree_destroy(full);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(full_tokens);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static const char *const prefixes[] = {"\\lua{", "\\command(f, inputs: (n: 1), takes: inline){"};

static bool check_payload(const char *payload, bool complete, bool error, bool histories)
{
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i)
    {
        CHECK(check_body(prefixes[i], payload, complete, error, histories));
    }
    return true;
}

/* A native value function has no body: the next declaration is not swallowed. */
static bool bodiless_command(void)
{
    const char text[] = "\\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)\n"
                        "\\story(s, through: []){Text}\n";
    const litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    CHECK(litryn_source_create(a, text, sizeof(text) - 1, &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_diagnostic_count(syntax) == 0);
    size_t bodies = 0, story = 0;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(syntax); ++i)
    {
        litryn_syntax_node_info n;
        CHECK(litryn_syntax_tree_node(syntax, i, &n) == LITRYN_OK);
        bodies += n.kind == LITRYN_SYNTAX_LUA_BODY;
        story += n.kind == LITRYN_SYNTAX_CONSTRUCT &&
                 n.start == (size_t)(strstr(text, "\\story(") - text);
    }
    CHECK(bodies == 0 && story == 1 &&
          test_syntax_check(syntax, source, tokens, text, strlen(text)));
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

static bool corpus(void)
{
    for (size_t i = 0; i < sizeof(lua_valid_payloads) / sizeof(lua_valid_payloads[0]); ++i)
    {
        CHECK(check_payload(lua_valid_payloads[i], true, false, false));
        CHECK(check_payload(lua_valid_payloads[i], true, false, true));
    }
    CHECK(check_payload("\n# ", true, false, true));
    CHECK(check_payload(" # ", true, false, true));
    const char *unfinished[] = {"# }",     "\xef\xbb\xbf# }", "return '}",      "return [==[ } ]=]",
                                "--[=[ }", "return {x=1}",    "return '\\z\n }"};
    for (size_t i = 0; i < sizeof(unfinished) / sizeof(unfinished[0]); ++i)
        CHECK(check_payload(unfinished[i], false, true, true));
    /* Invalid escapes remain opaque; compilation, not boundary scanning, rejects them. */
    CHECK(check_payload("return '\\q}'", true, false, true));
    for (size_t level = 1; level <= 1024; level *= 32)
    {
        char payload[8192];
        size_t at = 0;
        memcpy(payload, "return [", 8);
        at = 8;
        memset(payload + at, '=', level);
        at += level;
        payload[at++] = '[';
        payload[at++] = '}';
        payload[at++] = ']';
        memset(payload + at, '=', level - 1);
        at += level - 1;
        payload[at++] = ']';
        payload[at++] = ']';
        memset(payload + at, '=', level);
        at += level;
        payload[at++] = ']';
        payload[at] = '\0';
        CHECK(check_payload(payload, true, false, false));
        printf("Lua boundary long level=%zu payload_bytes=%zu\n", level, at);
    }
    puts("PASS: Lua boundary of \\lua and \\command bodies: ownership, trailing source, fragmented "
         "prefixes and erasure (no VM)");
    return true;
}

int main(void)
{
    return corpus() && bodiless_command() ? 0 : 1;
}
