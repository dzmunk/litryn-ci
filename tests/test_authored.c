#include "test.h"

#include <string.h>

#include "authored_internal.h"

static litryn_authored_builder_links links_with_origin(const litryn_u32 *origin)
{
    litryn_authored_builder_links links = {0};
    links.origins = origin;
    links.origin_count = 1;
    return links;
}

static bool add_source_and_origins(litryn_authored_builder *builder, size_t length,
                                   bool shifted_groups, litryn_u32 *out_whole,
                                   litryn_u32 *out_insertion, litryn_authored_name *out_name)
{
    litryn_u32 source_index;
    litryn_u32 group;
    litryn_u32 segment;
    if (litryn_authored_builder_add_source(
            builder, (litryn_authored_source_entry){{UINT64_C(17)}, 1, length}, &source_index) !=
        LITRYN_OK)
    {
        return false;
    }
    if (shifted_groups)
    {
        litryn_u32 unused_group;
        litryn_u32 unused_origin;
        if (litryn_authored_builder_add_origin_group(builder, source_index, length, 0,
                                                     &unused_group) != LITRYN_OK ||
            litryn_authored_builder_add_origin(builder, unused_group, 0, 0,
                                               LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 9,
                                               &unused_origin) != LITRYN_OK)
        {
            return false;
        }
    }
    if (litryn_authored_builder_add_origin_group(builder, source_index, 0, length, &group) !=
            LITRYN_OK ||
        litryn_authored_builder_add_origin(builder, group, 0, length == 0 ? 0 : 1,
                                           LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                                           out_whole) != LITRYN_OK ||
        litryn_authored_builder_add_origin(builder, group, length, 0,
                                           LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 0,
                                           out_insertion) != LITRYN_OK ||
        litryn_authored_builder_add_origin(builder, group, 0, length == 0 ? 0 : 1,
                                           LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT, 0,
                                           &segment) != LITRYN_OK ||
        litryn_authored_builder_add_name(builder, &segment, 1, out_name) != LITRYN_OK)
    {
        return false;
    }
    return true;
}

static bool finish_document(litryn_authored_builder *builder,
                            const litryn_authored_handle *children, size_t child_count,
                            litryn_u32 origin, litryn_authored_result **out_result)
{
    litryn_authored_handle content;
    litryn_authored_handle document;
    litryn_authored_builder_links links = links_with_origin(&origin);
    links.children = children;
    links.child_count = child_count;
    if (litryn_authored_builder_add_plain(builder, LITRYN_AUTHORED_CONTENT, &links, &content) !=
        LITRYN_OK)
        return false;
    const litryn_authored_reference reference = {LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT, content};
    links = links_with_origin(&origin);
    links.children = &content;
    links.child_count = 1;
    links.references = &reference;
    links.reference_count = 1;
    return litryn_authored_builder_add_document(builder, (litryn_authored_document_payload){0},
                                                &links, &document) == LITRYN_OK &&
           litryn_authored_builder_set_root(builder, document) == LITRYN_OK &&
           litryn_authored_builder_finish(builder, out_result) == LITRYN_OK;
}

static bool build_small_result(litryn_allocator allocator, bool shifted_groups,
                               litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_u32 whole;
    litryn_u32 insertion;
    litryn_authored_name name;
    litryn_authored_handle text;
    litryn_authored_handle paragraph;
    litryn_authored_fragment_record fragment;
    litryn_authored_builder_links links;
    bool success = false;
    if (litryn_authored_builder_init(&builder, allocator) != LITRYN_OK)
    {
        return false;
    }
    if (!add_source_and_origins(&builder, 8, shifted_groups, &whole, &insertion, &name))
    {
        goto done;
    }
    (void)insertion;
    (void)name;
    fragment = (litryn_authored_fragment_record){whole, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                 LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    links = links_with_origin(&whole);
    if (litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &text) != LITRYN_OK)
    {
        goto done;
    }
    links = links_with_origin(&whole);
    links.children = &text;
    links.child_count = 1;
    if (litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_PARAGRAPH, &links,
                                          &paragraph) != LITRYN_OK ||
        !finish_document(&builder, &paragraph, 1, whole, out_result))
    {
        goto done;
    }
    success = true;
done:
    litryn_authored_builder_destroy(&builder);
    return success;
}

static bool build_comparison_result(bool reverse, litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_authored_handle text;
    litryn_authored_handle number;
    litryn_authored_handle ordered[2];
    litryn_authored_fragment_record fragment;
    litryn_authored_builder_links links;
    litryn_authored_number_payload number_payload = {LITRYN_AUTHORED_NUMBER_INTEGER, 0};
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    bool success = false;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    if (!add_source_and_origins(&builder, 8, reverse, &whole, &insertion, &name))
    {
        goto done;
    }
    (void)insertion;
    (void)name;
    fragment = (litryn_authored_fragment_record){whole, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                 LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    links = links_with_origin(&whole);
    if (!reverse)
    {
        if (litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &text) != LITRYN_OK ||
            litryn_authored_builder_add_number(&builder, number_payload, &links, &number) !=
                LITRYN_OK)
        {
            goto done;
        }
    }
    else
    {
        if (litryn_authored_builder_add_number(&builder, number_payload, &links, &number) !=
                LITRYN_OK ||
            litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &text) != LITRYN_OK)
        {
            goto done;
        }
    }
    ordered[0] = text;
    ordered[1] = number;
    if (!finish_document(&builder, ordered, 2, whole, out_result))
    {
        goto done;
    }
    success = true;
done:
    litryn_authored_builder_destroy(&builder);
    return success;
}

static bool test_basic_queries_and_source_access(void)
{
    static const unsigned char bytes[] = "abcdefgh";
    litryn_authored_result *result = NULL;
    litryn_source *source = NULL;
    litryn_authored_handle root;
    litryn_authored_handle content;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_node_info info;
    litryn_authored_origin origin;
    litryn_authored_text_fragment fragment;
    litryn_authored_configuration_info configuration;
    unsigned char copied = 0;
    litryn_source_edit edit = {8, 0, "!", 1};
    CHECK(build_small_result(litryn_allocator_system(), false, &result));
    CHECK(litryn_authored_result_contract_version(result) == LITRYN_AUTHORED_CONTRACT_VERSION);
    --result->contract_version;
    CHECK(litryn_authored_result_check(result) != LITRYN_OK);
    ++result->contract_version;
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_source_count(result) == 1);
    CHECK(litryn_authored_result_node_count(result) == 4);
    root = litryn_authored_result_root(result);
    CHECK(litryn_authored_result_node(result, root, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_DOCUMENT && info.child_count == 1 &&
          info.reference_count == 1);
    CHECK(litryn_authored_result_configuration(result, root, &configuration) == LITRYN_OK &&
          configuration.declaration_count == 0 && !configuration.structurally_valid);
    CHECK(litryn_authored_result_child(result, root, 0, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(result, content, 0, &paragraph) == LITRYN_OK);
    CHECK(litryn_authored_result_child(result, paragraph, 0, &text) == LITRYN_OK);
    CHECK(litryn_authored_result_text_fragment(result, text, 0, &fragment) == LITRYN_OK);
    CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES);
    CHECK(litryn_authored_result_origin(result, text, 0, &origin) == LITRYN_OK);
    CHECK(origin.source_entry == 0 && origin.start == 0 && origin.length == 1);
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
          LITRYN_OK);
    CHECK(litryn_authored_result_validate_source(result, 0, (litryn_source_id){17}, source) ==
          LITRYN_OK);
    CHECK(litryn_authored_result_copy_origin(result, &origin, (litryn_source_id){17}, source,
                                             &copied) == LITRYN_OK &&
          copied == 'a');
    CHECK(litryn_source_compact(source, litryn_source_revision(source)) == LITRYN_OK);
    CHECK(litryn_authored_result_validate_source(result, 0, (litryn_source_id){17}, source) ==
          LITRYN_OK);
    CHECK(litryn_authored_result_validate_source(result, 0, (litryn_source_id){18}, source) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) == LITRYN_OK);
    CHECK(litryn_authored_result_validate_source(result, 0, (litryn_source_id){17}, source) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_source_destroy(source);
    litryn_authored_result_destroy(result);
    return true;
}

static bool add_taxonomy_node(litryn_authored_builder *builder, litryn_authored_kind kind,
                              litryn_u32 origin, litryn_u32 insertion, litryn_authored_name name,
                              litryn_authored_handle content_value_target,
                              litryn_authored_handle *out)
{
    const litryn_u32 selected_origin = kind == LITRYN_AUTHORED_MISSING ? insertion : origin;
    litryn_authored_builder_issue issue = {LITRYN_AUTHORED_ISSUE_SYNTAX, (litryn_u32)kind,
                                           selected_origin};
    litryn_authored_builder_links links = links_with_origin(&selected_origin);
    litryn_authored_fragment_record fragment = {origin, LITRYN_AUTHORED_INDEX_NONE, 0, 0};
    if (kind == LITRYN_AUTHORED_MISSING ||
        (kind >= LITRYN_AUTHORED_INVALID_CONTENT && kind <= LITRYN_AUTHORED_INVALID_FIELD))
    {
        links.issues = &issue;
        links.issue_count = 1;
        links.flags = LITRYN_AUTHORED_NODE_ERROR |
                      (kind == LITRYN_AUTHORED_MISSING ? LITRYN_AUTHORED_NODE_INCOMPLETE : 0);
    }
    switch (litryn_authored_payload_family_for_kind(kind))
    {
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            if (kind == LITRYN_AUTHORED_CONTENT_VALUE)
            {
                links.children = &content_value_target;
                links.child_count = 1;
                return litryn_authored_builder_add_plain(builder, kind, &links, out) == LITRYN_OK;
            }
            return litryn_authored_builder_add_plain(builder, kind, &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
            fragment.kind = LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
            return litryn_authored_builder_add_text(builder, &fragment, 1, &links, out) ==
                   LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_STRING:
            fragment.kind = LITRYN_AUTHORED_STRING_LITERAL_BYTES;
            return litryn_authored_builder_add_string(builder, &fragment, 1, &links, out) ==
                   LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_LUA:
            return litryn_authored_builder_add_lua(builder, (litryn_authored_lua_payload){true},
                                                   &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
            return litryn_authored_builder_add_construct(
                       builder, kind,
                       (litryn_authored_construct_payload){name.index, LITRYN_AUTHORED_CORE_NONE},
                       &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
            return litryn_authored_builder_add_binding(
                       builder, kind, (litryn_authored_binding_payload){name.index}, &links, out) ==
                   LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
            return litryn_authored_builder_add_number(
                       builder,
                       (litryn_authored_number_payload){LITRYN_AUTHORED_NUMBER_DECIMAL,
                                                        LITRYN_AUTHORED_NUMBER_HAS_FRACTION},
                       &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
            /* A sentinel's only value is none (0); a Boolean's 1 is true. */
            return litryn_authored_builder_add_scalar(
                       builder, kind, kind == LITRYN_AUTHORED_SENTINEL_LITERAL ? 0 : 1, &links,
                       out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
            return litryn_authored_builder_add_named(builder, kind, name, &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
            return litryn_authored_builder_add_expression(
                       builder, kind, LITRYN_AUTHORED_OPERATOR_ADD, &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
            return litryn_authored_builder_add_missing(
                       builder,
                       (litryn_authored_missing_payload){LITRYN_AUTHORED_MISSING_VALUE, false, 0},
                       &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
            return litryn_authored_builder_add_invalid(
                       builder, kind,
                       (litryn_authored_invalid_kind)(kind - LITRYN_AUTHORED_INVALID_CONTENT),
                       &links, out) == LITRYN_OK;
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
            break;
    }
    return false;
}

static bool test_taxonomy_and_errors(void)
{
    litryn_authored_builder builder;
    litryn_authored_result *result = NULL;
    litryn_authored_handle children[64];
    litryn_authored_handle text = litryn_authored_handle_null();
    litryn_authored_handle string = litryn_authored_handle_null();
    litryn_authored_handle missing = litryn_authored_handle_null();
    litryn_authored_handle invalid = litryn_authored_handle_null();
    litryn_authored_handle nodes[LITRYN_AUTHORED_LUA + 1] = {{0}};
    litryn_authored_handle content_value_target;
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    size_t child_count = 0;
    bool seen[LITRYN_AUTHORED_LUA + 1] = {false};
    litryn_authored_measurement measurement;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 64, false, &whole, &insertion, &name));
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                            &(litryn_authored_builder_links){0},
                                            &content_value_target) == LITRYN_OK);
    seen[LITRYN_AUTHORED_CONTENT] = true;
    {
        litryn_u32 second_source;
        litryn_u32 second_group;
        litryn_u32 second_origin;
        CHECK(litryn_authored_builder_add_source(
                  &builder, (litryn_authored_source_entry){{UINT64_C(29)}, 7, 3}, &second_source) ==
              LITRYN_OK);
        CHECK(litryn_authored_builder_add_origin_group(&builder, second_source, 0, 3,
                                                       &second_group) == LITRYN_OK);
        CHECK(litryn_authored_builder_add_origin(&builder, second_group, 0, 3,
                                                 LITRYN_AUTHORED_ORIGIN_INVALID_BYTES, 0,
                                                 &second_origin) == LITRYN_OK);
        (void)second_origin;
    }
    for (litryn_authored_kind kind = LITRYN_AUTHORED_PARAGRAPH; kind <= LITRYN_AUTHORED_LUA;
         kind = (litryn_authored_kind)(kind + 1))
    {
        litryn_authored_handle node;
        if (kind == LITRYN_AUTHORED_CONTENT)
        {
            continue;
        }
        CHECK(
            add_taxonomy_node(&builder, kind, whole, insertion, name, content_value_target, &node));
        children[child_count++] = node;
        nodes[kind] = node;
        seen[kind] = true;
        if (kind == LITRYN_AUTHORED_TEXT)
        {
            text = node;
        }
        else if (kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            string = node;
        }
        else if (kind == LITRYN_AUTHORED_MISSING)
        {
            missing = node;
        }
        else if (kind == LITRYN_AUTHORED_INVALID_EXPRESSION)
        {
            invalid = node;
        }
    }
    CHECK(finish_document(&builder, children, child_count, whole, &result));
    litryn_authored_builder_destroy(&builder);
    seen[LITRYN_AUTHORED_DOCUMENT] = true;
    for (size_t index = 0; index < sizeof(seen) / sizeof(seen[0]); ++index)
    {
        CHECK(seen[index]);
    }
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_source_count(result) == 2);
    {
        size_t count;
        litryn_authored_text_fragment text_fragment;
        litryn_authored_string_fragment string_fragment;
        CHECK(litryn_authored_result_text_fragment_count(result, text, &count) == LITRYN_OK &&
              count == 1);
        CHECK(litryn_authored_result_text_fragment(result, text, 0, &text_fragment) == LITRYN_OK);
        CHECK(text_fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES);
        CHECK(litryn_authored_result_string_fragment_count(result, string, &count) == LITRYN_OK &&
              count == 1);
        CHECK(litryn_authored_result_string_fragment(result, string, 0, &string_fragment) ==
              LITRYN_OK);
        CHECK(string_fragment.kind == LITRYN_AUTHORED_STRING_LITERAL_BYTES);
        CHECK(litryn_authored_result_text_fragment_count(result, text, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_result_string_fragment_count(result, string, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    {
        litryn_authored_missing_kind missing_kind;
        litryn_authored_invalid_kind invalid_kind;
        bool has_expected;
        unsigned char expected;
        CHECK(litryn_authored_result_missing(result, missing, &missing_kind, &has_expected,
                                             &expected) == LITRYN_OK);
        CHECK(missing_kind == LITRYN_AUTHORED_MISSING_VALUE && !has_expected);
        CHECK(litryn_authored_result_invalid(result, invalid, &invalid_kind) == LITRYN_OK);
        CHECK(invalid_kind == LITRYN_AUTHORED_INVALID_DOMAIN_EXPRESSION);
    }
    measurement = litryn_authored_measure(result);
    CHECK(measurement.nodes == child_count + 3);
    CHECK(measurement.text_fragments == 1 && measurement.string_fragments == 1);
    CHECK(measurement.names == 1);
    CHECK(measurement.issues == 6);
    {
        litryn_authored_name queried_name;
        litryn_authored_origin segment_origin;
        litryn_authored_lua_info raw;
        litryn_authored_construct_info construct;
        litryn_authored_number_info number;
        litryn_authored_operator operator_kind;
        litryn_u32 scalar;
        size_t segment_count;
        CHECK(litryn_authored_result_name(result, nodes[LITRYN_AUTHORED_SYMBOL], &queried_name) ==
              LITRYN_OK);
        CHECK(litryn_authored_result_name_segment_count(result, queried_name, &segment_count) ==
                  LITRYN_OK &&
              segment_count == 1);
        CHECK(litryn_authored_result_name_segment(result, queried_name, 0, &segment_origin) ==
                  LITRYN_OK &&
              segment_origin.role == LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT);
        CHECK(litryn_authored_result_lua(result, nodes[LITRYN_AUTHORED_LUA], &raw) == LITRYN_OK &&
              raw.complete);
        CHECK(litryn_authored_result_construct(result, nodes[LITRYN_AUTHORED_CONSTRUCT_INVOCATION],
                                               &construct) == LITRYN_OK &&
              construct.has_name && construct.core_form == LITRYN_AUTHORED_CORE_NONE &&
              construct.complete && construct.closes);
        CHECK(litryn_authored_result_construct(result, nodes[LITRYN_AUTHORED_CONSTRUCT_INVOCATION],
                                               NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_result_construct(result, text, &construct) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              construct.closes);
        CHECK(litryn_authored_result_number(result, nodes[LITRYN_AUTHORED_NUMBER_LITERAL],
                                            &number) == LITRYN_OK);
        CHECK(number.category == LITRYN_AUTHORED_NUMBER_DECIMAL && number.has_fraction);
        CHECK(litryn_authored_result_scalar(result, nodes[LITRYN_AUTHORED_BOOLEAN_LITERAL],
                                            &scalar) == LITRYN_OK &&
              scalar == 1);
        CHECK(litryn_authored_result_operator(result, nodes[LITRYN_AUTHORED_BINARY],
                                              &operator_kind) == LITRYN_OK &&
              operator_kind == LITRYN_AUTHORED_OPERATOR_ADD);
        {
            litryn_authored_node_info content_value_info;
            CHECK(litryn_authored_result_node(result, nodes[LITRYN_AUTHORED_CONTENT_VALUE],
                                              &content_value_info) == LITRYN_OK);
            CHECK(content_value_info.child_count == 1 && content_value_info.reference_count == 0);
        }
    }
    {
        litryn_authored_issue issue;
        CHECK(litryn_authored_result_issue(result, missing, 0, &issue) == LITRYN_OK);
        CHECK(issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX && issue.has_origin &&
              issue.origin.length == 0);
    }
    {
        litryn_authored_node_record *root =
            (litryn_authored_node_record *)(uintptr_t)litryn_authored_table_get(&result->nodes,
                                                                                result->root.index);
        const litryn_authored_range saved = root->children;
        litryn_authored_reference *body_reference =
            (litryn_authored_reference *)(uintptr_t)litryn_authored_table_get(
                &result->references, root->references.start);
        const litryn_authored_reference saved_reference = *body_reference;
        const litryn_u32 saved_flags = root->flags;
        litryn_authored_node_record *content_value =
            (litryn_authored_node_record *)(uintptr_t)litryn_authored_table_get(
                &result->nodes, nodes[LITRYN_AUTHORED_CONTENT_VALUE].index);
        const litryn_authored_range saved_content_children = content_value->children;
        root->children.count = 0;
        CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
        root->children = saved;
        CHECK(litryn_authored_result_check(result) == LITRYN_OK);
        body_reference->kind = LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION;
        CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
        *body_reference = saved_reference;
        root->flags ^= LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
        CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
        root->flags = saved_flags;
        CHECK(litryn_authored_result_check(result) == LITRYN_OK);
        content_value->children.count = 0;
        CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
        content_value->children = saved_content_children;
        CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    }
    litryn_authored_result_destroy(result);
    return true;
}

static bool test_root_and_logical_comparison(void)
{
    litryn_authored_result *result = NULL;
    CHECK(build_small_result(litryn_allocator_system(), false, &result));
    litryn_authored_handle content;
    litryn_authored_configuration_info configuration;
    CHECK(litryn_authored_result_root_content(result, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_configuration(result, litryn_authored_result_root(result),
                                               &configuration) == LITRYN_OK);
    CHECK(configuration.declaration_count == 0 && !configuration.structurally_valid);
    litryn_authored_result_destroy(result);
    {
        litryn_authored_result *left = NULL;
        litryn_authored_result *right = NULL;
        bool equal = false;
        CHECK(build_comparison_result(false, &left));
        CHECK(build_comparison_result(true, &right));
        CHECK(litryn_authored_result_equal(left, right, &equal) == LITRYN_OK);
        CHECK(equal);
        litryn_authored_result_destroy(right);
        litryn_authored_result_destroy(left);
    }

    return true;
}

static bool test_structured_entries(void)
{
    litryn_authored_builder builder;
    litryn_authored_result *result = NULL;
    litryn_authored_name name;
    litryn_authored_name qualified_name;
    litryn_u32 whole;
    litryn_u32 insertion;
    litryn_u32 name_origins[2];
    litryn_authored_builder_links links;
    litryn_authored_handle number;
    litryn_authored_handle divisor;
    litryn_authored_handle dividend;
    litryn_authored_handle binary;
    litryn_authored_handle missing;
    litryn_authored_handle direct;
    litryn_authored_handle computed;
    litryn_authored_handle record;
    litryn_authored_handle positional;
    litryn_authored_handle body;
    litryn_authored_handle second_input;
    litryn_authored_handle construct;
    litryn_authored_handle binding;
    litryn_authored_handle style_content;
    litryn_authored_handle style;
    litryn_authored_handle recovery_content;
    litryn_authored_handle second_style;
    litryn_authored_handle top[3];
    litryn_authored_entry entries[3];
    litryn_authored_node_info info;
    litryn_authored_number_info number_info;
    litryn_authored_operator operator_kind;
    litryn_authored_name queried_name;
    size_t segment_count;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 64, false, &whole, &insertion, &name));
    CHECK(litryn_authored_builder_add_origin(&builder, 0, 1, 2, LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT,
                                             0, &name_origins[0]) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(&builder, 0, 4, 3, LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT,
                                             1, &name_origins[1]) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_name(&builder, name_origins, 2, &qualified_name) ==
          LITRYN_OK);
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_number(
              &builder,
              (litryn_authored_number_payload){LITRYN_AUTHORED_NUMBER_PERCENTAGE,
                                               LITRYN_AUTHORED_NUMBER_HAS_PERCENT},
              &links, &number) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_number(
              &builder, (litryn_authored_number_payload){LITRYN_AUTHORED_NUMBER_INTEGER, 0}, &links,
              &dividend) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_number(
              &builder, (litryn_authored_number_payload){LITRYN_AUTHORED_NUMBER_INTEGER, 0}, &links,
              &divisor) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_OPERAND, dividend};
    entries[1] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_OPERAND, divisor};
    links.entries = entries;
    links.entry_count = 2;
    CHECK(litryn_authored_builder_add_expression(&builder, LITRYN_AUTHORED_BINARY,
                                                 LITRYN_AUTHORED_OPERATOR_DIVIDE, &links,
                                                 &binary) == LITRYN_OK);
    links = links_with_origin(&insertion);
    CHECK(litryn_authored_builder_add_missing(
              &builder, (litryn_authored_missing_payload){LITRYN_AUTHORED_MISSING_VALUE, false, 0},
              &links, &missing) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_VALUE, number};
    links = links_with_origin(&whole);
    links.entries = entries;
    links.entry_count = 1;
    CHECK(litryn_authored_builder_add_binding(&builder, LITRYN_AUTHORED_BINDING,
                                              (litryn_authored_binding_payload){name.index}, &links,
                                              &direct) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_VALUE, binary};
    links.entries = entries;
    CHECK(litryn_authored_builder_add_binding(&builder, LITRYN_AUTHORED_BINDING,
                                              (litryn_authored_binding_payload){name.index}, &links,
                                              &computed) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_FIELD, direct};
    entries[1] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_FIELD, computed};
    links.entries = entries;
    links.entry_count = 2;
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_RECORD, &links, &record) ==
          LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_VALUE, record};
    links.entries = entries;
    links.entry_count = 1;
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_POSITIONAL_ARGUMENT, &links,
                                            &positional) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                            &(litryn_authored_builder_links){0},
                                            &body) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                            &(litryn_authored_builder_links){0},
                                            &second_input) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_ARGUMENT, positional};
    entries[1] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, body};
    entries[2] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, second_input};
    links = links_with_origin(&whole);
    links.entries = entries;
    links.entry_count = 3;
    CHECK(litryn_authored_builder_add_construct(
              &builder, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
              (litryn_authored_construct_payload){qualified_name.index, LITRYN_AUTHORED_CORE_NONE},
              &links, &construct) == LITRYN_OK);
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_binding(&builder, LITRYN_AUTHORED_BINDING,
                                              (litryn_authored_binding_payload){name.index}, &links,
                                              &binding) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                            &(litryn_authored_builder_links){0},
                                            &style_content) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_ARGUMENT, binding};
    entries[1] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, style_content};
    links = links_with_origin(&whole);
    links.entries = entries;
    links.entry_count = 2;
    CHECK(litryn_authored_builder_add_construct(
              &builder, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
              (litryn_authored_construct_payload){name.index, LITRYN_AUTHORED_CORE_NONE}, &links,
              &style) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_RECOVERY, missing};
    links = links_with_origin(&whole);
    links.entries = entries;
    links.entry_count = 1;
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT, &links,
                                            &recovery_content) == LITRYN_OK);
    entries[0] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, recovery_content};
    links.entries = entries;
    CHECK(litryn_authored_builder_add_construct(
              &builder, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
              (litryn_authored_construct_payload){name.index, LITRYN_AUTHORED_CORE_NONE}, &links,
              &second_style) == LITRYN_OK);
    top[0] = construct;
    top[1] = style;
    top[2] = second_style;
    CHECK(finish_document(&builder, top, 3, whole, &result));
    litryn_authored_builder_destroy(&builder);
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_node(result, record, &info) == LITRYN_OK && info.entry_count == 2);
    CHECK(litryn_authored_result_entry(result, record, 0, &entries[0]) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(result, record, 1, &entries[1]) == LITRYN_OK);
    CHECK(entries[0].kind == LITRYN_AUTHORED_ENTRY_FIELD &&
          litryn_authored_handle_equal(entries[0].target, direct));
    CHECK(entries[1].kind == LITRYN_AUTHORED_ENTRY_FIELD &&
          litryn_authored_handle_equal(entries[1].target, computed));
    CHECK(litryn_authored_result_node(result, construct, &info) == LITRYN_OK &&
          info.entry_count == 3);
    CHECK(litryn_authored_result_entry(result, construct, 1, &entries[0]) == LITRYN_OK &&
          entries[0].kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
          litryn_authored_handle_equal(entries[0].target, body));
    CHECK(litryn_authored_result_entry(result, construct, 2, &entries[0]) == LITRYN_OK &&
          entries[0].kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
          litryn_authored_handle_equal(entries[0].target, second_input));
    CHECK(litryn_authored_result_number(result, number, &number_info) == LITRYN_OK);
    CHECK(number_info.category == LITRYN_AUTHORED_NUMBER_PERCENTAGE && number_info.has_percentage);
    CHECK(litryn_authored_result_operator(result, binary, &operator_kind) == LITRYN_OK &&
          operator_kind == LITRYN_AUTHORED_OPERATOR_DIVIDE);
    CHECK(litryn_authored_result_name(result, construct, &queried_name) == LITRYN_OK);
    CHECK(litryn_authored_result_name_segment_count(result, queried_name, &segment_count) ==
              LITRYN_OK &&
          segment_count == 2);
    /* Corrupt each ownership relation family, then restore the exact record.
     * Release-mode checking must reject it without indexing traversal scratch. */
    litryn_authored_handle *child =
        (litryn_authored_handle *)(uintptr_t)litryn_authored_table_get(&result->children, 0);
    litryn_authored_entry *entry =
        (litryn_authored_entry *)(uintptr_t)litryn_authored_table_get(&result->entries, 0);
    CHECK(child != NULL && entry != NULL);
    const litryn_authored_handle saved_child = *child;
    const litryn_authored_entry saved_entry = *entry;
    *child = litryn_authored_handle_null();
    CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
    *child = saved_child;
    entry->target.index = (litryn_u32)result->nodes.count;
    CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_INVALID_ARGUMENT);
    *entry = saved_entry;
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    litryn_authored_result_destroy(result);
    return true;
}

static bool test_content_argument_builder_rejections(void)
{
    for (size_t invalid = 0; invalid < 3; ++invalid)
    {
        litryn_authored_builder builder;
        litryn_u32 whole;
        litryn_u32 insertion;
        litryn_authored_name name;
        litryn_authored_handle first;
        litryn_authored_handle second;
        litryn_authored_handle output = litryn_authored_handle_null();
        CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
        CHECK(add_source_and_origins(&builder, 16, false, &whole, &insertion, &name));
        CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                                &(litryn_authored_builder_links){0},
                                                &first) == LITRYN_OK);
        CHECK(litryn_authored_builder_add_plain(
                  &builder, invalid == 1 ? LITRYN_AUTHORED_PARAGRAPH : LITRYN_AUTHORED_CONTENT,
                  &(litryn_authored_builder_links){0}, &second) == LITRYN_OK);
        const litryn_authored_entry entries[] = {
            {LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, first},
            {invalid == 0 ? LITRYN_AUTHORED_ENTRY_ARGUMENT : LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT,
             second}};
        litryn_authored_builder_links links = links_with_origin(&whole);
        links.entries = entries;
        links.entry_count = 2;
        const size_t blocks = builder.nodes.blocks.length;
        if (invalid == 2)
        {
            /* The handle is in range, but its backing block is absent. */
            builder.nodes.blocks.length = 0;
        }
        CHECK(litryn_authored_builder_add_construct(
                  &builder, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
                  (litryn_authored_construct_payload){name.index, LITRYN_AUTHORED_CORE_NONE},
                  &links, &output) == LITRYN_ERROR_INVALID_ARGUMENT);
        builder.nodes.blocks.length = blocks;
        CHECK(!litryn_authored_handle_is_valid(output));
        litryn_authored_builder_destroy(&builder);
    }
    return true;
}

static bool test_fragment_models(void)
{
    litryn_authored_builder builder;
    litryn_authored_result *result = NULL;
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    litryn_u32 literal;
    litryn_u32 escape_pair;
    litryn_u32 escaped_byte;
    litryn_u32 newline;
    litryn_u32 invalid;
    litryn_authored_fragment_record text_fragments[4];
    litryn_authored_fragment_record string_fragments[4];
    litryn_authored_handle text;
    litryn_authored_handle string;
    litryn_authored_handle children[2];
    litryn_authored_builder_links links;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 12, false, &whole, &insertion, &name));
    CHECK(litryn_authored_builder_add_origin(
              &builder, 0, 0, 2, LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT, 0, &literal) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(&builder, 0, 2, 2, LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR,
                                             0, &escape_pair) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(&builder, 0, 3, 1, LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE,
                                             0, &escaped_byte) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(&builder, 0, 4, 2,
                                             LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE, 0,
                                             &newline) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(
              &builder, 0, 6, 2, LITRYN_AUTHORED_ORIGIN_INVALID_BYTES, 0, &invalid) == LITRYN_OK);
    text_fragments[0] = (litryn_authored_fragment_record){literal, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                          LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    text_fragments[1] = (litryn_authored_fragment_record){escape_pair, escaped_byte, '!',
                                                          LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION};
    text_fragments[2] = (litryn_authored_fragment_record){newline, LITRYN_AUTHORED_INDEX_NONE, ' ',
                                                          LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE};
    text_fragments[3] = (litryn_authored_fragment_record){invalid, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                          LITRYN_AUTHORED_TEXT_INVALID};
    string_fragments[0] = (litryn_authored_fragment_record){literal, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                            LITRYN_AUTHORED_STRING_LITERAL_BYTES};
    string_fragments[1] = (litryn_authored_fragment_record){escape_pair, escaped_byte, '\n',
                                                            LITRYN_AUTHORED_STRING_KNOWN_ESCAPE};
    string_fragments[2] = (litryn_authored_fragment_record){
        escape_pair, escaped_byte, UINT32_C(0x41), LITRYN_AUTHORED_STRING_UNICODE_ESCAPE};
    string_fragments[3] = (litryn_authored_fragment_record){invalid, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                            LITRYN_AUTHORED_STRING_INVALID};
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_text(&builder, text_fragments, 4, &links, &text) ==
          LITRYN_OK);
    CHECK(litryn_authored_builder_add_string(&builder, string_fragments, 4, &links, &string) ==
          LITRYN_OK);
    children[0] = text;
    children[1] = string;
    CHECK(finish_document(&builder, children, 2, whole, &result));
    litryn_authored_builder_destroy(&builder);
    for (size_t index = 0; index < 4; ++index)
    {
        litryn_authored_text_fragment text_fragment;
        litryn_authored_string_fragment string_fragment;
        CHECK(litryn_authored_result_text_fragment(result, text, index, &text_fragment) ==
              LITRYN_OK);
        CHECK(litryn_authored_result_string_fragment(result, string, index, &string_fragment) ==
              LITRYN_OK);
        CHECK((litryn_u32)text_fragment.kind == text_fragments[index].kind);
        CHECK((litryn_u32)string_fragment.kind == string_fragments[index].kind);
    }
    {
        litryn_authored_text_fragment escaped;
        litryn_authored_text_fragment whitespace;
        CHECK(litryn_authored_result_text_fragment(result, text, 1, &escaped) == LITRYN_OK);
        CHECK(escaped.value == '!' && escaped.has_secondary_origin && escaped.origin.length == 2 &&
              escaped.secondary_origin.length == 1);
        CHECK(litryn_authored_result_text_fragment(result, text, 2, &whitespace) == LITRYN_OK);
        CHECK(whitespace.value == ' ' &&
              whitespace.origin.role == LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE &&
              whitespace.origin.length == 2);
    }
    litryn_authored_result_destroy(result);
    return true;
}

static bool test_construct_and_error_heavy_storage(void)
{
    const size_t count = 1000;
    litryn_authored_builder builder;
    litryn_authored_result *result = NULL;
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    litryn_authored_handle *bindings = NULL;
    litryn_authored_entry *entries = NULL;
    litryn_authored_handle style;
    litryn_authored_handle errors[1000];
    litryn_authored_builder_links links;
    litryn_authored_measurement measurement;
    litryn_authored_node_info root_info;
    CHECK(litryn_allocate(litryn_allocator_system(), count * sizeof(*bindings),
                          _Alignof(litryn_authored_handle), (void **)&bindings) == LITRYN_OK);
    CHECK(litryn_allocate(litryn_allocator_system(), count * sizeof(*entries),
                          _Alignof(litryn_authored_entry), (void **)&entries) == LITRYN_OK);
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 1, false, &whole, &insertion, &name));
    for (size_t index = 0; index < count; ++index)
    {
        links = links_with_origin(&whole);
        CHECK(litryn_authored_builder_add_binding(&builder, LITRYN_AUTHORED_BINDING,
                                                  (litryn_authored_binding_payload){name.index},
                                                  &links, &bindings[index]) == LITRYN_OK);
        entries[index] = (litryn_authored_entry){LITRYN_AUTHORED_ENTRY_ARGUMENT, bindings[index]};
    }
    links = links_with_origin(&whole);
    links.entries = entries;
    links.entry_count = count;
    CHECK(litryn_authored_builder_add_construct(
              &builder, LITRYN_AUTHORED_CONSTRUCT_INVOCATION,
              (litryn_authored_construct_payload){name.index, LITRYN_AUTHORED_CORE_NONE}, &links,
              &style) == LITRYN_OK);
    CHECK(finish_document(&builder, &style, 1, whole, &result));
    litryn_authored_builder_destroy(&builder);
    measurement = litryn_authored_measure(result);
    CHECK(measurement.nodes == count + 3 && measurement.ownership_relations == count + 2);
    litryn_authored_result_destroy(result);

    result = NULL;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 1, false, &whole, &insertion, &name));
    for (size_t index = 0; index < count; ++index)
    {
        litryn_authored_builder_issue issue = {LITRYN_AUTHORED_ISSUE_SYNTAX, (litryn_u32)index,
                                               insertion};
        links = links_with_origin(&insertion);
        links.issues = &issue;
        links.issue_count = 1;
        links.flags = LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE;
        CHECK(litryn_authored_builder_add_missing(
                  &builder,
                  (litryn_authored_missing_payload){LITRYN_AUTHORED_MISSING_VALUE, false, 0},
                  &links, &errors[index]) == LITRYN_OK);
    }
    CHECK(finish_document(&builder, errors, count, whole, &result));
    litryn_authored_builder_destroy(&builder);
    measurement = litryn_authored_measure(result);
    CHECK(measurement.nodes == count + 2 && measurement.issues == count);
    CHECK(litryn_authored_result_node(result, litryn_authored_result_root(result), &root_info) ==
          LITRYN_OK);
    CHECK((root_info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0);
    litryn_authored_result_destroy(result);
    litryn_deallocate(litryn_allocator_system(), entries, count * sizeof(*entries),
                      _Alignof(litryn_authored_entry));
    litryn_deallocate(litryn_allocator_system(), bindings, count * sizeof(*bindings),
                      _Alignof(litryn_authored_handle));
    return true;
}

static bool test_large_and_deep_storage(void)
{
    const size_t plain_length = (size_t)10 * 1024 * 1024;
    litryn_authored_builder builder;
    litryn_authored_result *result = NULL;
    litryn_authored_handle current;
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    litryn_authored_builder_links links;
    litryn_authored_fragment_record fragment;
    litryn_authored_measurement measurement;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, plain_length, false, &whole, &insertion, &name));
    fragment = (litryn_authored_fragment_record){whole, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                 LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &current) == LITRYN_OK);
    links = links_with_origin(&whole);
    links.children = &current;
    links.child_count = 1;
    CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_PARAGRAPH, &links,
                                            &current) == LITRYN_OK);
    CHECK(finish_document(&builder, &current, 1, whole, &result));
    litryn_authored_builder_destroy(&builder);
    measurement = litryn_authored_measure(result);
    CHECK(measurement.nodes == 4 && measurement.text_fragments == 1 && measurement.origins == 3);
    CHECK(measurement.minimum_payload_bytes < 4096);
    litryn_authored_result_destroy(result);

    result = NULL;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 1, false, &whole, &insertion, &name));
    fragment = (litryn_authored_fragment_record){whole, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                 LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &current) == LITRYN_OK);
    for (size_t depth = 0; depth < 10000; ++depth)
    {
        litryn_authored_handle child = current;
        links = links_with_origin(&whole);
        links.children = &child;
        links.child_count = 1;
        CHECK(litryn_authored_builder_add_plain(
                  &builder, depth % 2 == 0 ? LITRYN_AUTHORED_EMPHASIS : LITRYN_AUTHORED_STRONG,
                  &links, &current) == LITRYN_OK);
    }
    CHECK(finish_document(&builder, &current, 1, whole, &result));
    litryn_authored_builder_destroy(&builder);
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_node_count(result) == 10003);
    litryn_authored_result_destroy(result);

    result = NULL;
    CHECK(litryn_authored_builder_init(&builder, litryn_allocator_system()) == LITRYN_OK);
    CHECK(add_source_and_origins(&builder, 1, false, &whole, &insertion, &name));
    links = links_with_origin(&whole);
    CHECK(litryn_authored_builder_add_number(
              &builder, (litryn_authored_number_payload){LITRYN_AUTHORED_NUMBER_INTEGER, 0}, &links,
              &current) == LITRYN_OK);
    for (size_t depth = 0; depth < 10000; ++depth)
    {
        litryn_authored_handle child = current;
        litryn_authored_entry entry = {LITRYN_AUTHORED_ENTRY_OPERAND, child};
        links = links_with_origin(&whole);
        links.entries = &entry;
        links.entry_count = 1;
        if (depth % 2 == 0)
        {
            CHECK(litryn_authored_builder_add_expression(&builder, LITRYN_AUTHORED_UNARY,
                                                         LITRYN_AUTHORED_OPERATOR_NEGATIVE, &links,
                                                         &current) == LITRYN_OK);
        }
        else
        {
            entry.kind = LITRYN_AUTHORED_ENTRY_ELEMENT;
            CHECK(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_SEQUENCE, &links,
                                                    &current) == LITRYN_OK);
        }
    }
    CHECK(finish_document(&builder, &current, 1, whole, &result));
    litryn_authored_builder_destroy(&builder);
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_node_count(result) == 10003);
    litryn_authored_result_destroy(result);
    return true;
}

static bool build_failure_result(litryn_allocator allocator, litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_authored_handle children[256];
    litryn_authored_handle content_value_target;
    litryn_authored_name name;
    litryn_u32 whole;
    litryn_u32 insertion;
    size_t child_count = 0;
    bool success = false;
    if (litryn_authored_builder_init(&builder, allocator) != LITRYN_OK)
    {
        return false;
    }
    if (!add_source_and_origins(&builder, 32, false, &whole, &insertion, &name))
    {
        goto done;
    }
    if (litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_CONTENT,
                                          &(litryn_authored_builder_links){0},
                                          &content_value_target) != LITRYN_OK)
    {
        goto done;
    }
    for (litryn_authored_kind kind = LITRYN_AUTHORED_PARAGRAPH; kind <= LITRYN_AUTHORED_LUA;
         kind = (litryn_authored_kind)(kind + 1))
    {
        litryn_authored_handle node;
        if (kind == LITRYN_AUTHORED_CONTENT)
        {
            continue;
        }
        if (!add_taxonomy_node(&builder, kind, whole, insertion, name, content_value_target, &node))
        {
            goto done;
        }
        children[child_count++] = node;
    }
    while (child_count < 180)
    {
        litryn_authored_builder_issue issue = {LITRYN_AUTHORED_ISSUE_SYNTAX,
                                               (litryn_u32)child_count, insertion};
        litryn_authored_builder_links links = links_with_origin(&insertion);
        links.issues = &issue;
        links.issue_count = 1;
        links.flags = LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE;
        if (litryn_authored_builder_add_missing(
                &builder,
                (litryn_authored_missing_payload){LITRYN_AUTHORED_MISSING_VALUE, false, 0}, &links,
                &children[child_count]) != LITRYN_OK)
        {
            goto done;
        }
        ++child_count;
    }
    success = finish_document(&builder, children, child_count, whole, out_result);
done:
    litryn_authored_builder_destroy(&builder);
    return success;
}

static bool test_checker_scratch_failures(void)
{
    test_allocator_state state = {0};
    litryn_authored_result *result = NULL;
    litryn_authored_result *oracle = NULL;
    CHECK(build_failure_result(test_allocator_make(&state), &result));
    CHECK(build_failure_result(litryn_allocator_system(), &oracle));
    unsigned char snapshot[sizeof(*result)];
    memcpy(snapshot, result, sizeof(snapshot));
    const size_t live = state.live_count;
    const size_t start = state.attempts;
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    const size_t scratch_allocations = state.attempts - start;
    CHECK(scratch_allocations == 3);
    for (size_t offset = 1; offset <= scratch_allocations; ++offset)
    {
        state.fail_on_attempt = state.attempts + offset;
        CHECK(litryn_authored_result_check(result) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(state.live_count == live && !state.metadata_error);
        CHECK(memcmp(snapshot, result, sizeof(snapshot)) == 0);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_result_check(result) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_result_equal(result, oracle, &equal) == LITRYN_OK && equal);
        CHECK(state.live_count == live);
    }
    litryn_authored_result_destroy(oracle);
    litryn_authored_result_destroy(result);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool test_failure_atomicity(void)
{
    test_allocator_state baseline = {0};
    litryn_authored_result *result = NULL;
    size_t attempts;
    CHECK(build_failure_result(test_allocator_make(&baseline), &result));
    attempts = baseline.attempts;
    litryn_authored_result_destroy(result);
    CHECK(baseline.live_count == 0 && baseline.allocations == baseline.deallocations &&
          !baseline.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {0};
        litryn_authored_result *sentinel = (litryn_authored_result *)(uintptr_t)UINTPTR_MAX;
        state.fail_on_attempt = fail;
        CHECK(!build_failure_result(test_allocator_make(&state), &sentinel));
        CHECK(sentinel == (litryn_authored_result *)(uintptr_t)UINTPTR_MAX);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        sentinel = NULL;
        CHECK(build_failure_result(test_allocator_make(&state), &sentinel));
        litryn_authored_result_destroy(sentinel);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }
    return true;
}

bool test_authored(void)
{
    CHECK(litryn_source_id_is_valid((litryn_source_id){1}));
    CHECK(!litryn_source_id_is_valid((litryn_source_id){0}));
    CHECK(litryn_source_id_equal((litryn_source_id){7}, (litryn_source_id){7}));
    CHECK(!litryn_authored_handle_is_valid(litryn_authored_handle_null()));
    CHECK(strcmp(litryn_authored_kind_name(LITRYN_AUTHORED_DOCUMENT), "Document") == 0);
    CHECK(test_basic_queries_and_source_access());
    CHECK(test_taxonomy_and_errors());
    CHECK(test_root_and_logical_comparison());
    CHECK(test_structured_entries());
    CHECK(test_content_argument_builder_rejections());
    CHECK(test_fragment_models());
    CHECK(test_construct_and_error_heavy_storage());
    CHECK(test_large_and_deep_storage());
    CHECK(test_checker_scratch_failures());
    CHECK(test_failure_atomicity());
    return true;
}
