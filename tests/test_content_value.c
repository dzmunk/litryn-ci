#include "content_checks.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include <stdint.h>

static litryn_content_limits limits(void)
{
    return (litryn_content_limits){.storage_bytes = 32 * 1024 * 1024,
                                   .nodes = 40000,
                                   .edges = 80000,
                                   .text_bytes = 100000,
                                   .depth = 30000};
}

static bool build_hello(litryn_allocator allocator, litryn_content_value **out)
{
    litryn_content_builder *b = NULL;
    CHECK(litryn_content_builder_create(
              allocator, limits(), (litryn_content_generator){.identity = 73}, &b) == LITRYN_OK);
    litryn_content_outcome o;
    litryn_content_handle parts[2];
    litryn_content_handle word;
    litryn_content_handle root;
    CHECK(litryn_content_text(b, (const unsigned char *)"Hello, ", 7, &o, &parts[0]) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_text(b, (const unsigned char *)"Litryn!", 7, &o, &word) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STRONG, word, NULL, 0, &o, &parts[1]) ==
              LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_sequence(b, parts, 2, &o, &root) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(b, root, &o, out) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    return true;
}

static bool values(void)
{
    litryn_content_value *v = NULL;
    CHECK(build_hello(litryn_allocator_system(), &v));
    CHECK(content_hello(v, false));
    litryn_content_handle h = litryn_content_root(v);
    litryn_content_handle bad = h;
    bad.index = SIZE_MAX;
    litryn_content_node sentinel = {.identity = 999};
    litryn_content_node n = sentinel;
    CHECK(litryn_content_inspect(v, bad, &n) == LITRYN_ERROR_INVALID_ARGUMENT && n.identity == 999);
    CHECK(litryn_content_child(v, h, 2, &bad) == LITRYN_ERROR_INVALID_ARGUMENT &&
          bad.index == SIZE_MAX);
    const unsigned char *bytes = (const unsigned char *)(uintptr_t)1;
    size_t length = 77;
    CHECK(litryn_content_bytes(v, h, &bytes, &length) == LITRYN_ERROR_INVALID_ARGUMENT &&
          length == 77 && bytes == (const unsigned char *)(uintptr_t)1);
    litryn_content_destroy(v);
    litryn_content_builder *b = NULL;
    litryn_content_builder *foreign = NULL;
    CHECK(litryn_content_builder_create(litryn_allocator_system(), limits(),
                                        (litryn_content_generator){0}, &b) == LITRYN_OK);
    CHECK(litryn_content_builder_create(litryn_allocator_system(), limits(),
                                        (litryn_content_generator){0}, &foreign) == LITRYN_OK);
    litryn_content_outcome o = LITRYN_CONTENT_BUILT;
    /* A NUL is a character, though none of text: it is marked where the text is set. */
    const unsigned char literal[] =
        "\\strong{literal} -- note\r\n\t\" e\xcc\x81 \xf0\x9f\x98\x80\0";
    CHECK(litryn_content_text(b, literal, sizeof(literal) - 1, &o, &h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    bad = (litryn_content_handle){foreign, h.index};
    CHECK(litryn_content_sequence(b, &h, SIZE_MAX, &o, &bad) == LITRYN_ERROR_INVALID_ARGUMENT &&
          bad.owner == foreign);
    CHECK(litryn_content_sequence(b, &bad, 1, &o, &bad) == LITRYN_ERROR_INVALID_ARGUMENT &&
          bad.owner == foreign);
    const unsigned char invalid[][4] = {
        {0xc0, 0xaf}, {0xed, 0xa0, 0x80}, {0xf4, 0x90, 0x80, 0x80}, {0xe2}};
    const size_t lengths[] = {2, 3, 4, 1};
    for (size_t i = 0; i < 4; ++i)
        CHECK(litryn_content_text(b, invalid[i], lengths[i], &o, &bad) == LITRYN_OK &&
              o == LITRYN_CONTENT_INVALID_TEXT && bad.owner == foreign);
    litryn_content_property props[] = {
        {.kind = LITRYN_PRESENTATION_FAMILY, .as.text = {(const unsigned char *)"Tést", 5}},
        {.kind = LITRYN_PRESENTATION_SIZE,
         .as.size = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {{1, 12, false}, {1, 2, false}}}},
        {.kind = LITRYN_PRESENTATION_LANGUAGE, .as.text = {(const unsigned char *)"EN-gb", 5}},
        {.kind = LITRYN_PRESENTATION_STRONG, .as.choice = 400},
        {.kind = LITRYN_PRESENTATION_EMPHASIS, .as.choice = LITRYN_CONTENT_ITALIC}};
    litryn_content_handle style;
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, props, 5, &o, &style) ==
              LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(b, style, &o, &v) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    for (size_t i = 0; i < 5; ++i)
    {
        litryn_content_property p;
        CHECK(litryn_content_property_at(v, litryn_content_root(v), i, &p) == LITRYN_OK &&
              p.kind == props[i].kind);
        if (i == 0)
            CHECK(memcmp(p.as.text.data, "Tést", 5) == 0);
        if (i == 1)
            CHECK(p.as.size.as.length.absolute.numerator == 1 &&
                  p.as.size.as.length.absolute.denominator == 12 &&
                  p.as.size.as.length.em.numerator == 1 && p.as.size.as.length.em.denominator == 2);
        if (i == 2)
            CHECK(memcmp(p.as.text.data, "en-gb", 5) == 0);
        if (i == 3)
            CHECK(p.as.choice == 400);
        if (i == 4)
            CHECK(p.as.choice == LITRYN_CONTENT_ITALIC);
    }
    CHECK(litryn_content_child(v, litryn_content_root(v), 0, &h) == LITRYN_OK &&
          content_text_is(v, h, literal, sizeof(literal) - 1));
    litryn_content_destroy(v);
    h = style;
    props[1] = props[0];
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, props, 2, &o, &bad) ==
              LITRYN_OK &&
          o == LITRYN_CONTENT_INVALID_INPUT);
    props[0].kind = (litryn_presentation_property)99;
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, props, 1, &o, &bad) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    props[0] = (litryn_content_property){.kind = LITRYN_PRESENTATION_SIZE,
                                         .as.size = {.kind = LITRYN_QUANTITY_LENGTH}};
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, props, 1, &o, &bad) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_content_builder_destroy(foreign);
    litryn_content_builder_destroy(b);
    puts("PASS: C Content exact structure, literal bytes, typed properties and checked inspection");
    return true;
}

static bool depth_sharing(void)
{
    test_allocator_state state = {0};
    litryn_content_builder *b = NULL;
    CHECK(litryn_content_builder_create(test_allocator_make(&state), limits(),
                                        (litryn_content_generator){0}, &b) == LITRYN_OK);
    litryn_content_handle h;
    litryn_content_handle discarded;
    litryn_content_outcome o;
    CHECK(litryn_content_text(b, (const unsigned char *)"discarded", 9, &o, &discarded) ==
          LITRYN_OK);
    CHECK(litryn_content_sequence(b, NULL, 0, &o, &h) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    for (size_t i = 0; i < 20000; ++i)
    {
        const litryn_content_handle children[] = {h, h};
        CHECK(litryn_content_sequence(b, children, 2, &o, &h) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
    }
    litryn_content_value *v = NULL;
    CHECK(litryn_content_finish(b, h, &o, &v) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_work work;
    CHECK(litryn_content_builder_work(b, &work) == LITRYN_OK && work.nodes == 20002 &&
          work.finalized_nodes == 20001 && work.finalized_edges == 40000 &&
          work.finalized_bytes == 0);
    litryn_content_builder_destroy(b);
    h = litryn_content_root(v);
    /* Inspect only one bounded path through an exponentially expanded DAG. */
    for (size_t i = 0; i < 20000; ++i)
    {
        litryn_content_handle left;
        litryn_content_handle right;
        CHECK(litryn_content_child(v, h, 0, &left) == LITRYN_OK &&
              litryn_content_child(v, h, 1, &right) == LITRYN_OK && left.index == right.index);
        h = left;
    }
    litryn_content_node n;
    CHECK(litryn_content_inspect(v, h, &n) == LITRYN_OK && n.kind == LITRYN_CONTENT_SEQUENCE &&
          n.child_count == 0);
    litryn_content_destroy(v);
    CHECK(state.live_count == 0 && !state.metadata_error);
    printf("PASS: Content DAG nodes=%zu edges=%zu depth=%zu allocations=%zu peak=%zu; no "
           "occurrence expansion\n",
           work.finalized_nodes, work.finalized_edges, work.depth, work.allocations,
           work.peak_bytes);
    return true;
}

static litryn_result failure_build(litryn_allocator a, litryn_content_value **out,
                                   litryn_content_outcome *o)
{
    litryn_content_builder *b = NULL;
    litryn_result status =
        litryn_content_builder_create(a, limits(), (litryn_content_generator){0}, &b);
    litryn_content_handle h;
    litryn_content_property p = {.kind = LITRYN_PRESENTATION_LANGUAGE,
                                 .as.text = {(const unsigned char *)"EN-gb", 5}};
    if (status == LITRYN_OK)
        status = litryn_content_text(b, (const unsigned char *)"hello", 5, o, &h);
    for (size_t i = 0; i < 40 && status == LITRYN_OK && *o == LITRYN_CONTENT_BUILT; ++i)
        status = litryn_content_presentation(b, LITRYN_CONTENT_STYLE, h, &p, 1, o, &h);
    if (status == LITRYN_OK && *o == LITRYN_CONTENT_BUILT)
        status = litryn_content_finish(b, h, o, out);
    litryn_content_builder_destroy(b);
    return status;
}

static bool failures(void)
{
    test_allocator_state state = {0};
    litryn_allocator a = test_allocator_make(&state);
    litryn_content_value *v = NULL;
    litryn_content_outcome o = LITRYN_CONTENT_BUILT;
    CHECK(failure_build(a, &v, &o) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    size_t attempts = state.attempts;
    litryn_content_destroy(v);
    for (size_t i = 1; i <= attempts; ++i)
    {
        state = (test_allocator_state){.fail_on_attempt = i};
        v = (litryn_content_value *)(uintptr_t)1;
        CHECK(failure_build(a, &v, &o) == LITRYN_ERROR_OUT_OF_MEMORY &&
              v == (litryn_content_value *)(uintptr_t)1);
        CHECK(state.live_count == 0 && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(failure_build(a, &v, &o) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
        litryn_content_node n;
        CHECK(litryn_content_inspect(v, litryn_content_root(v), &n) == LITRYN_OK &&
              n.kind == LITRYN_CONTENT_STYLE && n.child_count == 1);
        litryn_content_destroy(v);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    for (size_t which = 0; which < 5; ++which)
    {
        litryn_content_limits l = limits();
        if (which == 0)
            l.nodes = 1;
        if (which == 1)
            l.edges = 1;
        if (which == 2)
            l.text_bytes = 1;
        if (which == 3)
            l.depth = 1;
        if (which == 4)
            l.storage_bytes = 1024;
        litryn_content_builder *b = NULL;
        CHECK(litryn_content_builder_create(a, l, (litryn_content_generator){0}, &b) == LITRYN_OK);
        litryn_content_handle h;
        litryn_content_handle sentinel = {NULL, 123};
        CHECK(litryn_content_sequence(b, NULL, 0, &o, &h) == LITRYN_OK);
        if (which == 4)
        {
            /* Node/header sizes differ on wasm32: fill the byte cap without
             * assuming that the first node allocation must exhaust it. */
            for (size_t i = 0; i < 64 && o == LITRYN_CONTENT_BUILT; ++i)
                CHECK(litryn_content_sequence(b, NULL, 0, &o, &h) == LITRYN_OK);
            CHECK(o == LITRYN_CONTENT_STORAGE_LIMIT);
        }
        else if (which == 2)
            CHECK(litryn_content_text(b, (const unsigned char *)"xx", 2, &o, &sentinel) ==
                      LITRYN_OK &&
                  o == LITRYN_CONTENT_TEXT_LIMIT);
        else
        {
            litryn_content_handle children[] = {h, h};
            CHECK(litryn_content_sequence(b, children, 2, &o, &sentinel) == LITRYN_OK);
            CHECK(o == (which == 0   ? LITRYN_CONTENT_NODE_LIMIT
                        : which == 1 ? LITRYN_CONTENT_EDGE_LIMIT
                                     : LITRYN_CONTENT_DEPTH_LIMIT));
        }
        CHECK(sentinel.index == 123 && sentinel.owner == NULL);
        litryn_content_builder_destroy(b);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    printf("PASS: C Content allocation sweep attempts=%zu, retries and quota atomicity\n",
           attempts);
    return true;
}

static bool authored_reference(void)
{
    const char *text = "First.\n\nSecond \\strong{third}.\n\n\\unknown{X}{Y}";
    const litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
          litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    const litryn_u64 revision = litryn_source_revision(source);
    CHECK(litryn_token_stream_lex(tokens, source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){17}, &authored) ==
          LITRYN_OK);
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(authored, &root) == LITRYN_OK);
    litryn_content_binding binding = {.source = source,
                                      .authored = authored,
                                      .reference = {.input_ordinal = 3,
                                                    .identity = 41,
                                                    .version = 9,
                                                    .source_id = {17},
                                                    .revision = revision,
                                                    .source_length = strlen(text),
                                                    .content = root}};
    litryn_content_builder *b = NULL;
    CHECK(litryn_content_builder_create(a, limits(), (litryn_content_generator){.identity = 100},
                                        &b) == LITRYN_OK);
    litryn_content_handle h;
    litryn_content_handle seq;
    litryn_content_outcome o;
    CHECK(litryn_content_authored(b, &binding, &o, &h) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    const litryn_content_handle children[] = {h, h};
    CHECK(litryn_content_sequence(b, children, 2, &o, &seq) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    litryn_content_value *v = NULL;
    CHECK(litryn_content_finish(b, seq, &o, &v) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    binding.reference.content = litryn_authored_result_root(authored);
    CHECK(litryn_content_authored(b, &binding, &o, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    binding.reference.content = root;
    binding.reference.source_id.value++;
    CHECK(litryn_content_check_binding(&binding) == LITRYN_ERROR_INVALID_ARGUMENT);
    binding.reference.source_id.value--;
    binding.reference.revision++;
    CHECK(litryn_content_check_binding(&binding) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_content_builder_destroy(b);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_content_child(v, litryn_content_root(v), i, &h) == LITRYN_OK);
        litryn_content_node node;
        CHECK(litryn_content_inspect(v, h, &node) == LITRYN_OK &&
              node.kind == LITRYN_CONTENT_AUTHORED && node.child_count == 0);
        CHECK(node.reference.content.index == root.index && node.reference.input_ordinal == 3 &&
              node.reference.identity == 41 && node.reference.version == 9 &&
              node.reference.source_id.value == 17 && node.reference.revision == revision);
    }
    litryn_content_destroy(v);
    puts("PASS: C Content checked authored import, shared occurrences and detached reference "
         "metadata");
    return true;
}

static bool declared_styles(void)
{
    for (unsigned paragraph = 0; paragraph < 2; ++paragraph)
    {
        litryn_content_builder *b;
        CHECK(litryn_content_builder_create(litryn_allocator_system(), limits(),
                                            (litryn_content_generator){0}, &b) == LITRYN_OK);
        litryn_content_outcome outcome;
        litryn_content_handle text;
        litryn_content_handle root;
        CHECK(litryn_content_text(b, (const unsigned char *)"Body", 4, &outcome, &text) ==
              LITRYN_OK);
        unsigned char name[] = "Body-style";
        CHECK(litryn_content_named_style(b, name, sizeof(name) - 1, paragraph != 0, text, &outcome,
                                         &root) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        memset(name, 'X', sizeof(name));
        const char *bad[] = {"", "has space", "9name", "a.b.c", ".a", "a.", "a/b"};
        for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        {
            litryn_content_handle unchanged = root;
            CHECK(litryn_content_named_style(b, (const unsigned char *)bad[i], strlen(bad[i]),
                                             false, text, &outcome, &unchanged) == LITRYN_OK &&
                  outcome == LITRYN_CONTENT_INVALID_INPUT && unchanged.owner == root.owner &&
                  unchanged.index == root.index);
        }
        litryn_content_value *v;
        CHECK(litryn_content_finish(b, root, &outcome, &v) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
        litryn_content_builder_destroy(b);
        litryn_content_node node;
        CHECK(litryn_content_inspect(v, litryn_content_root(v), &node) == LITRYN_OK &&
              node.kind == LITRYN_CONTENT_STYLE && node.child_count == 1 && !node.property_count &&
              node.paragraph_style == (paragraph != 0) && node.style_name_length == 10 &&
              !memcmp(node.style_name, "Body-style", 10));
        litryn_content_handle child;
        CHECK(litryn_content_child(v, litryn_content_root(v), 0, &child) == LITRYN_OK &&
              content_text_is(v, child, "Body", 4));
        litryn_content_destroy(v);
    }
    return true;
}

int main(void)
{
    if (!declared_styles() || !authored_reference() || !values() || !depth_sharing() || !failures())
        return 1;
    puts("PASS: native Content construction and immutable inspection");
    return 0;
}
