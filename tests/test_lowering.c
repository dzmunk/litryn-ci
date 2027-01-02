#include "authored_internal.h"
#include "authored_lower.h"
#include "test.h"

#include "litryn/change.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdint.h>
#include <string.h>

typedef struct lowering_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} lowering_fixture;

static void destroy_fixture(lowering_fixture *fixture)
{
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (lowering_fixture){0};
}

static bool parse_fixture(lowering_fixture *fixture, const void *bytes, size_t length)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (lowering_fixture){0};
    CHECK(litryn_source_create(allocator, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source,
                                  litryn_source_revision(fixture->source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens,
                                   litryn_source_revision(fixture->source)) == LITRYN_OK);
    return true;
}

static bool lower_fixture(lowering_fixture *fixture)
{
    const litryn_result status =
        litryn_authored_lower_full(litryn_allocator_system(), fixture->source, fixture->syntax,
                                   (litryn_source_id){91}, &fixture->authored);
    if (status != LITRYN_OK)
    {
        fprintf(stderr, "lowering returned %s\n", litryn_result_string(status));
    }
    CHECK(status == LITRYN_OK);
    CHECK(litryn_authored_result_check(fixture->authored) == LITRYN_OK);
    return true;
}

static size_t count_kind(const litryn_authored_result *result, litryn_authored_kind kind)
{
    size_t count = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &h);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, h, &info) == LITRYN_OK && info.kind == kind)
        {
            ++count;
        }
    }
    return count;
}

static litryn_authored_handle find_kind(const litryn_authored_result *result,
                                        litryn_authored_kind kind, size_t ordinal)
{
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &h);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, h, &info) == LITRYN_OK && info.kind == kind)
        {
            if (ordinal == 0)
            {
                return h;
            }
            --ordinal;
        }
    }
    return litryn_authored_handle_null();
}

static bool node_has_issue(const litryn_authored_result *result, litryn_authored_handle node,
                           litryn_authored_issue_domain domain, litryn_u32 code)
{
    litryn_authored_node_info info;
    if (litryn_authored_result_node(result, node, &info) != LITRYN_OK)
    {
        return false;
    }
    for (size_t index = 0; index < info.issue_count; ++index)
    {
        litryn_authored_issue issue;
        if (litryn_authored_result_issue(result, node, index, &issue) == LITRYN_OK &&
            issue.domain == domain && issue.code == code)
        {
            return true;
        }
    }
    return false;
}

static size_t count_syntax_issues(const litryn_authored_result *result)
{
    size_t count = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &h);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, h, &info) != LITRYN_OK)
        {
            return SIZE_MAX;
        }
        for (size_t issue_index = 0; issue_index < info.issue_count; ++issue_index)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(result, h, issue_index, &issue) != LITRYN_OK)
            {
                return SIZE_MAX;
            }
            if (issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX)
            {
                ++count;
            }
        }
    }
    return count;
}

static bool expect_node(const litryn_authored_result *result, litryn_authored_handle node,
                        litryn_authored_kind kind, size_t child_count, size_t entry_count)
{
    litryn_authored_node_info info;
    return litryn_authored_result_node(result, node, &info) == LITRYN_OK && info.kind == kind &&
           info.child_count == child_count && info.entry_count == entry_count;
}

static bool expect_child(const litryn_authored_result *result, litryn_authored_handle owner,
                         size_t index, litryn_authored_kind kind, litryn_authored_handle *out_child)
{
    litryn_authored_node_info info;
    return litryn_authored_result_child(result, owner, index, out_child) == LITRYN_OK &&
           litryn_authored_result_node(result, *out_child, &info) == LITRYN_OK && info.kind == kind;
}

static bool expect_entry(const litryn_authored_result *result, litryn_authored_handle owner,
                         size_t index, litryn_authored_entry_kind entry_kind,
                         litryn_authored_kind target_kind, litryn_authored_handle *out_target)
{
    litryn_authored_entry entry;
    litryn_authored_node_info info;
    if (litryn_authored_result_entry(result, owner, index, &entry) != LITRYN_OK ||
        entry.kind != entry_kind ||
        litryn_authored_result_node(result, entry.target, &info) != LITRYN_OK ||
        info.kind != target_kind)
    {
        return false;
    }
    *out_target = entry.target;
    return true;
}

static bool expect_origin(const litryn_authored_result *result, litryn_authored_handle owner,
                          size_t index, litryn_authored_origin_role role, size_t start,
                          size_t length, litryn_u32 occurrence)
{
    litryn_authored_origin origin;
    return litryn_authored_result_origin(result, owner, index, &origin) == LITRYN_OK &&
           origin.source_entry == 0 && origin.role == role && origin.start == start &&
           origin.length == length && origin.occurrence == occurrence;
}

static bool detailed_text_mapping(void)
{
    const char text[] = "Hello \\emph{world}\\!\nnext";
    lowering_fixture fixture;
    litryn_authored_handle content;
    litryn_authored_handle paragraph;
    litryn_authored_handle leading;
    litryn_authored_handle emphasis;
    litryn_authored_handle emphasized_text;
    litryn_authored_handle trailing;
    litryn_authored_text_fragment fragment;
    size_t fragment_count;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    CHECK(expect_child(fixture.authored, litryn_authored_result_root(fixture.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &content));
    CHECK(expect_node(fixture.authored, content, LITRYN_AUTHORED_CONTENT, 1, 0));
    CHECK(expect_child(fixture.authored, content, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(expect_node(fixture.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH, 3, 0));
    CHECK(expect_child(fixture.authored, paragraph, 0, LITRYN_AUTHORED_TEXT, &leading));
    CHECK(expect_child(fixture.authored, paragraph, 1, LITRYN_AUTHORED_EMPHASIS, &emphasis));
    CHECK(expect_child(fixture.authored, paragraph, 2, LITRYN_AUTHORED_TEXT, &trailing));
    CHECK(expect_origin(fixture.authored, emphasis, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 6, 12, 0));
    CHECK(expect_origin(fixture.authored, emphasis, 1, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, 6, 6,
                        0));
    CHECK(expect_origin(fixture.authored, emphasis, 2, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, 17,
                        1, 0));
    CHECK(expect_child(fixture.authored, emphasis, 0, LITRYN_AUTHORED_TEXT, &emphasized_text));
    CHECK(expect_origin(fixture.authored, emphasized_text, 0, LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT,
                        12, 5, 0));
    CHECK(litryn_authored_result_text_fragment_count(fixture.authored, leading, &fragment_count) ==
              LITRYN_OK &&
          fragment_count == 1);
    CHECK(litryn_authored_result_text_fragment(fixture.authored, leading, 0, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES && fragment.origin.start == 0 &&
          fragment.origin.length == 6 && !fragment.has_secondary_origin);
    CHECK(litryn_authored_result_text_fragment_count(fixture.authored, trailing, &fragment_count) ==
              LITRYN_OK &&
          fragment_count == 3);
    CHECK(litryn_authored_result_text_fragment(fixture.authored, trailing, 0, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION && fragment.value == '!' &&
          fragment.origin.role == LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR &&
          fragment.origin.start == 18 && fragment.origin.length == 2 &&
          fragment.has_secondary_origin &&
          fragment.secondary_origin.role == LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE &&
          fragment.secondary_origin.start == 19 && fragment.secondary_origin.length == 1);
    CHECK(litryn_authored_result_text_fragment(fixture.authored, trailing, 1, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE && fragment.value == ' ' &&
          fragment.origin.role == LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE &&
          fragment.origin.start == 20 && fragment.origin.length == 1);
    CHECK(litryn_authored_result_text_fragment(fixture.authored, trailing, 2, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES && fragment.origin.start == 21 &&
          fragment.origin.length == 4);
    destroy_fixture(&fixture);
    return true;
}

static bool detailed_recursive_bindings(void)
{
    const char text[] = "\\thing(layout: (width: 70%, height :  10cm  * 9 / 16,))";
    lowering_fixture fixture;
    litryn_authored_handle content;
    litryn_authored_handle construct;
    litryn_authored_handle layout;
    litryn_authored_handle record;
    litryn_authored_handle width;
    litryn_authored_handle percentage;
    litryn_authored_handle height;
    litryn_authored_handle divide;
    litryn_authored_handle multiply;
    litryn_authored_handle lookup;
    litryn_authored_handle nine;
    litryn_authored_handle sixteen;
    litryn_authored_operator operator_kind;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    CHECK(expect_child(fixture.authored, litryn_authored_result_root(fixture.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &content));
    CHECK(expect_child(fixture.authored, content, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
                       &construct));
    CHECK(expect_entry(fixture.authored, construct, 0, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                       LITRYN_AUTHORED_BINDING, &layout));
    CHECK(expect_origin(fixture.authored, layout, 1, LITRYN_AUTHORED_ORIGIN_NAME, 7, 6, 0));
    CHECK(expect_origin(fixture.authored, layout, 2, LITRYN_AUTHORED_ORIGIN_OPERATOR, 13, 1, 0));
    CHECK(expect_origin(fixture.authored, layout, 3, LITRYN_AUTHORED_ORIGIN_VALUE, 15, 39, 0));
    CHECK(expect_entry(fixture.authored, layout, 0, LITRYN_AUTHORED_ENTRY_VALUE,
                       LITRYN_AUTHORED_RECORD, &record));
    CHECK(expect_entry(fixture.authored, record, 0, LITRYN_AUTHORED_ENTRY_FIELD,
                       LITRYN_AUTHORED_BINDING, &width));
    CHECK(expect_origin(fixture.authored, width, 1, LITRYN_AUTHORED_ORIGIN_NAME, 16, 5, 0));
    CHECK(expect_origin(fixture.authored, width, 2, LITRYN_AUTHORED_ORIGIN_OPERATOR, 21, 1, 0));
    CHECK(expect_origin(fixture.authored, width, 3, LITRYN_AUTHORED_ORIGIN_VALUE, 23, 3, 0));
    CHECK(expect_entry(fixture.authored, width, 0, LITRYN_AUTHORED_ENTRY_VALUE,
                       LITRYN_AUTHORED_NUMBER_LITERAL, &percentage));
    CHECK(expect_origin(fixture.authored, percentage, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 23, 3, 0));
    CHECK(expect_entry(fixture.authored, record, 1, LITRYN_AUTHORED_ENTRY_FIELD,
                       LITRYN_AUTHORED_BINDING, &height));
    CHECK(expect_origin(fixture.authored, height, 1, LITRYN_AUTHORED_ORIGIN_NAME, 28, 6, 0));
    CHECK(expect_origin(fixture.authored, height, 2, LITRYN_AUTHORED_ORIGIN_OPERATOR, 35, 1, 0));
    CHECK(expect_origin(fixture.authored, height, 3, LITRYN_AUTHORED_ORIGIN_VALUE, 38, 14, 0));
    CHECK(expect_entry(fixture.authored, height, 0, LITRYN_AUTHORED_ENTRY_VALUE,
                       LITRYN_AUTHORED_BINARY, &divide));
    CHECK(litryn_authored_result_operator(fixture.authored, divide, &operator_kind) == LITRYN_OK &&
          operator_kind == LITRYN_AUTHORED_OPERATOR_DIVIDE);
    CHECK(expect_origin(fixture.authored, divide, 1, LITRYN_AUTHORED_ORIGIN_OPERATOR, 48, 1, 0));
    CHECK(expect_entry(fixture.authored, divide, 0, LITRYN_AUTHORED_ENTRY_OPERAND,
                       LITRYN_AUTHORED_BINARY, &multiply));
    CHECK(expect_entry(fixture.authored, divide, 1, LITRYN_AUTHORED_ENTRY_OPERAND,
                       LITRYN_AUTHORED_NUMBER_LITERAL, &sixteen));
    CHECK(litryn_authored_result_operator(fixture.authored, multiply, &operator_kind) ==
              LITRYN_OK &&
          operator_kind == LITRYN_AUTHORED_OPERATOR_MULTIPLY);
    CHECK(expect_origin(fixture.authored, multiply, 1, LITRYN_AUTHORED_ORIGIN_OPERATOR, 44, 1, 0));
    CHECK(expect_entry(fixture.authored, multiply, 0, LITRYN_AUTHORED_ENTRY_OPERAND,
                       LITRYN_AUTHORED_NUMBER_LITERAL, &lookup));
    CHECK(expect_entry(fixture.authored, multiply, 1, LITRYN_AUTHORED_ENTRY_OPERAND,
                       LITRYN_AUTHORED_NUMBER_LITERAL, &nine));
    CHECK(expect_origin(fixture.authored, lookup, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 38, 4, 0));
    CHECK(expect_origin(fixture.authored, nine, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 46, 1, 0));
    CHECK(expect_origin(fixture.authored, sixteen, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 50, 2, 0));
    destroy_fixture(&fixture);
    return true;
}

static bool detailed_malformed_sibling(void)
{
    const char text[] = "\\figure(width :  , caption: {Still here})";
    lowering_fixture fixture;
    litryn_authored_handle content;
    litryn_authored_handle construct;
    litryn_authored_handle width;
    litryn_authored_handle missing;
    litryn_authored_handle caption;
    litryn_authored_handle content_value;
    litryn_authored_handle caption_content;
    litryn_authored_node_info info;
    litryn_authored_missing_kind missing_kind;
    litryn_authored_issue issue;
    bool has_expected_byte;
    unsigned char expected_byte;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    CHECK(expect_child(fixture.authored, litryn_authored_result_root(fixture.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &content));
    CHECK(expect_child(fixture.authored, content, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
                       &construct));
    CHECK(expect_node(fixture.authored, construct, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0, 2));
    CHECK(expect_entry(fixture.authored, construct, 0, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                       LITRYN_AUTHORED_BINDING, &width));
    CHECK(expect_entry(fixture.authored, width, 0, LITRYN_AUTHORED_ENTRY_VALUE,
                       LITRYN_AUTHORED_MISSING, &missing));
    CHECK(litryn_authored_result_missing(fixture.authored, missing, &missing_kind,
                                         &has_expected_byte, &expected_byte) == LITRYN_OK);
    CHECK(missing_kind == LITRYN_AUTHORED_MISSING_VALUE && !has_expected_byte);
    CHECK(expect_origin(fixture.authored, missing, 0, LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 17, 0,
                        0));
    CHECK(litryn_authored_result_node(fixture.authored, missing, &info) == LITRYN_OK &&
          info.issue_count == 1);
    CHECK(litryn_authored_result_issue(fixture.authored, missing, 0, &issue) == LITRYN_OK);
    CHECK(issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
          issue.code == LITRYN_SYNTAX_DIAG_MISSING && issue.has_origin &&
          issue.origin.start == 17 && issue.origin.length == 0);
    /* The missing value, the braced caption, which is no value but stays for recovery, and the
     * figure's missing body. */
    CHECK(count_syntax_issues(fixture.authored) == 3);
    CHECK(expect_entry(fixture.authored, construct, 1, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                       LITRYN_AUTHORED_BINDING, &caption));
    CHECK(expect_origin(fixture.authored, caption, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 19, 21, 0));
    CHECK(expect_entry(fixture.authored, caption, 0, LITRYN_AUTHORED_ENTRY_VALUE,
                       LITRYN_AUTHORED_CONTENT_VALUE, &content_value));
    CHECK(expect_child(fixture.authored, content_value, 0, LITRYN_AUTHORED_CONTENT,
                       &caption_content));
    CHECK(expect_origin(fixture.authored, caption_content, 3, LITRYN_AUTHORED_ORIGIN_BODY, 29, 10,
                        0));
    CHECK(node_has_issue(fixture.authored, caption_content, LITRYN_AUTHORED_ISSUE_SYNTAX,
                         LITRYN_SYNTAX_DIAG_CONTENT_VALUE));
    destroy_fixture(&fixture);
    return true;
}

static bool logical_comparator_negative_control(void)
{
    lowering_fixture left;
    lowering_fixture right;
    bool equal = true;
    const char left_text[] = "\\x(v: 1 - 2 * 3)";
    const char right_text[] = "\\x(v: 1 * 2 - 3)";
    CHECK(parse_fixture(&left, left_text, sizeof(left_text) - 1));
    CHECK(lower_fixture(&left));
    CHECK(parse_fixture(&right, right_text, sizeof(right_text) - 1));
    CHECK(lower_fixture(&right));
    CHECK(litryn_authored_result_equal(left.authored, right.authored, &equal) == LITRYN_OK);
    CHECK(!equal);
    destroy_fixture(&right);
    destroy_fixture(&left);
    return true;
}

static bool example_shapes(void)
{
    static const char *const inputs[] = {
        "Hello \\emph{world}\\!\nnext",
        "\\figure(width: 70%, height: 10cm / 2,){Caption}",
        "\\thing(layout: (width: 70%, height :  10cm  * 9 / 16,))",
        "\\call(value: 1)",
        "\\lua{function half(x) return x / 2 end}",
        "\\vendor.widget(foo: 1){Hello}",
        "\\figure(width :  , caption: {Still here})",
        "\\style(basic, font-size: 11pt)\n\\document(style: basic){Invalid attached body.}",
        "\\lua{return 'literal'}"};
    lowering_fixture fixture;
    for (size_t index = 0; index < sizeof(inputs) / sizeof(inputs[0]); ++index)
    {
        CHECK(parse_fixture(&fixture, inputs[index], strlen(inputs[index])));
        CHECK(lower_fixture(&fixture));
        if (index == 0)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_EMPHASIS) == 1);
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_TEXT) == 3);
        }
        else if (index == 1)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_BINDING) == 2);
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_BINARY) == 1);
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_CONTENT) == 2);
        }
        else if (index == 2)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_RECORD) == 1);
        }
        else if (index == 3)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_BINDING) == 1);
        }
        else if (index == 4)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_LUA) == 1);
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_BINARY) == 0);
        }
        else if (index == 5)
        {
            litryn_authored_construct_info info;
            const litryn_authored_handle construct =
                find_kind(fixture.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
            CHECK(litryn_authored_result_construct(fixture.authored, construct, &info) ==
                  LITRYN_OK);
            CHECK(info.core_form == LITRYN_AUTHORED_CORE_NONE);
        }
        else if (index == 6)
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_MISSING) >= 1);
        }
        else if (index == 7)
        {
            litryn_authored_configuration_info body;
            CHECK(litryn_authored_result_configuration(
                      fixture.authored, litryn_authored_result_root(fixture.authored), &body) ==
                  LITRYN_OK);
            CHECK(body.declaration_count == 1 && !body.structurally_valid);
        }
        else
        {
            CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_LUA) == 1);
        }
        destroy_fixture(&fixture);
    }
    return true;
}

static bool lua_and_content_value(void)
{
    lowering_fixture fixture;
    litryn_authored_handle content_value;
    litryn_authored_node_info info;
    litryn_authored_handle content;
    CHECK(parse_fixture(&fixture, "\\x(body: {Text})", strlen("\\x(body: {Text})")));
    CHECK(lower_fixture(&fixture));
    content_value = find_kind(fixture.authored, LITRYN_AUTHORED_CONTENT_VALUE, 0);
    CHECK(litryn_authored_result_node(fixture.authored, content_value, &info) == LITRYN_OK);
    CHECK(info.child_count == 1 && info.entry_count == 0 && info.reference_count == 0);
    CHECK(litryn_authored_result_child(fixture.authored, content_value, 0, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_node(fixture.authored, content, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_CONTENT);
    destroy_fixture(&fixture);
    return true;
}

static bool root_configuration(void)
{
    const struct
    {
        const char *source;
        size_t count, children;
        bool valid;
    } cases[] = {
        {"", 0, 0, false},
        {"-- note", 0, 0, false},
        {"Plain", 0, 1, false},
        {"\\document", 1, 1, true},
        {"\\document()", 1, 1, true},
        {"\\document(\n)", 1, 1, true},
        {"\\document\n(\n)", 1, 2, true},
        {"\\style(basic, font-size: 11pt)\n\\document(style: basic, title: "
         "\"Report\")\n\nFirst.\n\nSecond.",
         1, 4, true},
        {"First.\n\n\\style(basic, font-size: 11pt)\n\\document(style: basic, title: "
         "\"Report\")\n\nSecond.",
         1, 4, true},
        {"First.\n\nSecond.\n\n\\style(basic, font-size: 11pt)\n\\document(style: basic, title: "
         "\"Report\")",
         1, 4, true},
        {"\\style(basic)\n\\document(style: basic, title: \"T\", value: \\lua{return 1})", 1, 2,
         true},
        /* Text in braces is no value (CONTENT_VALUE). */
        {"\\style(basic)\n\\document(style: basic, title: {T}, value: \\lua{return 1})", 1, 2,
         false},
        {"\\document(1)", 1, 1, false},
        {"\\document(title:)", 1, 1, false},
        {"\\document(title: 1, title: 2)", 1, 1, false},
        {"\\document(", 1, 1, false},
        {"\\document()", 1, 1, true}, /* Empty options mean nothing. */
        {"\\document{A}", 1, 1, false},
        {"Before.\n\n\\document(title: \"R\"){A}{B}\n\nAfter.", 1, 3, false},
        {"\\document(){", 1, 1, false},
        {"\\document()\n{", 1, 1, false},
        {"\\document() {Independent}", 1, 1, false},
        {"\\document()\n\n{Independent}", 1, 2, true},
        {"\\document\n\\document()", 2, 2, false},
        {"\\document(1)\n\\document()", 2, 2, false},
        {"\\x{\\document()}", 0, 1, false},
        {"\\x(title: {\\document()})", 0, 1, false},
        {"\\strong{\\document()}", 0, 1, false},
        {"\\pkg.document{A}{B}", 0, 1, false},
        {"\\Document", 0, 1, false},
        {"\\documentary", 0, 1, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, cases[i].source, strlen(cases[i].source)) && lower_fixture(&f));
        litryn_authored_configuration_info configuration;
        litryn_authored_handle content;
        litryn_authored_node_info info;
        const litryn_authored_handle root = litryn_authored_result_root(f.authored);
        CHECK(litryn_authored_result_configuration(f.authored, root, &configuration) == LITRYN_OK);
        CHECK(configuration.declaration_count == cases[i].count &&
              configuration.structurally_valid == cases[i].valid);
        CHECK(litryn_authored_result_root_content(f.authored, &content) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f.authored, content, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONTENT && info.child_count == cases[i].children);
        CHECK(litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK &&
              info.child_count == 1 && info.reference_count == cases[i].count + 1);
        size_t previous = 0;
        for (size_t j = 0; j < cases[i].count; ++j)
        {
            litryn_authored_reference ref;
            litryn_authored_origin origin;
            CHECK(litryn_authored_result_reference(f.authored, root, j + 1, &ref) == LITRYN_OK &&
                  ref.kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION);
            CHECK(litryn_authored_result_origin(f.authored, ref.target, 0, &origin) == LITRYN_OK);
            CHECK(origin.start >= previous && origin.length >= 9);
            previous = origin.start + origin.length;
        }
        if (cases[i].count > 1)
        {
            /* A valid declaration handle still cannot stand for its neighbour. */
            const litryn_authored_node_record *node =
                litryn_authored_table_get(&f.authored->nodes, root.index);
            CHECK(node != NULL);
            const litryn_authored_reference *first =
                litryn_authored_table_get(&f.authored->references, node->references.start + 1);
            litryn_authored_reference *second =
                (litryn_authored_reference *)(uintptr_t)litryn_authored_table_get(
                    &f.authored->references, node->references.start + 2);
            CHECK(first != NULL && second != NULL);
            const litryn_authored_handle saved = second->target;
            second->target = first->target;
            CHECK(litryn_authored_result_check(f.authored) == LITRYN_ERROR_INVALID_ARGUMENT);
            second->target = saved;
            CHECK(litryn_authored_result_check(f.authored) == LITRYN_OK);
        }
        /* The first configures; each later one is the conflict, at its own bytes. */
        size_t conflicts = 0;
        CHECK(litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK);
        for (size_t j = 0; j < info.issue_count; ++j)
        {
            litryn_authored_issue issue;
            litryn_authored_reference first;
            litryn_authored_origin origin;
            CHECK(litryn_authored_result_issue(f.authored, root, j, &issue) == LITRYN_OK);
            if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                issue.code == LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT)
            {
                CHECK(litryn_authored_result_reference(f.authored, root, 1, &first) == LITRYN_OK &&
                      litryn_authored_result_origin(f.authored, first.target, 0, &origin) ==
                          LITRYN_OK &&
                      issue.origin.start >= origin.start + origin.length);
                ++conflicts;
            }
        }
        CHECK(conflicts == (cases[i].count > 1 ? cases[i].count - 1 : 0));
        destroy_fixture(&f);
    }
    return true;
}

static bool native_option_issue_origins(void)
{
    const struct
    {
        const char *source;
        litryn_authored_lowering_issue_code code;
        size_t start, length;
    } cases[] = {
        {"\\document(1)", LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT, 10, 1},
        /* Only the first value is a subject. */
        {"\\format(a, 9pt){x}", LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT, 11, 3},
        {"\\format(italic: true, italic: false){x}", LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE, 8,
         6},
        {"\\format(italic: true, italic: false){x}", LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE, 22,
         6},
        {"\\document(title: 1, title: 2)", LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE, 10, 5},
        {"\\x{\\document}", LITRYN_AUTHORED_LOWERING_PLACE, 3, 9},
        {"\\document\n\\document", LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT, 10, 9},
        /* Tables (LANGUAGE §8): only `|` separates a row's cells, at the blank line; a row
         * belongs to a table and a written cell to a row. */
        {"\\x{\\table{\\row{a\n\nb}}}", LITRYN_AUTHORED_LOWERING_ROW_BLANK_LINE, 17, 1},
        {"\\x{\\row{a | b}}", LITRYN_AUTHORED_LOWERING_PLACE, 3, 11},
        {"\\x{\\table{\\row{a}\n\\cell{b}}}", LITRYN_AUTHORED_LOWERING_PLACE, 18, 8},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, cases[i].source, strlen(cases[i].source)) && lower_fixture(&f));
        bool found = false;
        for (litryn_authored_handle handle = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &handle);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, handle, &info) == LITRYN_OK);
            for (size_t j = 0; j < info.issue_count; ++j)
            {
                litryn_authored_issue issue;
                CHECK(litryn_authored_result_issue(f.authored, handle, j, &issue) == LITRYN_OK);
                if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.code == cases[i].code &&
                    issue.has_origin && issue.origin.start == cases[i].start &&
                    issue.origin.length == cases[i].length)
                {
                    found = true;
                }
            }
        }
        CHECK(found);
        destroy_fixture(&f);
    }
    return true;
}

/* Lowering tells of each built-in command, `@` before it here, that stands in a body which does not
 * hold it (LANGUAGE §12 "Bodies"), and of no other: not of what stands at the root of what is
 * lowered, which need be no file, of a value, nor of what syntax tells as a whole. */
static bool misplaced_commands(void)
{
    static const char *const cases[] = {
        "\\paginate{a @\\frame{b} c @\\let(d: 1pt)}",
        "\\paginate{a \\strong{b @\\block{c \\strong{d}}}}",
        "\\paginate{a^{@\\equation{b}} \\equation{c}}",
        "\\paginate(header: {a @\\break(page)}){b \\break(page)}",
        "\\paginate(header: (first: {@\\frame{b}})){c}",
        "\\page(p){\\group{@\\paginate{a}}}",
        "\\page(p){\\group(mask: \\group{@\\paginate{a}}){}}",
        "\\page(p){\\path{\\to(x: 1in, y: 0in)@\\ellipse} @\\close \\group{@\\move}}",
        "\\page(p){\\union{\\ellipse @\\line(to: (x: 1in, y: 0in))}}",
        "\\artwork(a){@\\close}",
        "\\paginate{\\table{\\row{a | \\cell{@\\table{\\row{b}}}}}}",
        "\\x{\\block{a} @\\lua{return 1} @\\frame{b}}",
        "\\strong{a} \\frame{b}\n\n\\row{c | d}",
        "\\paginate{a \\space(\\frame{b}) \\newline(\\lua{return 1})}",
        "\\paginate{a \\list(marker: \\frame{b}){\\item{c}}}",
        "\\paginate{a \\list(marker: {\\frame{b}}){\\item{c}}}",
        "\\let(z: {\\frame{b}})",
        "\\paginate{\\house.frame{a} \\frames{b}}",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[128];
        bool expected[sizeof(source)] = {false};
        size_t length = 0;
        size_t left = 0;
        for (const char *at = cases[i]; *at; ++at)
        {
            expected[length] |= *at == '@';
            left += *at == '@';
            source[length] = *at;
            length += *at != '@';
        }
        lowering_fixture f;
        CHECK(parse_fixture(&f, source, length) && lower_fixture(&f));
        for (litryn_authored_handle handle = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &handle);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, handle, &info) == LITRYN_OK);
            for (size_t j = 0; j < info.issue_count; ++j)
            {
                litryn_authored_issue issue;
                CHECK(litryn_authored_result_issue(f.authored, handle, j, &issue) == LITRYN_OK);
                if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                    issue.code == LITRYN_AUTHORED_LOWERING_PLACE)
                {
                    if (!expected[issue.origin.start] ||
                        info.kind != LITRYN_AUTHORED_INVALID_CONTENT)
                    {
                        fprintf(stderr, "%s: told at %zu\n", cases[i], issue.origin.start);
                    }
                    CHECK(expected[issue.origin.start] &&
                          info.kind == LITRYN_AUTHORED_INVALID_CONTENT);
                    expected[issue.origin.start] = false;
                    --left;
                }
            }
        }
        if (left)
        {
            fprintf(stderr, "%s: %zu are not told\n", cases[i], left);
        }
        CHECK(!left);
        destroy_fixture(&f);
    }
    return true;
}

/* Name comparison must remain bounded even for descending, common-prefix keys. */
static bool named_option_work(void)
{
    for (unsigned style = 0; style < 2; ++style)
    {
        size_t previous = 0;
        for (size_t count = 256; count <= 1024; count *= 2)
        {
            char source[16384];
            size_t length =
                (size_t)snprintf(source, sizeof(source), style ? "\\format(" : "\\document(");
            for (size_t i = count; i != 0; --i)
            {
                const int written =
                    snprintf(source + length, sizeof(source) - length, "key%04zu: 1,", i);
                CHECK(written > 0 && (size_t)written < sizeof(source) - length);
                length += (size_t)written;
            }
            source[length++] = ')';
            if (style)
            {
                source[length++] = '{';
                source[length++] = '}';
            }
            lowering_fixture f;
            CHECK(parse_fixture(&f, source, length));
            litryn_authored_lower_measurement work;
            CHECK(litryn_authored_lower_full_measured(litryn_allocator_system(), f.source, f.syntax,
                                                      (litryn_source_id){91}, &work,
                                                      &f.authored) == LITRYN_OK);
            litryn_authored_configuration_info configuration;
            CHECK(litryn_authored_result_configuration(f.authored,
                                                       litryn_authored_result_root(f.authored),
                                                       &configuration) == LITRYN_OK &&
                  configuration.declaration_count == (style ? 0u : 1u) &&
                  (style || configuration.structurally_valid));
            CHECK(litryn_authored_result_check(f.authored) == LITRYN_OK);
            /* Doubling an N log N scan stays below triple byte inspection. */
            CHECK(previous == 0 || work.source_bytes_inspected < previous * 3);
            CHECK(count_syntax_issues(f.authored) == 0);
            printf("named options style=%u count=%zu bytes=%zu nodes=%zu\n", style, count,
                   work.source_bytes_inspected, litryn_authored_result_node_count(f.authored));
            previous = work.source_bytes_inspected;
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool literals_and_origins(void)
{
    const char text[] = "\\x(s: \"a\\n\\u{41}\", n: +01.05cm)\n\\lua{return 1}";
    lowering_fixture fixture;
    litryn_authored_handle string;
    litryn_authored_handle number;
    litryn_authored_handle code;
    litryn_authored_string_fragment fragment;
    litryn_authored_number_info number_info;
    litryn_authored_lua_info raw_info;
    size_t count;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    string = find_kind(fixture.authored, LITRYN_AUTHORED_STRING_LITERAL, 0);
    CHECK(litryn_authored_result_string_fragment_count(fixture.authored, string, &count) ==
          LITRYN_OK);
    CHECK(count == 3);
    CHECK(litryn_authored_result_string_fragment(fixture.authored, string, 1, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_STRING_KNOWN_ESCAPE && fragment.value == '\n' &&
          fragment.has_secondary_origin);
    CHECK(litryn_authored_result_string_fragment(fixture.authored, string, 2, &fragment) ==
          LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_STRING_UNICODE_ESCAPE &&
          fragment.value == UINT32_C(0x41));
    number = find_kind(fixture.authored, LITRYN_AUTHORED_NUMBER_LITERAL, 0);
    CHECK(litryn_authored_result_number(fixture.authored, number, &number_info) == LITRYN_OK);
    CHECK(number_info.category == LITRYN_AUTHORED_NUMBER_QUANTITY && number_info.has_sign &&
          number_info.has_fraction && number_info.has_unit);
    code = find_kind(fixture.authored, LITRYN_AUTHORED_LUA, 0);
    CHECK(litryn_authored_result_lua(fixture.authored, code, &raw_info) == LITRYN_OK);
    CHECK(raw_info.complete);
    destroy_fixture(&fixture);
    return true;
}

static bool determinism_and_compaction(void)
{
    const char text[] = "\\sample(size: 12pt)\n\\c{Hello \\emph{world}}\n";
    lowering_fixture fixture;
    litryn_authored_result *second = NULL;
    litryn_authored_result *after_compaction = NULL;
    bool equal = false;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &second) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(fixture.authored, second, &equal) == LITRYN_OK && equal);
    CHECK(litryn_source_compact(fixture.source, litryn_source_revision(fixture.source)) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &after_compaction) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(fixture.authored, after_compaction, &equal) == LITRYN_OK &&
          equal);
    litryn_authored_result_destroy(after_compaction);
    litryn_authored_result_destroy(second);
    destroy_fixture(&fixture);
    return true;
}

static bool incremental_equivalence(void)
{
    const char initial[] = "Hello world\n";
    const char replacement[] = "\\emph{world}";
    const litryn_source_edit edit = {6, 5, replacement, sizeof(replacement) - 1};
    litryn_text_change change;
    litryn_text_transition transition;
    lowering_fixture fixture;
    litryn_token_stream *full_tokens = NULL;
    litryn_syntax_tree *full_syntax = NULL;
    litryn_authored_result *incremental = NULL;
    litryn_authored_result *full = NULL;
    bool equal = false;
    CHECK(parse_fixture(&fixture, initial, sizeof(initial) - 1));
    change = (litryn_text_change){edit.start, edit.delete_length, edit.insert_length};
    transition = (litryn_text_transition){1, 0, sizeof(initial) - 1, 0, &change, 1};
    CHECK(litryn_source_apply(fixture.source, 1, &edit, 1) == LITRYN_OK);
    transition.new_revision = litryn_source_revision(fixture.source);
    transition.new_length = litryn_source_length(fixture.source);
    CHECK(litryn_token_stream_update(fixture.tokens, fixture.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(fixture.syntax, fixture.source, fixture.tokens, &transition) ==
          LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &full_tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &full_syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(full_tokens, fixture.source, transition.new_revision) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(full_syntax, fixture.source, full_tokens,
                                   transition.new_revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &incremental) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, full_syntax,
                                     (litryn_source_id){91}, &full) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(incremental, full, &equal) == LITRYN_OK && equal);
    litryn_authored_result_destroy(full);
    litryn_authored_result_destroy(incremental);
    litryn_syntax_tree_destroy(full_syntax);
    litryn_token_stream_destroy(full_tokens);
    destroy_fixture(&fixture);
    return true;
}

static bool arbitrary_bytes_and_stale(void)
{
    const unsigned char bytes[] = {0xef, 0xbb, 0xbf, 'a', 0, 0xff, '\r', '\n', 'b'};
    const unsigned char insert = 'x';
    const litryn_source_edit edit = {3, 0, &insert, 1};
    lowering_fixture fixture;
    litryn_authored_result *sentinel = (litryn_authored_result *)(uintptr_t)UINTPTR_MAX;
    CHECK(parse_fixture(&fixture, bytes, sizeof(bytes)));
    CHECK(lower_fixture(&fixture));
    CHECK(litryn_source_apply(fixture.source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){91},
                                     &sentinel) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(sentinel == (litryn_authored_result *)(uintptr_t)UINTPTR_MAX);
    destroy_fixture(&fixture);
    return true;
}

static bool empty_and_invalid_arguments(void)
{
    lowering_fixture fixture;
    litryn_authored_result *sentinel = (litryn_authored_result *)(uintptr_t)UINTPTR_MAX;
    litryn_authored_measurement measurement;
    CHECK(parse_fixture(&fixture, NULL, 0));
    CHECK(lower_fixture(&fixture));
    measurement = litryn_authored_measure(fixture.authored);
    CHECK(measurement.nodes == 2 && measurement.text_fragments == 0);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){0},
                                     &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(sentinel == (litryn_authored_result *)(uintptr_t)UINTPTR_MAX);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), NULL, fixture.syntax,
                                     (litryn_source_id){91},
                                     &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(sentinel == (litryn_authored_result *)(uintptr_t)UINTPTR_MAX);
    destroy_fixture(&fixture);
    return true;
}

static bool result_lifetime_independence(void)
{
    const char text[] = "\\thing(value: 1){Body}";
    lowering_fixture fixture;
    litryn_authored_node_info info;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(lower_fixture(&fixture));
    litryn_syntax_tree_destroy(fixture.syntax);
    fixture.syntax = NULL;
    litryn_token_stream_destroy(fixture.tokens);
    fixture.tokens = NULL;
    CHECK(litryn_authored_result_check(fixture.authored) == LITRYN_OK);
    CHECK(litryn_authored_result_node(
              fixture.authored, litryn_authored_result_root(fixture.authored), &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_DOCUMENT);
    destroy_fixture(&fixture);
    return true;
}

static bool large_text(void)
{
    const size_t length = 1024 * 1024;
    unsigned char *bytes = NULL;
    lowering_fixture fixture;
    litryn_authored_measurement measurement;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
    memset(bytes, 'a', length);
    CHECK(parse_fixture(&fixture, bytes, length));
    CHECK(lower_fixture(&fixture));
    measurement = litryn_authored_measure(fixture.authored);
    CHECK(measurement.nodes == 4 && measurement.text_fragments == 1);
    destroy_fixture(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

static bool generic_paragraph_name(void)
{
    const struct
    {
        const char *source;
        size_t arguments, entries, body_start, body_length, body_children;
    } rows[] = {
        {"\\paragraph", 0, 0, 0, 0, 0},
        {"\\paragraph{}", 0, 1, 10, 2, 0},
        {"\\paragraph(options: value){Content}", 1, 2, 26, 9, 1},
        {"\\paragraph{\n-- body\nHello}", 0, 1, 10, 16, 1},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, rows[i].source, strlen(rows[i].source)) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle invocation;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &invocation));
        CHECK(expect_node(f.authored, invocation, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0,
                          rows[i].entries));
        litryn_authored_construct_info construct;
        CHECK(litryn_authored_result_construct(f.authored, invocation, &construct) == LITRYN_OK &&
              construct.core_form == LITRYN_AUTHORED_CORE_NONE && construct.complete);
        CHECK(expect_origin(f.authored, invocation, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                            strlen(rows[i].source), 0));
        if (rows[i].body_length != 0)
        {
            litryn_authored_handle body;
            CHECK(expect_entry(f.authored, invocation, rows[i].arguments,
                               LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, LITRYN_AUTHORED_CONTENT,
                               &body));
            CHECK(expect_node(f.authored, body, LITRYN_AUTHORED_CONTENT, rows[i].body_children, 0));
            CHECK(expect_origin(f.authored, body, 0, LITRYN_AUTHORED_ORIGIN_WHOLE,
                                rows[i].body_start, rows[i].body_length, 0));
        }
        CHECK(count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t i = 0; i < 3; ++i)
    {
        char source[80];
        const int length =
            snprintf(source, sizeof(source), "\\paragraph{before%s\\format{inside}%safter}",
                     endings[i], endings[i]);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        lowering_fixture f;
        CHECK(parse_fixture(&f, source, (size_t)length) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle owner;
        litryn_authored_handle body;
        litryn_authored_handle before;
        litryn_authored_handle span;
        litryn_authored_handle after;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &owner));
        CHECK(expect_entry(f.authored, owner, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                           LITRYN_AUTHORED_CONTENT, &body));
        /* Presentation wrappers keep the surrounding soft-line paragraph. */
        CHECK(expect_node(f.authored, body, LITRYN_AUTHORED_CONTENT, 1, 0));
        CHECK(expect_child(f.authored, body, 0, LITRYN_AUTHORED_PARAGRAPH, &before));
        CHECK(expect_child(f.authored, before, 1, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &span));
        CHECK(expect_child(f.authored, before, 2, LITRYN_AUTHORED_TEXT, &after));
        CHECK(expect_origin(f.authored, span, 0, LITRYN_AUTHORED_ORIGIN_WHOLE,
                            17 + strlen(endings[i]), 15, 0));
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_result_text_fragment(f.authored, after, 0, &fragment) == LITRYN_OK &&
              fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE &&
              fragment.origin.start == 32 + strlen(endings[i]) &&
              fragment.origin.length == strlen(endings[i]));
        CHECK(litryn_authored_result_text_fragment(f.authored, after, 1, &fragment) == LITRYN_OK &&
              fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
              fragment.origin.start == 32 + 2 * strlen(endings[i]) && fragment.origin.length == 5);
        CHECK(count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }
    /* Compact invocation stays inline, with its own nested Content. */
    lowering_fixture f;
    CHECK(parse_fixture(&f, "A\\paragraph{X}B", 15) && lower_fixture(&f));
    litryn_authored_handle root;
    litryn_authored_handle paragraph;
    litryn_authored_handle invocation;
    litryn_authored_handle body;
    litryn_authored_handle inner;
    CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &root));
    CHECK(expect_node(f.authored, root, LITRYN_AUTHORED_CONTENT, 1, 0));
    CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(expect_node(f.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH, 3, 0));
    CHECK(
        expect_child(f.authored, paragraph, 1, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &invocation));
    CHECK(expect_origin(f.authored, invocation, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 1, 13, 0));
    CHECK(expect_entry(f.authored, invocation, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                       LITRYN_AUTHORED_CONTENT, &body));
    CHECK(expect_child(f.authored, body, 0, LITRYN_AUTHORED_PARAGRAPH, &inner));
    CHECK(expect_origin(f.authored, inner, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 12, 1, 0));
    CHECK(count_syntax_issues(f.authored) == 0);
    destroy_fixture(&f);
    CHECK(parse_fixture(&f, "\\paragraph{A\\paragraph{B}C}", 27) && lower_fixture(&f));
    CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &root));
    CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &invocation));
    CHECK(expect_entry(f.authored, invocation, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                       LITRYN_AUTHORED_CONTENT, &body));
    CHECK(expect_child(f.authored, body, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(expect_node(f.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH, 3, 0));
    CHECK(expect_child(f.authored, paragraph, 1, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &inner));
    CHECK(expect_origin(f.authored, inner, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 12, 13, 0));
    CHECK(expect_entry(f.authored, inner, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                       LITRYN_AUTHORED_CONTENT, &body));
    CHECK(expect_child(f.authored, body, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(expect_origin(f.authored, paragraph, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 23, 1, 0));
    CHECK(count_syntax_issues(f.authored) == 0);
    destroy_fixture(&f);
    return true;
}

static bool standalone_comment_placement(void)
{
    const char *tails[] = {"",
                           "\n-- note",
                           "\n-- [note]",
                           "\n -- =[note with ]] inside]=",
                           "\n\t--[[first]] second",
                           "\n\n-- only"};
    const char *endings[] = {"\n", "\r\n", "\r"};
    const char *commands[] = {"\\widget{A}",     "\\vendor.widget{A}",
                              "\\lua{return 1}", "\\pair(label: \"B\"){A}",
                              "\\call(body)",    "\\br",
                              "\\br{A}"};
    for (size_t command = 0; command < sizeof(commands) / sizeof(commands[0]); ++command)
        for (size_t storage = 0; storage < 2; ++storage)
            for (size_t t = 0; t < sizeof(tails) / sizeof(tails[0]); ++t)
                for (size_t e = 0; e < 3; ++e)
                {
                    char source[160];
                    const int length = snprintf(source, sizeof(source), "%s%s%sNext.",
                                                commands[command], tails[t], endings[e]);
                    lowering_fixture f;
                    CHECK(parse_fixture(&f, source, (size_t)length));
                    if (storage != 0)
                    {
                        litryn_source_destroy(f.source);
                        CHECK(litryn_source_create(litryn_allocator_system(), NULL, 0, &f.source) ==
                              LITRYN_OK);
                        for (size_t byte = (size_t)length; byte != 0; --byte)
                        {
                            const litryn_source_edit edit = {0, 0, source + byte - 1, 1};
                            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source),
                                                      &edit, 1) == LITRYN_OK);
                        }
                        CHECK(litryn_token_stream_lex(f.tokens, f.source,
                                                      litryn_source_revision(f.source)) ==
                              LITRYN_OK);
                        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens,
                                                       litryn_source_revision(f.source)) ==
                              LITRYN_OK);
                    }
                    CHECK(lower_fixture(&f));
                    bool standalone = false, next_paragraph = false;
                    size_t comments = 0;
                    for (size_t node = 0; node < litryn_syntax_tree_node_count(f.syntax); ++node)
                    {
                        litryn_syntax_node_info info;
                        CHECK(litryn_syntax_tree_node(f.syntax, node, &info) == LITRYN_OK);
                        if (info.kind == LITRYN_SYNTAX_COMMENT)
                        {
                            const char *comment = strstr(source, "--");
                            CHECK(comment != NULL && info.start == (size_t)(comment - source));
                            CHECK(info.length ==
                                  strlen(commands[command]) + strlen(tails[t]) - info.start);
                            ++comments;
                        }
                        if (info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT && info.start == 0)
                        {
                            CHECK(info.length <= (size_t)length - 5);
                            size_t child;
                            CHECK(litryn_syntax_tree_first_child(f.syntax, node, &child) ==
                                  LITRYN_OK);
                            CHECK(litryn_syntax_tree_node(f.syntax, child, &info) == LITRYN_OK);
                            CHECK(info.kind ==
                                  (command == 2 ? LITRYN_SYNTAX_LUA : LITRYN_SYNTAX_CONSTRUCT));
                            CHECK(info.start == 0 && info.length == strlen(commands[command]));
                            standalone = true;
                        }
                        if (info.kind == LITRYN_SYNTAX_PARAGRAPH &&
                            info.start == (size_t)length - 5)
                            next_paragraph = info.length == 5;
                    }
                    CHECK(standalone && next_paragraph && comments == (t == 0 ? 0u : 1u));
                    litryn_authored_handle root;
                    litryn_authored_handle invocation;
                    litryn_authored_handle paragraph;
                    litryn_authored_handle text;
                    CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                                       LITRYN_AUTHORED_CONTENT, &root));
                    CHECK(expect_node(f.authored, root, LITRYN_AUTHORED_CONTENT, 2, 0));
                    CHECK(expect_child(f.authored, root, 0,
                                       command == 2 ? LITRYN_AUTHORED_LUA
                                                    : LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
                                       &invocation));
                    CHECK(expect_child(f.authored, root, 1, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
                    CHECK(expect_child(f.authored, paragraph, 0, LITRYN_AUTHORED_TEXT, &text));
                    litryn_authored_text_fragment fragment;
                    CHECK(litryn_authored_result_text_fragment(f.authored, text, 0, &fragment) ==
                              LITRYN_OK &&
                          fragment.origin.start == (size_t)length - 5 &&
                          fragment.origin.length == 5);
                    CHECK(count_syntax_issues(f.authored) == 0);
                    destroy_fixture(&f);
                }
    const char *inline_sources[] = {"\\widget{A} tail --[[note]]\nNext.",
                                    "Before \\widget{A} -- note\nNext.",
                                    "\\widget{A} tail\n-- ]] note\nNext."};
    for (size_t i = 0; i < 3; ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, inline_sources[i], strlen(inline_sources[i])) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle invocation;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_node(f.authored, root, LITRYN_AUTHORED_CONTENT, 1, 0));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
        CHECK(expect_child(f.authored, paragraph, i == 1 ? 1 : 0,
                           LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &invocation));
        CHECK(expect_origin(f.authored, paragraph, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                            strlen(inline_sources[i]), 0));
        CHECK(count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }
    /* LANGUAGE §2: there are no long comments; a bracket after -- ends with its line. */
    const char bracket[] = "\\widget{A}\n--[=[note\nNext.";
    lowering_fixture f;
    CHECK(parse_fixture(&f, bracket, sizeof(bracket) - 1) && lower_fixture(&f));
    CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0 &&
          count_syntax_issues(f.authored) == 0);
    destroy_fixture(&f);
    return true;
}

static bool horizontal_fragments(void)
{
    static const struct
    {
        const char *source;
        size_t count, starts[3], lengths[3];
        unsigned int horizontal;
    } rows[] = {{"a b", 1, {0}, {3}, 0},
                {"a      b", 3, {0, 1, 7}, {1, 6, 1}, 2},
                {"a\tb", 3, {0, 1, 2}, {1, 1, 1}, 2},
                {"a\t \tb", 3, {0, 1, 4}, {1, 3, 1}, 2},
                {"  a  ", 3, {0, 2, 3}, {2, 1, 2}, 5},
                {"\\strong{a  b}", 3, {8, 9, 11}, {1, 2, 1}, 2},
                {"\\paragraph{  }", 1, {11}, {2}, 1}};

    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); ++r)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, rows[r].source, strlen(rows[r].source)) && lower_fixture(&f));
        const litryn_authored_handle text = find_kind(f.authored, LITRYN_AUTHORED_TEXT, 0);
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) == LITRYN_OK &&
              count == rows[r].count);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_result_text_fragment(f.authored, text, i, &fragment) ==
                  LITRYN_OK);
            const bool horizontal = (rows[r].horizontal & (1u << i)) != 0;
            CHECK(fragment.kind == (horizontal ? LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE
                                               : LITRYN_AUTHORED_TEXT_LITERAL_BYTES) &&
                  fragment.origin.start == rows[r].starts[i] &&
                  fragment.origin.length == rows[r].lengths[i] &&
                  fragment.origin.role == LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT &&
                  !fragment.has_secondary_origin && (!horizontal || fragment.value == ' '));
        }
        destroy_fixture(&f);
    }
    const char *opaque[] = {"\\x(value: \"a  b\")", "\\lua{return 'a  b'}", "--[[  ]]"};
    for (size_t i = 0; i < sizeof(opaque) / sizeof(opaque[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, opaque[i], strlen(opaque[i])) && lower_fixture(&f));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_TEXT) == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool explicit_space_fragments(void)
{
    static const struct
    {
        const char *source;
        size_t count;
        size_t starts[5];
        size_t lengths[5];
        unsigned int explicit_mask;
    } rows[] = {
        {"a\\space()\\space()b", 4, {0, 1, 9, 17}, {1, 8, 8, 1}, 6},
        {"a \\space() b", 3, {0, 2, 10}, {2, 8, 2}, 2},
        {"\\space()", 1, {0}, {8}, 1},
        {"\\space", 1, {0}, {6}, 1},
        {"\\space()a\\space()", 3, {0, 8, 9}, {8, 1, 8}, 5},
    };

    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); ++r)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, rows[r].source, strlen(rows[r].source)) && lower_fixture(&f));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_PARAGRAPH) == 1);
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_TEXT) == 1);
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION) == 0);
        const litryn_authored_handle text = find_kind(f.authored, LITRYN_AUTHORED_TEXT, 0);
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) == LITRYN_OK);
        CHECK(count == rows[r].count);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_result_text_fragment(f.authored, text, i, &fragment) ==
                  LITRYN_OK);
            const bool space = (rows[r].explicit_mask & (1u << i)) != 0;
            CHECK(fragment.kind == (space ? LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE
                                          : LITRYN_AUTHORED_TEXT_LITERAL_BYTES));
            CHECK(fragment.origin.start == rows[r].starts[i] &&
                  fragment.origin.length == rows[r].lengths[i] &&
                  fragment.origin.source_entry == 0 && !fragment.has_secondary_origin);
            CHECK(!space || fragment.value == 0x20);
        }
        destroy_fixture(&f);
    }
    const char *bad[] = {"\\space(1)",
                         "\\space(",
                         "\\space(2)",
                         "\\space(,)",
                         "\\space{kept}",
                         "\\space{kept}",
                         "\\strong{a\\space(}tail"};
    for (size_t r = 0; r < sizeof(bad) / sizeof(bad[0]); ++r)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, bad[r], strlen(bad[r])) && lower_fixture(&f));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_INVALID_CONTENT) == 1);
        CHECK(count_syntax_issues(f.authored) == litryn_syntax_tree_diagnostic_count(f.syntax));
        if (r == 4 || r == 5)
        {
            litryn_authored_handle invalid =
                find_kind(f.authored, LITRYN_AUTHORED_INVALID_CONTENT, 0);
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, invalid, &info) == LITRYN_OK);
            CHECK(info.entry_count == 1 && count_kind(f.authored, LITRYN_AUTHORED_TEXT) == 1);
        }
        destroy_fixture(&f);
    }
    return true;
}

/* Whether two authored trees have one shape: kinds, entries and children, recursively. */
static bool same_shape(const litryn_authored_result *a, litryn_authored_handle ha,
                       const litryn_authored_result *b, litryn_authored_handle hb)
{
    litryn_authored_node_info x;
    litryn_authored_node_info y;
    CHECK(litryn_authored_result_node(a, ha, &x) == LITRYN_OK &&
          litryn_authored_result_node(b, hb, &y) == LITRYN_OK);
    CHECK(x.kind == y.kind && x.entry_count == y.entry_count && x.child_count == y.child_count &&
          x.issue_count == y.issue_count);
    for (size_t i = 0; i < x.entry_count; ++i)
    {
        litryn_authored_entry ex;
        litryn_authored_entry ey;
        CHECK(litryn_authored_result_entry(a, ha, i, &ex) == LITRYN_OK &&
              litryn_authored_result_entry(b, hb, i, &ey) == LITRYN_OK && ex.kind == ey.kind);
        CHECK(same_shape(a, ex.target, b, ey.target));
    }
    for (size_t i = 0; i < x.child_count; ++i)
    {
        litryn_authored_handle cx;
        litryn_authored_handle cy;
        CHECK(litryn_authored_result_child(a, ha, i, &cx) == LITRYN_OK &&
              litryn_authored_result_child(b, hb, i, &cy) == LITRYN_OK);
        CHECK(same_shape(a, cx, b, cy));
    }
    return true;
}

/* A call's subject is written first without its name, or anywhere by its one name (LANGUAGE §2):
 * both spellings lower to one authored form, the subject first; a second subject is an issue at
 * its bytes. */
static bool subject_written_by_name(void)
{
    static const char *const pairs[][2] = {
        {"\\style(lead, font-size: 9pt)", "\\style(font-size: 9pt, name: lead)"},
        {"\\font(\"Tinos\", file: \"t.ttf\")", "\\font(file: \"t.ttf\", family: \"Tinos\")"},
        {"\\use(house, file: \"h.litryn\")", "\\use(file: \"h.litryn\", library: house)"},
        {"\\artwork(tag){}", "\\artwork(name: tag){}"},
        {"\\command(gap, value: 1mm)", "\\command(value: 1mm, name: gap)"},
        {"\\include(\"one.litryn\")", "\\include(file: \"one.litryn\")"},
        {"\\let(a: \\tint(rust, amount: 40%))", "\\let(a: \\tint(amount: 40%, color: rust))"},
        {"\\let(g: \\linear-gradient([a, b], angle: 9deg))",
         "\\let(g: \\linear-gradient(angle: 9deg, stops: [a, b]))"},
        {"\\paginate(one, columns: 2){x}", "\\paginate(columns: 2, id: one){x}"},
        {"\\page(p, width: 1in){\\frame(f, x: 0in){x}}",
         "\\page(width: 1in, id: p){\\frame(x: 0in, id: f){x}}"},
        {"\\story(s, through: [f]){x}", "\\story(through: [f], id: s){x}"},
        {"\\paginate{\\heading(h, level: 2){H}\n\nSee \\ref(h, show: page) \\link(h){x}.}",
         "\\paginate{\\heading(level: 2, id: h){H}\n\nSee \\ref(show: page, target: h) "
         "\\link(target: "
         "h){x}.}"},
        {"\\paginate{\\contents(\\heading, depth: 2)}",
         "\\paginate{\\contents(depth: 2, of: \\heading)}"},
        {"\\paginate{\\figure(w, kind: plate){\\image(\"a.png\", width: 1in)}}",
         "\\paginate{\\figure(kind: plate, id: w){\\image(width: 1in, file: \"a.png\")}}"},
        {"\\paginate{\\equation(e){a}\n\n\\table(t){\\row{a}}}",
         "\\paginate{\\equation(id: e){a}\n\n\\table(id: t){\\row{a}}}"},
        {"\\paginate{\\block(lead){a \\format(caps){b} \\color(rust){c}}}",
         "\\paginate{\\block(style: lead){a \\format(style: caps){b} \\color(color: rust){c}}}"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        lowering_fixture a;
        lowering_fixture b;
        CHECK(parse_fixture(&a, pairs[i][0], strlen(pairs[i][0])) && lower_fixture(&a));
        CHECK(parse_fixture(&b, pairs[i][1], strlen(pairs[i][1])) && lower_fixture(&b));
        if (!same_shape(a.authored, litryn_authored_result_root(a.authored), b.authored,
                        litryn_authored_result_root(b.authored)))
        {
            fprintf(stderr, "pair %zu lowers to different shapes\n", i);
            return false;
        }
        CHECK(count_kind(b.authored, LITRYN_AUTHORED_POSITIONAL_ARGUMENT) ==
              count_kind(a.authored, LITRYN_AUTHORED_POSITIONAL_ARGUMENT));
        destroy_fixture(&a);
        destroy_fixture(&b);
    }
    /* `\\space(kind: thin)` is `\\space(thin)`. */
    {
        static const char text[] = "a\\space(kind: thin)b";
        lowering_fixture f;
        CHECK(parse_fixture(&f, text, strlen(text)) && lower_fixture(&f));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        const litryn_authored_handle node = find_kind(f.authored, LITRYN_AUTHORED_TEXT, 0);
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_result_text_fragment(f.authored, node, 1, &fragment) == LITRYN_OK);
        CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE && fragment.value == 0x2009);
        destroy_fixture(&f);
    }

    /* Twice: named beside one written first, or named twice; the second stays a binding, whose
     * problem it is, so that it alone is left out (a call in text stands in whole). */
    static const struct
    {
        const char *source;
        size_t at;
    } twice[] = {
        {"\\paginate(one, id: two){x}", 15},
        {"\\paginate(id: one, id: two){x}", 19},
        {"\\style(lead, name: body)", 13},
    };

    for (size_t i = 0; i < sizeof(twice) / sizeof(twice[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, twice[i].source, strlen(twice[i].source)) && lower_fixture(&f));
        litryn_authored_handle second = litryn_authored_handle_null();
        for (size_t k = 0; second.index == LITRYN_AUTHORED_INDEX_NONE; ++k)
        {
            const litryn_authored_handle binding =
                find_kind(f.authored, LITRYN_AUTHORED_BINDING, k);
            CHECK(binding.index != LITRYN_AUTHORED_INDEX_NONE);
            second = node_has_issue(f.authored, binding, LITRYN_AUTHORED_ISSUE_LOWERING,
                                    LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE)
                         ? binding
                         : second;
        }
        litryn_authored_issue issue = {0};
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f.authored, second, &info) == LITRYN_OK);
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            CHECK(litryn_authored_result_issue(f.authored, second, k, &issue) == LITRYN_OK);
            if (issue.code == LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE)
            {
                break;
            }
        }
        CHECK(issue.has_origin);
        if (issue.origin.start != twice[i].at)
        {
            fprintf(stderr, "twice %zu at %zu\n", i, (size_t)issue.origin.start);
            return false;
        }
        destroy_fixture(&f);
    }

    /* Maths that does not read is its node's problem, located where reading stops: inline maths
     * (which then has a whole origin, the bytes that stand in) or an equation; maths that reads,
     * and an unclosed \\( (its own syntax problem), have none. */
    static const struct
    {
        const char *source;
        litryn_authored_kind kind;
        litryn_authored_lowering_issue_code code;
        size_t at, length;
    } maths[] = {
        {"a \\(x + \\sqr{y}\\) b", LITRYN_AUTHORED_MATH, LITRYN_AUTHORED_LOWERING_MATH_NAME, 8, 4},
        {"a \\(\\frac{x}\\) b", LITRYN_AUTHORED_MATH, LITRYN_AUTHORED_LOWERING_MATH_FORM, 4, 5},
        {"a \\(x & y\\) b", LITRYN_AUTHORED_MATH, LITRYN_AUTHORED_LOWERING_MATH_ALIGN, 6, 1},
        {"a \\(x \x01\xff y\\) b", LITRYN_AUTHORED_MATH, LITRYN_AUTHORED_LOWERING_MATH_BYTES, 6, 2},
        {"\\equation{x &= \\alpah}", LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
         LITRYN_AUTHORED_LOWERING_MATH_NAME, 15, 6},
        {"a \\(x^2\\) b", LITRYN_AUTHORED_MATH, 0, 0, 0},
        {"\\equation{x &= y}", LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0, 0, 0},
    };

    for (size_t i = 0; i < sizeof(maths) / sizeof(maths[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, maths[i].source, strlen(maths[i].source)) && lower_fixture(&f));
        const litryn_authored_handle node = find_kind(f.authored, maths[i].kind, 0);
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f.authored, node, &info) == LITRYN_OK);
        litryn_authored_issue issue = {0};
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            CHECK(litryn_authored_result_issue(f.authored, node, k, &issue) == LITRYN_OK);
        }
        bool whole = false;
        for (size_t k = 0; k < info.origin_count; ++k)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(f.authored, node, k, &o) == LITRYN_OK);
            whole |= o.role == LITRYN_AUTHORED_ORIGIN_WHOLE && o.start <= maths[i].at &&
                     o.start + o.length >= maths[i].at + maths[i].length &&
                     o.length > maths[i].length;
        }
        const bool expected = maths[i].code != 0;
        if ((info.issue_count == 1) != expected ||
            (expected &&
             (issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING ||
              issue.code != (litryn_u32)maths[i].code || issue.origin.start != maths[i].at ||
              issue.origin.length != maths[i].length || !whole)))
        {
            fprintf(stderr, "maths %zu: %zu issues, code %u at %zu+%zu\n", i, info.issue_count,
                    (unsigned)issue.code, (size_t)issue.origin.start, (size_t)issue.origin.length);
            return false;
        }
        destroy_fixture(&f);
    }
    return true;
}

static bool hard_break_fragments(void)
{
    static const struct
    {
        const char *source;
        size_t count;
        size_t starts[5];
        size_t lengths[5];
        unsigned int explicit_mask;
    } rows[] = {
        {"a\\newline()\\newline()b", 4, {0, 1, 11, 21}, {1, 10, 10, 1}, 6},
        {"a \\newline() b", 3, {0, 2, 12}, {2, 10, 2}, 2},
        {"a\\newline()b", 3, {0, 1, 11}, {1, 10, 1}, 2},
        {"a\\newline b", 3, {0, 1, 9}, {1, 8, 2}, 2},
        {"A\\newline (Aside)", 3, {0, 1, 9}, {1, 8, 8}, 2},
        {"A\\newline()(Aside)", 3, {0, 1, 11}, {1, 10, 7}, 2},
        {"\\newline()", 1, {0}, {10}, 1},
        {"\\newline", 1, {0}, {8}, 1},
        {"\\newline()a\\newline()", 3, {0, 10, 11}, {10, 1, 10}, 5},
    };

    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); ++r)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, rows[r].source, strlen(rows[r].source)) && lower_fixture(&f));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_PARAGRAPH) == 1);
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_TEXT) == 1);
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION) == 0);
        const litryn_authored_handle text = find_kind(f.authored, LITRYN_AUTHORED_TEXT, 0);
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) == LITRYN_OK);
        CHECK(count == rows[r].count);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_result_text_fragment(f.authored, text, i, &fragment) ==
                  LITRYN_OK);
            const bool space = (rows[r].explicit_mask & (1u << i)) != 0;
            CHECK(fragment.kind ==
                  (space ? LITRYN_AUTHORED_TEXT_HARD_BREAK : LITRYN_AUTHORED_TEXT_LITERAL_BYTES));
            CHECK(fragment.origin.start == rows[r].starts[i] &&
                  fragment.origin.length == rows[r].lengths[i] &&
                  fragment.origin.source_entry == 0 && !fragment.has_secondary_origin);
            CHECK(!space || fragment.value == '\n');
        }
        destroy_fixture(&f);
    }
    const char *bad[] = {"\\newline(1)",
                         "\\newline(",
                         "\\newline(2)",
                         "\\newline(,)",
                         "\\newline{kept}",
                         "\\newline{kept}",
                         "\\strong{a\\newline(}tail"};
    for (size_t r = 0; r < sizeof(bad) / sizeof(bad[0]); ++r)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, bad[r], strlen(bad[r])) && lower_fixture(&f));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_INVALID_CONTENT) == 1);
        CHECK(count_syntax_issues(f.authored) == litryn_syntax_tree_diagnostic_count(f.syntax));
        if (r == 4 || r == 5)
        {
            litryn_authored_handle invalid =
                find_kind(f.authored, LITRYN_AUTHORED_INVALID_CONTENT, 0);
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, invalid, &info) == LITRYN_OK);
            CHECK(info.entry_count == 1 && count_kind(f.authored, LITRYN_AUTHORED_TEXT) == 1);
        }
        destroy_fixture(&f);
    }
    const char *opaque[] = {"\\vendor.newline",
                            "\\newlines",
                            "\\NEWLINE",
                            "\\lua{return '\\newline()'}",
                            "--[[\\newline()]]",
                            "\\x(value: \"\\\\newline()\")",
                            "\\br",
                            "a\\br()b",
                            "`\\br`",
                            "$ \\br $",
                            "\\lua{return \"\\\\br\"}",
                            "\\x(value: \"\\\\br\")"};
    for (size_t i = 0; i < sizeof(opaque) / sizeof(opaque[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, opaque[i], strlen(opaque[i])) && lower_fixture(&f));
        for (size_t t = 0; t < count_kind(f.authored, LITRYN_AUTHORED_TEXT); ++t)
        {
            const litryn_authored_handle text = find_kind(f.authored, LITRYN_AUTHORED_TEXT, t);
            size_t count;
            CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) ==
                  LITRYN_OK);
            for (size_t j = 0; j < count; ++j)
            {
                litryn_authored_text_fragment fragment;
                CHECK(litryn_authored_result_text_fragment(f.authored, text, j, &fragment) ==
                          LITRYN_OK &&
                      fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK);
            }
        }
        destroy_fixture(&f);
    }
    return true;
}

static bool exhaustive_syntax_inventory(void)
{
    static const char *const inputs[] = {
        "\n-- comment\nParagraph\ncontinued \\@ \\emph{em} \\strong{strong} "
        "\\strong{marked} \\strike{struck} \\underline{lined} {nested} \\inline(x: 1)\n"
        "\\space()\\newline()\n\\standalone\n",
        ("\\thing(\"s\", +1, 2.0, 3cm, 70%, true, false, none, auto, ns.symbol, "
         "(a: 1), [], (), d: -(1 + 2) * 3, g: \\lua{return {a=1}})"),
        "\\call(x: 1)\n",
        "\\figure(width : = x, missing:, equals :=, bad: (one), extra: (: x), sea: #005e53)\n}",
        "\\lua{-- unterminated outer body",
        "\\x(s: [[v]])[=[\n-- data\n]=]\n"};
    bool seen[LITRYN_SYNTAX_LITERAL_PAYLOAD + 1] = {false};
    for (size_t input = 0; input < sizeof(inputs) / sizeof(inputs[0]); ++input)
    {
        lowering_fixture fixture;
        CHECK(parse_fixture(&fixture, inputs[input], strlen(inputs[input])));
        for (size_t index = 0; index < litryn_syntax_tree_node_count(fixture.syntax); ++index)
        {
            litryn_syntax_node_info info;
            CHECK(litryn_syntax_tree_node(fixture.syntax, index, &info) == LITRYN_OK);
            seen[info.kind] = true;
        }
        if (!lower_fixture(&fixture))
        {
            fprintf(stderr, "inventory input failed: %zu\n", input);
            return false;
        }
        destroy_fixture(&fixture);
    }
    for (size_t kind = 0; kind <= LITRYN_SYNTAX_LITERAL_PAYLOAD; ++kind)
    {
        if (!seen[kind])
        {
            fprintf(stderr, "missing syntax coverage: %s\n",
                    litryn_syntax_kind_name((litryn_syntax_kind)kind));
        }
        CHECK(seen[kind]);
    }
    return true;
}

static bool core_tags(void)
{
    static const struct
    {
        const char *name;
        litryn_authored_core_form form;
    } cases[] = {
        {"document", LITRYN_AUTHORED_CORE_DOCUMENT}, {"format", LITRYN_AUTHORED_CORE_STYLE},
        {"style", LITRYN_AUTHORED_CORE_NONE},        {"call", LITRYN_AUTHORED_CORE_NONE},
        {"heading", LITRYN_AUTHORED_CORE_HEADING},   {"em", LITRYN_AUTHORED_CORE_NONE}};

    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        char text[64];
        lowering_fixture fixture;
        litryn_authored_construct_info info;
        litryn_authored_handle construct;
        const int length = snprintf(text, sizeof(text), "\\%s", cases[index].name);
        CHECK(length > 0 && (size_t)length < sizeof(text));
        CHECK(parse_fixture(&fixture, text, (size_t)length));
        CHECK(lower_fixture(&fixture));
        construct = find_kind(fixture.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
        CHECK(litryn_authored_result_construct(fixture.authored, construct, &info) == LITRYN_OK);
        CHECK(info.core_form == cases[index].form);
        destroy_fixture(&fixture);
    }
    {
        /* Emphasis is spelled \\emph; the former \\em has no alias. */
        const char text[] = "a \\em{b} c";
        lowering_fixture fixture;
        litryn_authored_construct_info info;
        CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
        CHECK(lower_fixture(&fixture));
        const litryn_authored_handle construct =
            find_kind(fixture.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
        CHECK(litryn_authored_result_construct(fixture.authored, construct, &info) == LITRYN_OK);
        CHECK(info.core_form == LITRYN_AUTHORED_CORE_NONE);
        const litryn_authored_handle emphasis =
            find_kind(fixture.authored, LITRYN_AUTHORED_EMPHASIS, 0);
        CHECK(emphasis.index == litryn_authored_handle_null().index);
        destroy_fixture(&fixture);
    }
    {
        const char text[] = "\\vendor.document";
        lowering_fixture fixture;
        litryn_authored_construct_info info;
        litryn_authored_handle construct;
        CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
        CHECK(lower_fixture(&fixture));
        construct = find_kind(fixture.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
        CHECK(litryn_authored_result_construct(fixture.authored, construct, &info) == LITRYN_OK);
        CHECK(info.core_form == LITRYN_AUTHORED_CORE_NONE);
        destroy_fixture(&fixture);
    }
    return true;
}

static bool malformed_corpus(void)
{
    static const char *const cases[] = {
        "\\",
        "\\figure(",
        "\\figure(width:",
        "\\figure(width:",
        "\\figure(width: half(",
        "\\figure(width: \\lua{local x =",
        "\\warning{",
        "\\strong{unfinished",
        "\\thing(tokens: (size:",
        "\\warning(",
        "\\warning(body: Content)",
        "\\warning(body: Content){",
        "\\warning(body: Content){\n    \\call(",
        "\\call(",
        "\\warning(body: Content){\\call(}",
        "\\warning(body: Content\n{",
        "\\warning(body: Content)\n\\paragraph{Still here.}",
        "\\figure(\n    width: half(\n    height: 2cm,\n)\n\n\\paragraph{Still present.}",
        "\\figure(\n    width: \\lua{\n        local x =\n\n\\paragraph{Still owned Lua payload.}",
        "\\thing(text: (font-size: ), tokens: (body-size: 11pt,)){\nSurvives.\n}",
        "```\n@paragraph[opaque]",
        "\\thing(x: (1}}"};
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        lowering_fixture fixture;
        CHECK(parse_fixture(&fixture, cases[index], strlen(cases[index])));
        if (!lower_fixture(&fixture))
        {
            fprintf(stderr, "malformed lowering case failed: %zu\n", index);
            return false;
        }
        CHECK(count_syntax_issues(fixture.authored) ==
              litryn_syntax_tree_diagnostic_count(fixture.syntax));
        destroy_fixture(&fixture);
    }
    return true;
}

static bool fragmented_source(void)
{
    const unsigned char text[] =
        "\\figure(width: \\lua{return page.width / 2}){Caption  \t\\space()\\space()}";
    lowering_fixture fixture = {0};
    litryn_authored_result *before = NULL;
    litryn_authored_result *after = NULL;
    bool equal = false;
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, NULL, 0, &fixture.source) == LITRYN_OK);
    for (size_t index = sizeof(text) - 1; index != 0; --index)
    {
        const litryn_source_edit edit = {0, 0, text + index - 1, 1};
        CHECK(litryn_source_apply(fixture.source, litryn_source_revision(fixture.source), &edit,
                                  1) == LITRYN_OK);
    }
    CHECK(litryn_token_stream_create(allocator, &fixture.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture.tokens, fixture.source,
                                  litryn_source_revision(fixture.source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture.syntax, fixture.source, fixture.tokens,
                                   litryn_source_revision(fixture.source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &before) == LITRYN_OK);
    CHECK(litryn_source_compact(fixture.source, litryn_source_revision(fixture.source)) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &after) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(before, after, &equal) == LITRYN_OK && equal);
    litryn_authored_result_destroy(after);
    litryn_authored_result_destroy(before);
    destroy_fixture(&fixture);
    return true;
}

static bool deep_content(void)
{
    enum
    {
        DEPTH = 60
    };

    unsigned char text[DEPTH * 2 + 1];
    lowering_fixture fixture;
    for (size_t index = 0; index < DEPTH; ++index)
    {
        text[index] = '{';
        text[DEPTH + 1 + index] = '}';
    }
    text[DEPTH] = 'x';
    CHECK(parse_fixture(&fixture, text, sizeof(text)));
    CHECK(lower_fixture(&fixture));
    CHECK(count_kind(fixture.authored, LITRYN_AUTHORED_CONTENT) == DEPTH + 1);
    /* Only nested groups reach the parser's depth: every group inside the root's one is a bare
     * group in its text, kept and lowered for recovery, and located. */
    CHECK(count_syntax_issues(fixture.authored) == DEPTH - 1);
    destroy_fixture(&fixture);
    return true;
}

static bool allocation_failures(void)
{
    const char text[] =
        "\\pair{}{B}\\strong{A}{B}\\lua{return 1}{Extra}"
        "\\figure(width: \\lua{return page.width / 2}){Caption  \t\\space()\\space()}"
        "\\strong(bad: 1){before \\paragraph{kept} after}"
        "\\pair(label: {T}){A}{B}\\call(body)"
        "\\call(value: 1)\\format(italic: true, italic: false){Text}\n\n"
        "\\style(basic)\n\\document(style: basic, title: \"Report\", title: \"Duplicate\")";
    lowering_fixture fixture;
    test_allocator_state baseline = {0};
    litryn_authored_result *result = NULL;
    size_t attempts;
    CHECK(parse_fixture(&fixture, text, sizeof(text) - 1));
    CHECK(litryn_authored_lower_full(test_allocator_make(&baseline), fixture.source, fixture.syntax,
                                     (litryn_source_id){91}, &result) == LITRYN_OK);
    attempts = baseline.attempts;
    litryn_authored_result_destroy(result);
    CHECK(baseline.live_count == 0 && !baseline.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {0};
        litryn_authored_result *sentinel = (litryn_authored_result *)(uintptr_t)UINTPTR_MAX;
        state.fail_on_attempt = fail;
        {
            const litryn_result status =
                litryn_authored_lower_full(test_allocator_make(&state), fixture.source,
                                           fixture.syntax, (litryn_source_id){91}, &sentinel);
            if (status != LITRYN_ERROR_OUT_OF_MEMORY)
            {
                fprintf(stderr, "lowering failure sweep %zu/%zu returned %s\n", fail, attempts,
                        litryn_result_string(status));
            }
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        CHECK(sentinel == (litryn_authored_result *)(uintptr_t)UINTPTR_MAX);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    destroy_fixture(&fixture);
    return true;
}

/* A command takes at most one body (LANGUAGE §12): a later group is a Content sibling of the
 * call in the surrounding paragraph, never a second input. */
static bool one_body_then_sibling_groups(void)
{
    const char *sources[] = {"\\pair{A}{B}", "\\pair{}{B}", "\\vendor.pair{A}{B}"};
    for (size_t i = 0; i < 3; ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, sources[i], strlen(sources[i])) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle call;
        litryn_authored_handle first;
        litryn_authored_handle second;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_node(f.authored, root, LITRYN_AUTHORED_CONTENT, 1, 0));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
        CHECK(expect_node(f.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH, 2, 0));
        CHECK(expect_child(f.authored, paragraph, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &call));
        CHECK(expect_node(f.authored, call, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0, 1));
        CHECK(expect_entry(f.authored, call, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                           LITRYN_AUTHORED_CONTENT, &first));
        CHECK(expect_child(f.authored, paragraph, 1, LITRYN_AUTHORED_CONTENT, &second));
        const size_t begin = (size_t)(strchr(sources[i], '{') - sources[i]);
        CHECK(expect_origin(f.authored, call, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                            begin + (i == 1 ? 2 : 3), 0));
        CHECK(expect_origin(f.authored, first, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, begin,
                            i == 1 ? 2 : 3, 0));
        CHECK(expect_origin(f.authored, second, 0, LITRYN_AUTHORED_ORIGIN_WHOLE,
                            strlen(sources[i]) - 3, 3, 0));
        CHECK(count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }

    {
        /* Options keep source order before the one body; text in braces is no value, but it is
         * retained (flagged) for recovery. */
        const char source[] = "\\pair(label: {Caption}, width: 80mm, ratio: 10cm / 2cm){A}{B}";
        lowering_fixture f;
        CHECK(parse_fixture(&f, source, sizeof(source) - 1) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle call;
        litryn_authored_handle binding;
        litryn_authored_handle first;
        litryn_authored_handle second;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
        CHECK(expect_child(f.authored, paragraph, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &call));
        CHECK(expect_node(f.authored, call, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0, 4));
        CHECK(expect_entry(f.authored, call, 0, LITRYN_AUTHORED_ENTRY_ARGUMENT,
                           LITRYN_AUTHORED_BINDING, &binding));
        CHECK(expect_entry(f.authored, call, 3, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                           LITRYN_AUTHORED_CONTENT, &first));
        CHECK(expect_child(f.authored, paragraph, 1, LITRYN_AUTHORED_CONTENT, &second));
        CHECK(count_kind(f.authored, LITRYN_AUTHORED_CONTENT_VALUE) == 1 &&
              count_syntax_issues(f.authored) == 1);
        CHECK(expect_origin(f.authored, first, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, sizeof(source) - 7,
                            3, 0));
        CHECK(expect_origin(f.authored, second, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, sizeof(source) - 4,
                            3, 0));
        destroy_fixture(&f);
    }

    /* Formatting takes its one body like any command; later groups are siblings, not surplus,
     * and the body keeps the compact shape it has alone. */
    const struct
    {
        const char *source;
        litryn_authored_kind kind;
        size_t siblings;
    } formatted[] = {
        {"\\strong{A}{B}", LITRYN_AUTHORED_STRONG, 1},
        {"\\strong{A}{}", LITRYN_AUTHORED_STRONG, 1},
        {"\\emph{A}{}{C}", LITRYN_AUTHORED_EMPHASIS, 2},
        {"\\strike{A}{B}", LITRYN_AUTHORED_STRIKE, 1},
        {"\\underline{A}{B}", LITRYN_AUTHORED_UNDERLINE, 1},
    };

    for (size_t i = 0; i < sizeof(formatted) / sizeof(formatted[0]); ++i)
    {
        const char *source = formatted[i].source;
        lowering_fixture f;
        CHECK(parse_fixture(&f, source, strlen(source)) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle scope;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
        CHECK(expect_node(f.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH,
                          1 + formatted[i].siblings, 0));
        CHECK(expect_child(f.authored, paragraph, 0, formatted[i].kind, &scope));
        CHECK(expect_node(f.authored, scope, formatted[i].kind, 1, 0));
        const size_t begin = (size_t)(strchr(source, '{') - source);
        CHECK(expect_origin(f.authored, scope, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 0, begin + 3, 0));
        size_t previous_end = begin + 3;
        for (size_t c = 1; c <= formatted[i].siblings; ++c)
        {
            litryn_authored_handle sibling;
            litryn_authored_origin group;
            CHECK(expect_child(f.authored, paragraph, c, LITRYN_AUTHORED_CONTENT, &sibling));
            CHECK(litryn_authored_result_origin(f.authored, sibling, 0, &group) == LITRYN_OK);
            CHECK(group.role == LITRYN_AUTHORED_ORIGIN_WHOLE && group.start == previous_end &&
                  source[group.start] == '{' && source[group.start + group.length - 1] == '}');
            previous_end = group.start + group.length;
        }
        CHECK(previous_end == strlen(source));
        CHECK(count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }

    /* Commands without a body diagnose every attached non-empty group. */
    const struct
    {
        const char *source;
        litryn_authored_kind kind;
        size_t count;
    } invalid[] = {
        {"\\space{A}{B}", LITRYN_AUTHORED_INVALID_CONTENT, 2},
        {"\\newline{A}{B}", LITRYN_AUTHORED_INVALID_CONTENT, 2},
        {"\\blankline{A}{B}", LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 2},
        {"\\document{A}{B}", LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 2},
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, invalid[i].source, strlen(invalid[i].source)) && lower_fixture(&f));
        bool found = false;
        for (litryn_authored_handle h = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &h);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, h, &info) == LITRYN_OK);
            if (info.kind != invalid[i].kind || info.issue_count == 0)
                continue;
            size_t count = 0;
            size_t previous_end = 0;
            for (size_t e = 0; e < info.entry_count; ++e)
            {
                litryn_authored_entry entry;
                CHECK(litryn_authored_result_entry(f.authored, h, e, &entry) == LITRYN_OK);
                if (entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    continue;
                litryn_authored_origin group;
                litryn_authored_origin open;
                litryn_authored_origin close;
                CHECK(litryn_authored_result_origin(f.authored, entry.target, 0, &group) ==
                      LITRYN_OK);
                CHECK(litryn_authored_result_origin(f.authored, entry.target, 1, &open) ==
                      LITRYN_OK);
                CHECK(litryn_authored_result_origin(f.authored, entry.target, 2, &close) ==
                      LITRYN_OK);
                CHECK(group.role == LITRYN_AUTHORED_ORIGIN_WHOLE && group.start >= previous_end);
                CHECK(open.role == LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER &&
                      open.start == group.start && open.length == 1);
                CHECK(close.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER &&
                      close.start == group.start + group.length - 1 && close.length == 1);
                previous_end = group.start + group.length;
                ++count;
            }
            if (count == invalid[i].count)
                found = true;
        }
        if (!found)
            fprintf(stderr, "invalid content collection: %s\n", invalid[i].source);
        CHECK(found);
        if (invalid[i].source[1] == 'd') /* \document */
        {
            litryn_authored_configuration_info kind;
            const litryn_authored_handle root = litryn_authored_result_root(f.authored);
            CHECK(litryn_authored_result_configuration(f.authored, root, &kind) == LITRYN_OK &&
                  kind.declaration_count == 1 && !kind.structurally_valid);
            litryn_authored_reference ref;
            CHECK(litryn_authored_result_reference(f.authored, root, 1, &ref) == LITRYN_OK &&
                  ref.kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION);
        }
        destroy_fixture(&f);
    }
    {
        const char bytes[] = "\xef\xbb\xbf\\pair{a\0b}{\xff}";
        lowering_fixture f;
        CHECK(parse_fixture(&f, bytes, sizeof(bytes) - 1) && lower_fixture(&f));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle call;
        litryn_authored_handle first;
        litryn_authored_handle second;
        CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                           LITRYN_AUTHORED_CONTENT, &root));
        CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
        CHECK(expect_child(f.authored, paragraph, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &call));
        CHECK(expect_entry(f.authored, call, 0, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
                           LITRYN_AUTHORED_CONTENT, &first));
        CHECK(expect_child(f.authored, paragraph, 1, LITRYN_AUTHORED_CONTENT, &second));
        CHECK(expect_origin(f.authored, first, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 8, 5, 0));
        CHECK(expect_origin(f.authored, second, 0, LITRYN_AUTHORED_ORIGIN_WHOLE, 13, 3, 0));
        destroy_fixture(&f);
    }
    /* Sibling count is not parser nesting depth: the call takes the first group and the other
     * 1023 are siblings in its paragraph. */
    char many[5 + 2 * 1024 + 1];
    memcpy(many, "\\pair", 5);
    for (size_t i = 0; i < 1024; ++i)
        memcpy(many + 5 + 2 * i, "{}", 2);
    many[sizeof(many) - 1] = 0;
    lowering_fixture f;
    CHECK(parse_fixture(&f, many, sizeof(many) - 1) && lower_fixture(&f));
    litryn_authored_handle root;
    litryn_authored_handle paragraph;
    litryn_authored_handle call;
    CHECK(expect_child(f.authored, litryn_authored_result_root(f.authored), 0,
                       LITRYN_AUTHORED_CONTENT, &root));
    CHECK(expect_child(f.authored, root, 0, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(expect_node(f.authored, paragraph, LITRYN_AUTHORED_PARAGRAPH, 1024, 0));
    CHECK(expect_child(f.authored, paragraph, 0, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &call));
    CHECK(expect_node(f.authored, call, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0, 1));
    CHECK(count_syntax_issues(f.authored) == 0);
    destroy_fixture(&f);
    return true;
}

/* A text atom written as a value is a call by its name there, which what takes the value refuses:
 * only text holds a space or a break. */
static bool text_atoms_as_values(void)
{
    static const char *const atoms[] = {"\\space", "\\space(thin)", "\\tab", "\\newline",
                                        "\\blankline"};
    static const char *const forms[][2] = {{"\\ref(", ")"},          {"\\block(align: ", "){a}"},
                                           {"\\call(k: (r: ", "))"}, {"\\call([1, ", "])"},
                                           {"\\call(-", ")"},        {"\\call(1 + ", ")"}};
    for (size_t i = 0; i < sizeof(atoms) / sizeof(atoms[0]) * (sizeof(forms) / sizeof(forms[0]));
         ++i)
    {
        const char *const *form = forms[i % (sizeof(forms) / sizeof(forms[0]))];
        char source[64];
        lowering_fixture f;
        size_t calls = 0;
        const int length = snprintf(source, sizeof(source), "%s%s%s", form[0],
                                    atoms[i / (sizeof(forms) / sizeof(forms[0]))], form[1]);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        CHECK(parse_fixture(&f, source, (size_t)length) && lower_fixture(&f));
        for (litryn_authored_handle h = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &h);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, h, &info) == LITRYN_OK);
            calls += info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        }
        CHECK(calls == 2 && count_syntax_issues(f.authored) == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool ordinary_unresolved_names(void)
{
    const struct
    {
        const char *source;
        size_t options, contents;
    } cases[] = {
        {"\\call", 0, 0},
        {"\\pair{A}{B}", 0, 1}, /* One body; {B} is text. */
        {"\\pair(label: \"T\"){A}{B}", 1, 1},
        {"\\vendor.pair(value: 12pt){A}{B}", 1, 1},
        {"\\Style{A}", 0, 1},
        {"\\styles{A}", 0, 1},
        {"\\call\r\n--note\r\n()\r\n-- =[gap]= \r\n{A}{B}", 0, 0},
        {"\\call\r(value: one)\r{A}\r-- [gap]\n {B}", 0, 0},
        {"\\call(value: one){A}\r-- [gap]\n {B}", 1, 1},
        {"\\call{A} {B}", 0, 1},
        {"\\call{A}\n\n{B}", 0, 1},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, cases[i].source, strlen(cases[i].source)) && lower_fixture(&f));
        CHECK(count_syntax_issues(f.authored) == 0);
        litryn_authored_handle call =
            find_kind(f.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
        litryn_authored_construct_info info;
        litryn_authored_node_info node;
        CHECK(litryn_authored_result_construct(f.authored, call, &info) == LITRYN_OK);
        CHECK(info.core_form == LITRYN_AUTHORED_CORE_NONE);
        CHECK(litryn_authored_result_node(f.authored, call, &node) == LITRYN_OK);
        CHECK(node.entry_count == cases[i].options + cases[i].contents);
        for (size_t j = 0; j < node.entry_count; ++j)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(f.authored, call, j, &entry) == LITRYN_OK);
            CHECK(entry.kind == (j < cases[i].options ? LITRYN_AUTHORED_ENTRY_ARGUMENT
                                                      : LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT));
            if (j >= cases[i].options)
            {
                litryn_authored_origin origin;
                CHECK(litryn_authored_result_origin(f.authored, entry.target, 0, &origin) ==
                      LITRYN_OK);
                CHECK(origin.length == 3 && cases[i].source[origin.start] == '{' &&
                      cases[i].source[origin.start + 1] == (j == cases[i].options ? 'A' : 'B') &&
                      cases[i].source[origin.start + 2] == '}');
            }
        }
        destroy_fixture(&f);
    }
    /* Unknown root calls remain unresolved objects rather than configuration or
     * executable definitions. Their source order does not select root Content. */
    lowering_fixture f;
    const char root[] = "\\pair{A}\n\\call(body)\n--note\n\\br\n--note\n\\document";
    CHECK(parse_fixture(&f, root, sizeof(root) - 1) && lower_fixture(&f));
    litryn_authored_configuration_info body;
    CHECK(litryn_authored_result_configuration(f.authored, litryn_authored_result_root(f.authored),
                                               &body) == LITRYN_OK);
    CHECK(body.declaration_count == 1 && body.structurally_valid);
    CHECK(count_syntax_issues(f.authored) == 0);
    destroy_fixture(&f);
    return true;
}

static bool local_style_contract(void)
{
    const struct
    {
        const char *source;
        size_t groups;
        bool valid;
    } cases[] = {
        {"\\format{Text}", 1, true},
        {"\\format(){Text}", 1, true}, /* Empty options mean nothing. */
        {"\\format(font-size: 9pt){}", 1, true},
        {"\\format\n(font-size: 9pt)\n-- note\n{Text}", 0, false},
        {"\\format\r\n(font-size: 9pt)\r\n{Text}", 0, false},
        {"\\format\r(font-size: 9pt)\r{Text}", 0, false},
        {"\\format(font-size: 9pt)\n-- note\n{Text}", 0, false},
        {"\\format(font-size: 9pt) {Text}", 1, true},
        {"\\format {Text}", 1, true},
        {"\\format", 0, false},
        {"\\format(font-size: 9pt)", 0, false},
        {"\\format(body: {Text})", 0, false},
        /* Any first value lowers as the subject; the format's reader refuses one that names
         * no style, located (litryn.document_evaluate). */
        {"\\format(9pt){Text}", 1, true},
        {"\\format(italic: true, italic: true){Text}", 1, false},
        {"\\format(){A}{B}{}", 1, true}, /* One body; later groups are text. */
        {"\\format(font-size: 9pt){", 1, false},
        {"\\format()\n\n{Independent}", 0, false},
        /* Unclosed, its body ends before a blank line (FRONTEND "Unclosed inline bodies"). */
        {"\\format{First.\n\nSecond.}", 1, false},
        {"Before \\format{First.\n\nSecond.} after", 1, false},
        {"\\strong{before \\format{\nContent\n} after}", 1, true},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        lowering_fixture f;
        CHECK(parse_fixture(&f, cases[i].source, strlen(cases[i].source)) && lower_fixture(&f));
        const litryn_authored_handle call =
            find_kind(f.authored, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, 0);
        litryn_authored_construct_info construct;
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_construct(f.authored, call, &construct) == LITRYN_OK &&
              construct.core_form == LITRYN_AUTHORED_CORE_STYLE);
        CHECK(litryn_authored_result_node(f.authored, call, &info) == LITRYN_OK);
        CHECK((info.flags == 0) == cases[i].valid);
        size_t groups = 0;
        size_t last = 0;
        for (size_t e = 0; e < info.entry_count; ++e)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(f.authored, call, e, &entry) == LITRYN_OK);
            if (entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                continue;
            litryn_authored_origin group;
            CHECK(litryn_authored_result_origin(f.authored, entry.target, 0, &group) == LITRYN_OK);
            CHECK(group.role == LITRYN_AUTHORED_ORIGIN_WHOLE && group.start >= last &&
                  cases[i].source[group.start] == '{');
            last = group.start + group.length;
            ++groups;
        }
        CHECK(groups == cases[i].groups);
        destroy_fixture(&f);
    }
    return true;
}

/* A call's whole is the call; the lines it takes up, where it stands on lines of its own, have the
 * indentation before it and the line end after it besides. A value not written is where it is
 * missing, both ways. */
static bool where_a_node_is_written(void)
{
    static const struct
    {
        const char *source, *whole, *lines;
        litryn_authored_kind kind;
    } cases[] = {
        {"A\n\n  \\paragraph{B}\n\nC", "\\paragraph{B}", "  \\paragraph{B}\n",
         LITRYN_AUTHORED_CONSTRUCT_INVOCATION},
        {"A \\paragraph{B}\nC", "\\paragraph{B}", "\\paragraph{B}",
         LITRYN_AUTHORED_CONSTRUCT_INVOCATION},
        {"\\paragraph{B}", "\\paragraph{B}", "\\paragraph{B}",
         LITRYN_AUTHORED_CONSTRUCT_INVOCATION},
        {"\\paragraph(x: ){B}", "", "", LITRYN_AUTHORED_MISSING},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const char *source = cases[i].source;
        lowering_fixture f;
        CHECK(parse_fixture(&f, source, strlen(source)) && lower_fixture(&f));
        const litryn_authored_handle node = find_kind(f.authored, cases[i].kind, 0);
        litryn_authored_origin whole, lines;
        CHECK(litryn_authored_result_whole(f.authored, node, &whole) == LITRYN_OK &&
              litryn_authored_result_lines(f.authored, node, &lines) == LITRYN_OK);
        const bool written = cases[i].kind != LITRYN_AUTHORED_MISSING;
        const size_t missing = strcspn(source, ")");
        CHECK(whole.length == strlen(cases[i].whole) && lines.length == strlen(cases[i].lines) &&
              whole.start ==
                  (written ? (size_t)(strstr(source, cases[i].whole) - source) : missing) &&
              lines.start ==
                  (written ? (size_t)(strstr(source, cases[i].lines) - source) : missing));
        destroy_fixture(&f);
    }
    return true;
}

bool test_lowering(void)
{
    CHECK(local_style_contract());
    CHECK(root_configuration());
    CHECK(native_option_issue_origins());
    CHECK(misplaced_commands());
    CHECK(named_option_work());
    CHECK(ordinary_unresolved_names());
    CHECK(text_atoms_as_values());
    CHECK(one_body_then_sibling_groups());
    CHECK(where_a_node_is_written());
    CHECK(horizontal_fragments());
    CHECK(explicit_space_fragments() && hard_break_fragments());
    CHECK(subject_written_by_name());
    CHECK(detailed_text_mapping());
    CHECK(detailed_recursive_bindings());
    CHECK(detailed_malformed_sibling());
    CHECK(logical_comparator_negative_control());
    CHECK(example_shapes());
    CHECK(lua_and_content_value());

    CHECK(literals_and_origins());
    CHECK(determinism_and_compaction());
    CHECK(incremental_equivalence());
    CHECK(arbitrary_bytes_and_stale());
    CHECK(empty_and_invalid_arguments());
    CHECK(result_lifetime_independence());
    CHECK(exhaustive_syntax_inventory());
    CHECK(core_tags());
    CHECK(malformed_corpus());
    CHECK(fragmented_source());
    CHECK(large_text());
    CHECK(standalone_comment_placement());
    CHECK(generic_paragraph_name());
    CHECK(deep_content());
    CHECK(allocation_failures());
    return true;
}

#ifdef LITRYN_LOWERING_STANDALONE
int main(void)
{
    return test_lowering() ? 0 : 1;
}
#endif
