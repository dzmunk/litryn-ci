#include "authored_children.h"
#include "authored_internal.h"
#include "authored_lower.h"
#include "authored_reuse_hooks.h"
#include "syntax_internal.h"
#include "test.h"

#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROOF_SOURCE_ID UINT64_C(91)
#define FAILURE_SWEEP_LIMIT 4096u /* Each failure sweep reaches its success well before. */

typedef struct proof_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *flat;
    litryn_allocator authored_allocator;
} proof_fixture;

static void fixture_destroy(proof_fixture *fixture)
{
    litryn_authored_result_destroy(fixture->flat);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (proof_fixture){0};
}

static bool fixture_refresh(proof_fixture *fixture)
{
    const litryn_u64 revision = litryn_source_revision(fixture->source);
    litryn_authored_result *flat = NULL;
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, revision) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(fixture->authored_allocator, fixture->source, fixture->syntax,
                                     (litryn_source_id){PROOF_SOURCE_ID}, &flat) == LITRYN_OK);
    litryn_authored_result_destroy(fixture->flat);
    fixture->flat = flat;
    return true;
}

static bool fixture_build_with_allocator(proof_fixture *fixture, const void *bytes, size_t length,
                                         litryn_allocator authored_allocator)
{
    const litryn_allocator system = litryn_allocator_system();
    *fixture = (proof_fixture){0};
    fixture->authored_allocator = authored_allocator;
    CHECK(litryn_source_create(system, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(system, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(system, &fixture->syntax) == LITRYN_OK);
    return fixture_refresh(fixture);
}

static bool fixture_build(proof_fixture *fixture, const void *bytes, size_t length)
{
    return fixture_build_with_allocator(fixture, bytes, length, litryn_allocator_system());
}

static bool fixture_apply(proof_fixture *fixture, size_t start, size_t old_length,
                          const void *bytes, size_t new_length)
{
    const litryn_u64 revision = litryn_source_revision(fixture->source);
    const litryn_source_edit edit = {start, old_length, bytes, new_length};
    CHECK(litryn_source_apply(fixture->source, revision, &edit, 1) == LITRYN_OK);
    return fixture_refresh(fixture);
}

static bool result_body(const litryn_authored_result *result, litryn_authored_handle *out_content)
{
    litryn_authored_handle root = litryn_authored_result_root(result);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, root, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_DOCUMENT && info.child_count == 1);
    CHECK(litryn_authored_result_child(result, root, 0, out_content) == LITRYN_OK);
    CHECK(litryn_authored_result_node(result, *out_content, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_CONTENT);
    return true;
}

static bool body_child(const litryn_authored_result *result, size_t index,
                       litryn_authored_handle *out_child)
{
    litryn_authored_handle content;
    CHECK(result_body(result, &content));
    CHECK(litryn_authored_result_child(result, content, index, out_child) == LITRYN_OK);
    return true;
}

static bool whole_origin(const litryn_authored_result *result, litryn_authored_handle node,
                         litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        CHECK(litryn_authored_result_origin(result, node, i, out_origin) == LITRYN_OK);
        if (out_origin->role == LITRYN_AUTHORED_ORIGIN_WHOLE && out_origin->occurrence == 0)
        {
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool whole_origin_envelope(const litryn_authored_result *result, litryn_authored_handle node,
                                  litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    bool found = false;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_origin(result, node, i, &origin) == LITRYN_OK);
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.occurrence == 0)
        {
            const size_t end = origin.start + origin.length;
            if (!found)
            {
                *out_origin = origin;
                found = true;
            }
            else
            {
                const size_t old_end = out_origin->start + out_origin->length;
                if (origin.start < out_origin->start)
                {
                    out_origin->start = origin.start;
                }
                out_origin->length = (end > old_end ? end : old_end) - out_origin->start;
            }
        }
    }
    CHECK(found);
    return true;
}

static bool body_child_interval(const litryn_authored_result *result, size_t index, size_t count,
                                size_t *out_start, size_t *out_length)
{
    litryn_authored_handle first;
    litryn_authored_handle last;
    litryn_authored_origin first_origin;
    litryn_authored_origin last_origin;
    CHECK(count != 0);
    CHECK(body_child(result, index, &first));
    CHECK(body_child(result, index + count - 1, &last));
    CHECK(whole_origin_envelope(result, first, &first_origin));
    CHECK(whole_origin_envelope(result, last, &last_origin));
    CHECK(last_origin.start >= first_origin.start &&
          last_origin.length <= SIZE_MAX - last_origin.start &&
          last_origin.start + last_origin.length >= first_origin.start);
    *out_start = first_origin.start;
    *out_length = last_origin.start + last_origin.length - first_origin.start;
    return true;
}

static bool equal_to_oracle(const litryn_authored_result *result,
                            const litryn_authored_result *oracle)
{
    bool equal = false;
    CHECK(litryn_authored_result_check(result) == LITRYN_OK);
    CHECK(litryn_authored_result_check(oracle) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(result, oracle, &equal) == LITRYN_OK);
    CHECK(equal);
    return true;
}

/* The root children of the source an edit made that start in [start, start + length), lowered
 * where they stand: what an update puts in the place of those they replace. */
static bool made_children(const proof_fixture *after, size_t start, size_t length,
                          litryn_authored_result **out)
{
    const litryn_syntax_record *root = litryn_syntax_record_at(after->syntax, 0);
    litryn_authored_syntax_region region = {.first = 1 + root->as.node.metadata};
    size_t at = 0;
    while (region.first < root->as.node.entries && at < start)
    {
        const litryn_syntax_record *child = litryn_syntax_record_at(after->syntax, region.first);
        at += child->as.node.length;
        region.first += child->as.node.entries;
    }
    region.end = region.first;
    while (region.end < root->as.node.entries && at < start + length)
    {
        const litryn_syntax_record *child = litryn_syntax_record_at(after->syntax, region.end);
        at += child->as.node.length;
        region.end += child->as.node.entries;
    }
    CHECK(litryn_authored_lower_region(litryn_allocator_system(), after->source, after->syntax,
                                       (litryn_source_id){PROOF_SOURCE_ID}, &region, NULL,
                                       out) == LITRYN_OK);
    return true;
}

/* `bytes` with [start, start + removed) replaced, at revision 2: the source an edit made and what
 * it puts there, in memory of their own. */
static bool edited_build(proof_fixture *after, litryn_authored_result **made, const void *bytes,
                         size_t length, size_t start, size_t removed, const void *replacement,
                         size_t replacement_length)
{
    CHECK(fixture_build(after, bytes, length));
    CHECK(fixture_apply(after, start, removed, replacement, replacement_length));
    return made_children(after, start, replacement_length, made);
}

/* `count` children from `first` replaced by all a lowering made, with the transition's one change.
 */
static litryn_authored_reuse_span whole_span(size_t first, size_t count,
                                             const litryn_authored_result *made)
{
    litryn_authored_handle content;
    litryn_authored_node_info info = {0};
    if (litryn_authored_result_root_content(made, &content) == LITRYN_OK)
    {
        (void)litryn_authored_result_node(made, content, &info);
    }
    return (litryn_authored_reuse_span){.first = first,
                                        .count = count,
                                        .replacement = made,
                                        .made = info.child_count,
                                        .change_count = 1};
}

/* One span of the document's own children replaced. */
static litryn_authored_reuse_edit root_edit(const litryn_authored_result *old,
                                            const litryn_text_transition *transition,
                                            const litryn_source *source,
                                            const litryn_authored_reuse_span *span)
{
    litryn_authored_reuse_edit edit = {.transition = transition,
                                       .source_id = {PROOF_SOURCE_ID},
                                       .new_source = source,
                                       .spans = span,
                                       .span_count = 1};
    (void)litryn_authored_result_root_content(old, &edit.content);
    return edit;
}

static bool find_first_kind(const litryn_authored_result *result, litryn_authored_kind kind,
                            litryn_authored_handle *out_handle)
{
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &handle);)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(result, handle, &info) == LITRYN_OK);
        if (info.kind == kind)
        {
            *out_handle = handle;
            return true;
        }
    }
    CHECK(false);
    return false;
}

static bool shifted_name(const litryn_authored_result *old_result, litryn_authored_handle old_node,
                         const litryn_authored_result *new_result, litryn_authored_handle new_node,
                         size_t delta)
{
    litryn_authored_name old_name;
    litryn_authored_name new_name;
    const litryn_result old_status = litryn_authored_result_name(old_result, old_node, &old_name);
    const litryn_result new_status = litryn_authored_result_name(new_result, new_node, &new_name);
    CHECK(old_status == new_status);
    if (old_status == LITRYN_OK)
    {
        size_t old_count;
        size_t new_count;
        CHECK(litryn_authored_result_name_segment_count(old_result, old_name, &old_count) ==
              LITRYN_OK);
        CHECK(litryn_authored_result_name_segment_count(new_result, new_name, &new_count) ==
              LITRYN_OK);
        CHECK(old_count == new_count);
        for (size_t i = 0; i < old_count; ++i)
        {
            litryn_authored_origin old_origin;
            litryn_authored_origin new_origin;
            CHECK(litryn_authored_result_name_segment(old_result, old_name, i, &old_origin) ==
                  LITRYN_OK);
            CHECK(litryn_authored_result_name_segment(new_result, new_name, i, &new_origin) ==
                  LITRYN_OK);
            CHECK(new_origin.start == old_origin.start + delta &&
                  new_origin.length == old_origin.length && new_origin.role == old_origin.role);
        }
    }
    return true;
}

static bool shifted_subtree(const litryn_authored_result *old_result,
                            litryn_authored_handle old_node,
                            const litryn_authored_result *new_result,
                            litryn_authored_handle new_node, size_t delta)
{
    litryn_authored_node_info old_info;
    litryn_authored_node_info new_info;
    CHECK(litryn_authored_result_node(old_result, old_node, &old_info) == LITRYN_OK);
    CHECK(litryn_authored_result_node(new_result, new_node, &new_info) == LITRYN_OK);
    CHECK(old_info.kind == new_info.kind && old_info.child_count == new_info.child_count &&
          old_info.entry_count == new_info.entry_count &&
          old_info.origin_count == new_info.origin_count);
    CHECK(shifted_name(old_result, old_node, new_result, new_node, delta));
    for (size_t i = 0; i < old_info.origin_count; ++i)
    {
        litryn_authored_origin old_origin;
        litryn_authored_origin new_origin;
        CHECK(litryn_authored_result_origin(old_result, old_node, i, &old_origin) == LITRYN_OK);
        CHECK(litryn_authored_result_origin(new_result, new_node, i, &new_origin) == LITRYN_OK);
        CHECK(new_origin.start == old_origin.start + delta &&
              new_origin.length == old_origin.length && new_origin.role == old_origin.role &&
              new_origin.occurrence == old_origin.occurrence);
    }
    for (size_t i = 0; i < old_info.child_count; ++i)
    {
        litryn_authored_handle old_child;
        litryn_authored_handle new_child;
        CHECK(litryn_authored_result_child(old_result, old_node, i, &old_child) == LITRYN_OK);
        CHECK(litryn_authored_result_child(new_result, new_node, i, &new_child) == LITRYN_OK);
        CHECK(shifted_subtree(old_result, old_child, new_result, new_child, delta));
    }
    for (size_t i = 0; i < old_info.entry_count; ++i)
    {
        litryn_authored_entry old_entry;
        litryn_authored_entry new_entry;
        CHECK(litryn_authored_result_entry(old_result, old_node, i, &old_entry) == LITRYN_OK);
        CHECK(litryn_authored_result_entry(new_result, new_node, i, &new_entry) == LITRYN_OK);
        CHECK(old_entry.kind == new_entry.kind);
        CHECK(shifted_subtree(old_result, old_entry.target, new_result, new_entry.target, delta));
    }
    return true;
}

static bool make_paragraphs(size_t count, unsigned char **out_bytes, size_t *out_length)
{
    const size_t unit_length = 9;
    unsigned char *bytes;
    size_t length;
    if (count > 99999 || count > SIZE_MAX / unit_length)
    {
        return false;
    }
    length = count * unit_length;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        char unit[10];
        CHECK(snprintf(unit, sizeof(unit), "P%05zu.\n\n", i) == 9);
        memcpy(bytes + i * unit_length, unit, unit_length);
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static bool make_construct(size_t binding_count, bool alternate_derived, bool malformed,
                           unsigned char **out_bytes, size_t *out_length)
{
    unsigned char *bytes;
    size_t capacity;
    size_t length = 0;
    int written;
    if (binding_count > (SIZE_MAX - 32) / 48)
    {
        return false;
    }
    capacity = binding_count * 48 + 32;
    CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&bytes) == LITRYN_OK);
#define APPEND_FORMAT(...) \
    do \
    { \
        written = snprintf((char *)bytes + length, capacity - length, __VA_ARGS__); \
        CHECK(written >= 0 && (size_t)written < capacity - length); \
        length += (size_t)written; \
    } while (0)
    APPEND_FORMAT("\\thing(");
    for (size_t i = 0; i < binding_count; ++i)
    {
        if (malformed && i == binding_count / 2)
        {
            APPEND_FORMAT("p%05zu: ,", i);
        }
        else if (alternate_derived && (i & 1u) != 0)
        {
            APPEND_FORMAT("p%05zu: \\lua{return page.width / %zu},", i, i + 1);
        }
        else
        {
            APPEND_FORMAT("p%05zu: %zu,", i, i);
        }
    }
    APPEND_FORMAT("){X}");
#undef APPEND_FORMAT
    {
        unsigned char *exact;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&exact) == LITRYN_OK);
        memcpy(exact, bytes, length);
        litryn_deallocate(litryn_allocator_system(), bytes, capacity, 1);
        bytes = exact;
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static bool join_bytes(const void *left, size_t left_length, const void *right, size_t right_length,
                       unsigned char **out_bytes, size_t *out_length)
{
    unsigned char *bytes;
    size_t length;
    if (left_length > SIZE_MAX - right_length)
    {
        return false;
    }
    length = left_length + right_length;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
    if (left_length != 0)
    {
        memcpy(bytes, left, left_length);
    }
    if (right_length != 0)
    {
        memcpy(bytes + left_length, right, right_length);
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static bool semantic_subtree_count(const litryn_authored_result *result,
                                   litryn_authored_handle root, size_t *out_count)
{
    const size_t total = litryn_authored_result_node_count(result);
    litryn_authored_handle *stack;
    size_t stack_count = 1;
    size_t visited = 0;
    CHECK(total != 0 && total <= SIZE_MAX / sizeof(*stack));
    CHECK(litryn_allocate(litryn_allocator_system(), total * sizeof(*stack),
                          alignof(litryn_authored_handle), (void **)&stack) == LITRYN_OK);
    stack[0] = root;
    while (stack_count != 0)
    {
        const litryn_authored_handle handle = stack[--stack_count];
        litryn_authored_node_info info;
        CHECK(visited < total);
        CHECK(litryn_authored_result_node(result, handle, &info) == LITRYN_OK);
        ++visited;
        CHECK(info.child_count <= total - stack_count);
        for (size_t i = 0; i < info.child_count; ++i)
        {
            CHECK(litryn_authored_result_child(result, handle, i, &stack[stack_count]) ==
                  LITRYN_OK);
            ++stack_count;
        }
        CHECK(info.entry_count <= total - stack_count);
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(result, handle, i, &entry) == LITRYN_OK);
            stack[stack_count++] = entry.target;
        }
    }
    litryn_deallocate(litryn_allocator_system(), stack, total * sizeof(*stack),
                      alignof(litryn_authored_handle));
    *out_count = visited;
    return true;
}

static bool node_has_origin_role(const litryn_authored_result *result, litryn_authored_handle node,
                                 litryn_authored_origin_role role)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_origin(result, node, i, &origin) == LITRYN_OK);
        if (origin.role == role)
        {
            return true;
        }
    }
    return false;
}

static bool verify_rich_construct(const litryn_authored_result *result,
                                  litryn_authored_handle construct, size_t binding_count)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info construct_info;
    litryn_authored_entry direct_entry;
    litryn_authored_entry derived_entry;
    litryn_authored_entry expression_entry;
    litryn_authored_lua_info raw;
    litryn_authored_node_info direct_info;
    litryn_authored_node_info derived_info;
    litryn_authored_node_info expression_info;
    size_t name_segments;
    CHECK(binding_count >= 2);
    CHECK(litryn_authored_result_node(result, construct, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
          info.entry_count == binding_count + 1 && info.child_count == 0);
    CHECK(litryn_authored_result_construct(result, construct, &construct_info) == LITRYN_OK &&
          construct_info.has_name && construct_info.complete);
    CHECK(litryn_authored_result_name_segment_count(result, construct_info.name, &name_segments) ==
              LITRYN_OK &&
          name_segments == 1);
    CHECK(litryn_authored_result_entry(result, construct, 0, &direct_entry) == LITRYN_OK &&
          direct_entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
    CHECK(litryn_authored_result_entry(result, construct, 1, &derived_entry) == LITRYN_OK &&
          derived_entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
    CHECK(litryn_authored_result_node(result, direct_entry.target, &direct_info) == LITRYN_OK &&
          direct_info.kind == LITRYN_AUTHORED_BINDING && direct_info.entry_count == 1);
    CHECK(node_has_origin_role(result, direct_entry.target, LITRYN_AUTHORED_ORIGIN_NAME));
    CHECK(node_has_origin_role(result, direct_entry.target, LITRYN_AUTHORED_ORIGIN_OPERATOR));
    CHECK(node_has_origin_role(result, direct_entry.target, LITRYN_AUTHORED_ORIGIN_VALUE));
    CHECK(litryn_authored_result_node(result, derived_entry.target, &derived_info) == LITRYN_OK &&
          derived_info.kind == LITRYN_AUTHORED_BINDING && derived_info.entry_count == 1);
    CHECK(node_has_origin_role(result, derived_entry.target, LITRYN_AUTHORED_ORIGIN_NAME));
    CHECK(node_has_origin_role(result, derived_entry.target, LITRYN_AUTHORED_ORIGIN_OPERATOR));
    CHECK(node_has_origin_role(result, derived_entry.target, LITRYN_AUTHORED_ORIGIN_VALUE));
    CHECK(litryn_authored_result_entry(result, derived_entry.target, 0, &expression_entry) ==
              LITRYN_OK &&
          expression_entry.kind == LITRYN_AUTHORED_ENTRY_VALUE);
    CHECK(litryn_authored_result_node(result, expression_entry.target, &expression_info) ==
              LITRYN_OK &&
          expression_info.kind == LITRYN_AUTHORED_LUA && expression_info.entry_count == 0);
    CHECK(litryn_authored_result_lua(result, expression_entry.target, &raw) == LITRYN_OK &&
          raw.complete);
    CHECK(node_has_origin_role(result, expression_entry.target, LITRYN_AUTHORED_ORIGIN_PAYLOAD));
    return true;
}

static int compare_u64_for_test(const void *left, const void *right)
{
    const litryn_u64 a = *(const litryn_u64 *)left;
    const litryn_u64 b = *(const litryn_u64 *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

static bool reusable_subtree_storage(const litryn_authored_result *result,
                                     litryn_authored_handle root, size_t *out_nodes,
                                     size_t *out_pages, bool *out_cross_page_edge)
{
    const size_t total = litryn_authored_result_node_count(result);
    litryn_authored_handle *stack;
    litryn_u64 *pages;
    size_t stack_count = 1;
    size_t visited = 0;
    bool cross_page = false;
    CHECK(total != 0 && total <= SIZE_MAX / sizeof(*stack) && total <= SIZE_MAX / sizeof(*pages));
    CHECK(litryn_allocate(litryn_allocator_system(), total * sizeof(*stack),
                          alignof(litryn_authored_handle), (void **)&stack) == LITRYN_OK);
    CHECK(litryn_allocate(litryn_allocator_system(), total * sizeof(*pages), alignof(litryn_u64),
                          (void **)&pages) == LITRYN_OK);
    stack[0] = root;
    while (stack_count != 0)
    {
        const litryn_authored_handle handle = stack[--stack_count];
        litryn_authored_node_info info;
        test_reuse_probe owner_probe;
        CHECK(visited < total);
        CHECK(litryn_authored_result_node(result, handle, &info) == LITRYN_OK);
        CHECK(test_reuse_probe_node(result, handle, &owner_probe) == LITRYN_OK);
        pages[visited++] = owner_probe.semantic_page_identity;
        for (size_t i = 0; i < info.child_count; ++i)
        {
            litryn_authored_handle child;
            test_reuse_probe child_probe;
            CHECK(stack_count < total);
            CHECK(litryn_authored_result_child(result, handle, i, &child) == LITRYN_OK);
            CHECK(test_reuse_probe_node(result, child, &child_probe) == LITRYN_OK);
            cross_page = cross_page ||
                         owner_probe.semantic_page_identity != child_probe.semantic_page_identity;
            stack[stack_count++] = child;
        }
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            test_reuse_probe child_probe;
            CHECK(stack_count < total);
            CHECK(litryn_authored_result_entry(result, handle, i, &entry) == LITRYN_OK);
            CHECK(test_reuse_probe_node(result, entry.target, &child_probe) == LITRYN_OK);
            cross_page = cross_page ||
                         owner_probe.semantic_page_identity != child_probe.semantic_page_identity;
            stack[stack_count++] = entry.target;
        }
    }
    qsort(pages, visited, sizeof(*pages), compare_u64_for_test);
    *out_pages = visited == 0 ? 0 : 1;
    for (size_t i = 1; i < visited; ++i)
    {
        if (pages[i] != pages[i - 1])
        {
            ++*out_pages;
        }
    }
    *out_nodes = visited;
    *out_cross_page_edge = cross_page;
    litryn_deallocate(litryn_allocator_system(), pages, total * sizeof(*pages),
                      alignof(litryn_u64));
    litryn_deallocate(litryn_allocator_system(), stack, total * sizeof(*stack),
                      alignof(litryn_authored_handle));
    return true;
}

static bool shared_subtree_storage(const litryn_authored_result *old_result,
                                   litryn_authored_handle old_root,
                                   const litryn_authored_result *new_result,
                                   litryn_authored_handle new_root)
{
    const size_t total = litryn_authored_result_node_count(old_result);

    typedef struct handle_pair
    {
        litryn_authored_handle old_handle;
        litryn_authored_handle new_handle;
    } handle_pair;

    handle_pair *stack;
    size_t stack_count = 1;
    size_t visited = 0;
    CHECK(total != 0 && total <= SIZE_MAX / sizeof(*stack));
    CHECK(litryn_allocate(litryn_allocator_system(), total * sizeof(*stack), alignof(handle_pair),
                          (void **)&stack) == LITRYN_OK);
    stack[0] = (handle_pair){old_root, new_root};
    while (stack_count != 0)
    {
        const handle_pair pair = stack[--stack_count];
        litryn_authored_node_info old_info;
        litryn_authored_node_info new_info;
        test_reuse_probe old_probe;
        test_reuse_probe new_probe;
        CHECK(++visited <= total);
        CHECK(litryn_authored_result_node(old_result, pair.old_handle, &old_info) == LITRYN_OK);
        CHECK(litryn_authored_result_node(new_result, pair.new_handle, &new_info) == LITRYN_OK);
        CHECK(old_info.kind == new_info.kind && old_info.child_count == new_info.child_count &&
              old_info.entry_count == new_info.entry_count);
        CHECK(test_reuse_probe_node(old_result, pair.old_handle, &old_probe) == LITRYN_OK);
        CHECK(test_reuse_probe_node(new_result, pair.new_handle, &new_probe) == LITRYN_OK);
        CHECK(old_probe.semantic_record_identity == new_probe.semantic_record_identity &&
              old_probe.semantic_page_identity == new_probe.semantic_page_identity);
        for (size_t i = 0; i < old_info.child_count; ++i)
        {
            CHECK(stack_count < total);
            CHECK(litryn_authored_result_child(old_result, pair.old_handle, i,
                                               &stack[stack_count].old_handle) == LITRYN_OK);
            CHECK(litryn_authored_result_child(new_result, pair.new_handle, i,
                                               &stack[stack_count].new_handle) == LITRYN_OK);
            ++stack_count;
        }
        for (size_t i = 0; i < old_info.entry_count; ++i)
        {
            litryn_authored_entry old_entry;
            litryn_authored_entry new_entry;
            CHECK(stack_count < total);
            CHECK(litryn_authored_result_entry(old_result, pair.old_handle, i, &old_entry) ==
                  LITRYN_OK);
            CHECK(litryn_authored_result_entry(new_result, pair.new_handle, i, &new_entry) ==
                  LITRYN_OK);
            CHECK(old_entry.kind == new_entry.kind);
            stack[stack_count++] = (handle_pair){old_entry.target, new_entry.target};
        }
    }
    litryn_deallocate(litryn_allocator_system(), stack, total * sizeof(*stack),
                      alignof(handle_pair));
    return true;
}

static bool apply_replacement(proof_fixture *fixture, const litryn_authored_result *old_result,
                              size_t source_start, size_t old_source_length, size_t old_child_index,
                              size_t old_child_count, const void *replacement,
                              size_t replacement_length, litryn_authored_result **out_result,
                              litryn_authored_reuse_measurement *measurement)
{
    litryn_authored_result *made = NULL;
    const litryn_u64 old_revision = litryn_source_revision(fixture->source);
    const size_t old_length = litryn_source_length(fixture->source);
    const litryn_text_change change = {source_start, old_source_length, replacement_length};
    const litryn_text_transition transition = {
        old_revision, old_revision + 1,
        old_length,   old_length - old_source_length + replacement_length,
        &change,      1};
    CHECK(fixture_apply(fixture, source_start, old_source_length, replacement, replacement_length));
    CHECK(made_children(fixture, source_start, replacement_length, &made));
    const litryn_authored_reuse_span span = whole_span(old_child_index, old_child_count, made);
    const litryn_authored_reuse_edit edit =
        root_edit(old_result, &transition, fixture->source, &span);
    CHECK(litryn_authored_reuse_splice(old_result, &edit, out_result, measurement) == LITRYN_OK);
    litryn_authored_result_destroy(made);
    return true;
}

static bool multi_page_boundary_cases(void)
{
    static const size_t binding_counts[] = {61, 62, 63, 180};
    for (size_t case_index = 0; case_index < sizeof(binding_counts) / sizeof(binding_counts[0]);
         ++case_index)
    {
        unsigned char *bytes = NULL;
        size_t length = 0;
        size_t subtree_nodes;
        size_t pages;
        bool cross_page;
        proof_fixture fixture;
        litryn_authored_result *reusable = NULL;
        litryn_authored_handle root_child;
        litryn_authored_reuse_measurement measurement;
        CHECK(make_construct(binding_counts[case_index], false, false, &bytes, &length));
        CHECK(fixture_build(&fixture, bytes, length));
        CHECK(body_child(fixture.flat, 0, &root_child));
        CHECK(semantic_subtree_count(fixture.flat, root_child, &subtree_nodes));
        CHECK(subtree_nodes == 2 * binding_counts[case_index] + 4);
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &reusable, &measurement) == LITRYN_OK);
        CHECK(equal_to_oracle(reusable, fixture.flat));
        CHECK(body_child(reusable, 0, &root_child));
        CHECK(reusable_subtree_storage(reusable, root_child, &subtree_nodes, &pages, &cross_page));
        CHECK(subtree_nodes == 2 * binding_counts[case_index] + 4);
        CHECK(pages == (subtree_nodes + LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY - 1) /
                           LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY);
        CHECK(cross_page == (pages > 1));
        CHECK(measurement.semantic_pages_imported == pages);
        litryn_authored_result_destroy(reusable);
        fixture_destroy(&fixture);
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }

    {
        unsigned char *bytes = NULL;
        size_t length = 0;
        proof_fixture fixture;
        litryn_authored_result *reusable = NULL;
        litryn_authored_handle missing;
        litryn_authored_origin origin;
        litryn_authored_node_info info;
        litryn_authored_missing_kind missing_kind;
        bool has_expected;
        unsigned char expected;
        CHECK(make_construct(90, true, true, &bytes, &length));
        CHECK(fixture_build(&fixture, bytes, length));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &reusable, NULL) == LITRYN_OK);
        CHECK(equal_to_oracle(reusable, fixture.flat));
        CHECK(find_first_kind(reusable, LITRYN_AUTHORED_MISSING, &missing));
        CHECK(litryn_authored_result_missing(reusable, missing, &missing_kind, &has_expected,
                                             &expected) == LITRYN_OK);
        CHECK(missing_kind == LITRYN_AUTHORED_MISSING_VALUE && !has_expected);
        CHECK(litryn_authored_result_node(reusable, missing, &info) == LITRYN_OK &&
              info.issue_count == 1);
        CHECK(litryn_authored_result_origin(reusable, missing, 0, &origin) == LITRYN_OK);
        CHECK(origin.length == 0 && origin.start < length &&
              origin.role == LITRYN_AUTHORED_ORIGIN_INSERTION_POINT);
        litryn_authored_result_destroy(reusable);
        fixture_destroy(&fixture);
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}

static bool multi_page_replacement_and_shift(void)
{
    static const char small[] = "Alpha.";
    static const char prefix[] = "A.\n\n";
    unsigned char *large = NULL;
    unsigned char *different = NULL;
    unsigned char *combined = NULL;
    size_t large_length = 0;
    size_t different_length = 0;
    size_t combined_length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_reuse_measurement measurement;
    litryn_authored_handle child;
    size_t nodes;
    size_t pages;
    bool cross_page;
    CHECK(make_construct(180, true, false, &large, &large_length));
    CHECK(make_construct(130, true, false, &different, &different_length));
    CHECK(fixture_build(&fixture, small, sizeof(small) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(apply_replacement(&fixture, current, 0, sizeof(small) - 1, 0, 1, large, large_length,
                            &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    CHECK(measurement.semantic_pages_imported > 1);
    CHECK(body_child(next, 0, &child));
    CHECK(verify_rich_construct(next, child, 180));
    CHECK(reusable_subtree_storage(next, child, &nodes, &pages, &cross_page));
    CHECK(nodes > LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY && pages > 1 && cross_page);
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(apply_replacement(&fixture, current, 0, large_length, 0, 1, different, different_length,
                            &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat) && measurement.semantic_pages_imported > 1);
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(apply_replacement(&fixture, current, 0, different_length, 0, 1, small, sizeof(small) - 1,
                            &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(apply_replacement(&fixture, current, 0, sizeof(small) - 1, 0, 1, NULL, 0, &next,
                            &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(current);
    litryn_authored_result_destroy(next);
    fixture_destroy(&fixture);

    CHECK(join_bytes(prefix, sizeof(prefix) - 1, large, large_length, &combined, &combined_length));
    CHECK(fixture_build(&fixture, combined, combined_length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    {
        static const char longer_prefix[] = "Longer.\n\n";
        litryn_authored_handle old_suffix;
        litryn_authored_handle new_suffix;
        litryn_authored_origin old_origin;
        litryn_authored_origin new_origin;
        CHECK(body_child(current, 1, &old_suffix));
        CHECK(whole_origin(current, old_suffix, &old_origin));
        CHECK(apply_replacement(&fixture, current, 0, sizeof(prefix) - 1, 0, 1, longer_prefix,
                                sizeof(longer_prefix) - 1, &next, &measurement));
        CHECK(equal_to_oracle(next, fixture.flat));
        CHECK(body_child(next, 1, &new_suffix));
        CHECK(verify_rich_construct(next, new_suffix, 180));
        CHECK(shared_subtree_storage(current, old_suffix, next, new_suffix));
        CHECK(whole_origin(next, new_suffix, &new_origin));
        CHECK(new_origin.start == old_origin.start + 5 && new_origin.length == old_origin.length);
        CHECK(shifted_subtree(current, old_suffix, next, new_suffix, 5));
    }
    litryn_authored_result_destroy(current);
    CHECK(litryn_authored_result_check(next) == LITRYN_OK);
    litryn_authored_result_destroy(next);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), combined, combined_length, 1);

    CHECK(fixture_build(&fixture, large, large_length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(apply_replacement(&fixture, current, 0, large_length, 0, 1, different, different_length,
                            &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(next);
    next = NULL;
    CHECK(litryn_authored_result_check(current) == LITRYN_OK);
    CHECK(body_child(current, 0, &child));
    CHECK(reusable_subtree_storage(current, child, &nodes, &pages, &cross_page));
    CHECK(pages > 1 && cross_page);
    litryn_authored_result_destroy(current);
    current = NULL;
    fixture_destroy(&fixture);

    litryn_deallocate(litryn_allocator_system(), different, different_length, 1);
    litryn_deallocate(litryn_allocator_system(), large, large_length, 1);
    return true;
}

static bool cardinality_and_order_key_cases(void)
{
    static const char initial[] = "A.\n\nB.\n\nC.";
    static const char pair[] = "X.\n\nY.\n";
    static const char single[] = "Z.\n";
    static const char only[] = "Only.";
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    litryn_authored_result *next = NULL;
    test_reuse_probe before;
    test_reuse_probe after;
    test_reuse_probe pair_before[2];
    test_reuse_probe pair_after[2];
    litryn_authored_reuse_measurement measurement;
    size_t source_start;
    size_t source_length;
    CHECK(fixture_build(&fixture, initial, sizeof(initial) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(body_child_interval(current, 1, 1, &source_start, &source_length));
    CHECK(apply_replacement(&fixture, current, source_start, source_length, 1, 1, pair,
                            sizeof(pair) - 1, &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(test_reuse_probe_root_child(current, 1, &pair_before[0]) == LITRYN_OK);
    CHECK(test_reuse_probe_root_child(current, 2, &pair_before[1]) == LITRYN_OK);
    {
        static const char other_pair[] = "M.\n\nN.\n";
        CHECK(body_child_interval(current, 1, 2, &source_start, &source_length));
        CHECK(apply_replacement(&fixture, current, source_start, source_length, 1, 2, other_pair,
                                sizeof(other_pair) - 1, &next, &measurement));
    }
    CHECK(equal_to_oracle(next, fixture.flat) && measurement.placement_rebases == 0);
    CHECK(test_reuse_probe_root_child(next, 1, &pair_after[0]) == LITRYN_OK);
    CHECK(test_reuse_probe_root_child(next, 2, &pair_after[1]) == LITRYN_OK);
    CHECK(pair_before[0].placement_key == pair_after[0].placement_key &&
          pair_before[1].placement_key == pair_after[1].placement_key);
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(body_child_interval(current, 1, 2, &source_start, &source_length));
    CHECK(apply_replacement(&fixture, current, source_start, source_length, 1, 2, single,
                            sizeof(single) - 1, &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(current);
    litryn_authored_result_destroy(next);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, NULL, 0));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(apply_replacement(&fixture, current, 0, 0, 0, 0, only, sizeof(only) - 1, &next,
                            &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    CHECK(test_reuse_probe_root_child(next, 0, &before) == LITRYN_OK);
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(apply_replacement(&fixture, current, 0, sizeof(only) - 1, 0, 1, single,
                            sizeof(single) - 1, &next, &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    CHECK(measurement.placement_rebases == 0);
    CHECK(test_reuse_probe_root_child(next, 0, &after) == LITRYN_OK);
    CHECK(before.placement_key == after.placement_key);
    litryn_authored_result_destroy(current);
    current = next;
    next = NULL;
    CHECK(apply_replacement(&fixture, current, 0, sizeof(single) - 1, 0, 1, NULL, 0, &next,
                            &measurement));
    CHECK(equal_to_oracle(next, fixture.flat));
    litryn_authored_result_destroy(current);
    litryn_authored_result_destroy(next);
    fixture_destroy(&fixture);
    return true;
}

static bool repeated_equal_cardinality_keys(void)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    test_reuse_probe initial_probe;
    CHECK(make_paragraphs(12, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(test_reuse_probe_root_child(current, 5, &initial_probe) == LITRYN_OK);
    for (size_t iteration = 0; iteration < 1000; ++iteration)
    {
        static const char plain[] = "Plain.\n";
        static const char bold[] = "\\strong{x}.\n";
        const char *replacement = (iteration & 1u) == 0 ? plain : bold;
        const size_t replacement_length =
            (iteration & 1u) == 0 ? sizeof(plain) - 1 : sizeof(bold) - 1;
        litryn_authored_result *next = NULL;
        litryn_authored_handle child;
        litryn_authored_origin origin;
        test_reuse_probe probe;
        litryn_authored_reuse_measurement measurement;
        CHECK(body_child(current, 5, &child));
        CHECK(whole_origin(current, child, &origin));
        CHECK(apply_replacement(&fixture, current, origin.start, origin.length, 5, 1, replacement,
                                replacement_length, &next, &measurement));
        CHECK(equal_to_oracle(next, fixture.flat));
        CHECK(measurement.placement_rebases == 0);
        CHECK(test_reuse_probe_root_child(next, 5, &probe) == LITRYN_OK);
        CHECK(probe.placement_key == initial_probe.placement_key);
        litryn_authored_result_destroy(current);
        current = next;
    }
    litryn_authored_result_destroy(current);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

static bool large_deletion_compacts(void)
{
    unsigned char *paragraphs = NULL;
    unsigned char *construct = NULL;
    unsigned char *combined = NULL;
    size_t paragraph_length = 0;
    size_t construct_length = 0;
    size_t combined_length = 0;
    size_t removed_nodes = 0;
    proof_fixture fixture;
    litryn_authored_result *old = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_reuse_measurement measurement;
    litryn_authored_reuse_storage_state state;
    litryn_authored_handle removed_child;
    litryn_authored_handle old_prefix;
    litryn_authored_handle new_prefix;
    CHECK(make_paragraphs(100, &paragraphs, &paragraph_length));
    CHECK(make_construct(600, true, false, &construct, &construct_length));
    CHECK(join_bytes(paragraphs, paragraph_length, construct, construct_length, &combined,
                     &combined_length));
    CHECK(fixture_build(&fixture, combined, combined_length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    CHECK(body_child(old, 100, &removed_child));
    CHECK(semantic_subtree_count(old, removed_child, &removed_nodes));
    CHECK(body_child(old, 0, &old_prefix));
    CHECK(apply_replacement(&fixture, old, paragraph_length, construct_length, 100, 1, NULL, 0,
                            &updated, &measurement));
    CHECK(equal_to_oracle(updated, fixture.flat));
    CHECK(body_child(updated, 0, &new_prefix));
    CHECK(shared_subtree_storage(old, old_prefix, updated, new_prefix));
    /* Most of the store removed: its holes pass half of the handles and the floor, so the edit
     * compacts it. */
    CHECK(removed_nodes * 2 > litryn_authored_result_node_count(old) &&
          removed_nodes >= LITRYN_REUSE_COMPACT_FLOOR && measurement.renumbered);
    CHECK(measurement.catalog_entries_removed != 0);
    litryn_authored_result_destroy(old);
    CHECK(litryn_authored_result_check(updated) == LITRYN_OK);
    CHECK(litryn_authored_reuse_get_storage_state(updated, NULL, &state) == LITRYN_OK);
    CHECK(state.domain_pages_reclaimed != 0);
    CHECK(state.node_holes == 0 &&
          state.live_node_slots == litryn_authored_result_node_count(updated));
    litryn_authored_result_destroy(updated);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), combined, combined_length, 1);
    litryn_deallocate(litryn_allocator_system(), construct, construct_length, 1);
    litryn_deallocate(litryn_allocator_system(), paragraphs, paragraph_length, 1);
    return true;
}

static bool sustained_growth_shrink_history(void)
{
    static const char small[] = "Seed.";
    unsigned char *large = NULL;
    size_t large_length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    size_t minimum_live = SIZE_MAX;
    size_t maximum_live = 0;
    litryn_u32 last_page_high_water = 0;
    CHECK(make_construct(90, true, false, &large, &large_length));
    CHECK(fixture_build(&fixture, small, sizeof(small) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    for (size_t iteration = 0; iteration < 100; ++iteration)
    {
        const void *replacement = (iteration & 1u) == 0 ? (const void *)large : (const void *)small;
        const size_t replacement_length = (iteration & 1u) == 0 ? large_length : sizeof(small) - 1;
        litryn_authored_handle child;
        litryn_authored_origin origin;
        litryn_authored_result *next = NULL;
        litryn_authored_reuse_storage_state state;
        litryn_authored_reuse_measurement measurement;
        CHECK(body_child(current, 0, &child));
        CHECK(whole_origin(current, child, &origin));
        CHECK(apply_replacement(&fixture, current, origin.start, origin.length, 0, 1, replacement,
                                replacement_length, &next, &measurement));
        CHECK(equal_to_oracle(next, fixture.flat));
        CHECK(measurement.placement_rebases == 0);
        litryn_authored_result_destroy(current);
        current = next;
        CHECK(litryn_authored_reuse_get_storage_state(current, NULL, &state) == LITRYN_OK);
        CHECK(state.semantic_pages <= 6 && state.sequence_height == 1 &&
              state.forward_node_map_depth <= 3 && state.catalog_map_depth <= 3 &&
              state.locator_map_depth <= 3);
        CHECK(state.page_id_high_water >= last_page_high_water);
        last_page_high_water = state.page_id_high_water;
        if (iteration >= 4)
        {
            if (state.domain_live_bytes < minimum_live)
            {
                minimum_live = state.domain_live_bytes;
            }
            if (state.domain_live_bytes > maximum_live)
            {
                maximum_live = state.domain_live_bytes;
            }
        }
    }
    CHECK(maximum_live >= minimum_live && maximum_live - minimum_live < 1024 * 1024);
    litryn_authored_result_destroy(current);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), large, large_length, 1);
    return true;
}

static bool repeated_front_insert_remove(void)
{
    static const char inserted[] = "I.\n\n";
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    CHECK(make_paragraphs(32, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    for (size_t iteration = 0; iteration < 100; ++iteration)
    {
        litryn_authored_result *inserted_result = NULL;
        litryn_authored_result *removed_result = NULL;
        litryn_authored_reuse_measurement measurement;
        CHECK(apply_replacement(&fixture, current, 0, 0, 0, 0, inserted, sizeof(inserted) - 1,
                                &inserted_result, &measurement));
        CHECK(equal_to_oracle(inserted_result, fixture.flat));
        CHECK(measurement.placement_rebases == 0);
        CHECK(apply_replacement(&fixture, inserted_result, 0, sizeof(inserted) - 1, 0, 1, NULL, 0,
                                &removed_result, &measurement));
        CHECK(equal_to_oracle(removed_result, fixture.flat));
        litryn_authored_result_destroy(inserted_result);
        litryn_authored_result_destroy(current);
        current = removed_result;
    }
    litryn_authored_result_destroy(current);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

/* The first paragraph of `current` removed with its blank line (make_paragraphs' unit). */
static bool remove_front(proof_fixture *fixture, const litryn_authored_result *current,
                         litryn_authored_result **out,
                         litryn_authored_reuse_measurement *measurement)
{
    CHECK(apply_replacement(fixture, current, 0, 9, 0, 1, NULL, 0, out, measurement));
    CHECK(equal_to_oracle(*out, fixture->flat));
    CHECK(litryn_authored_result_check(*out) == LITRYN_OK);
    return true;
}

/* An edit moves no live node's handle: a removed node's handle is left a hole that names no node
 * again, a made node takes a handle past the last, and holes past half of the handles compact the
 * store in the edit that leaves them, which renumbers every handle and leaves none. */
/* An edit moves no live node's handle: a removed node's handle is left a hole that names no node
 * again, and a made node takes a handle past the last; holes past half of the handles but fewer
 * than the floor leave the store as it is. */
static bool edits_leave_holes_and_move_no_handle(void)
{
    enum
    {
        PARAGRAPHS = 40
    };

    static const char made[] = "N.\n\n";
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    litryn_authored_handle kept[PARAGRAPHS];
    CHECK(make_paragraphs(PARAGRAPHS, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    for (size_t k = 0; k < PARAGRAPHS; ++k)
    {
        CHECK(body_child(current, k, &kept[k]));
    }
    for (size_t removed = 0; removed + 4 < PARAGRAPHS; ++removed)
    {
        litryn_authored_result *next = NULL;
        litryn_authored_reuse_measurement measurement;
        litryn_authored_reuse_storage_state state;
        const size_t count = litryn_authored_result_node_count(current);
        CHECK(remove_front(&fixture, current, &next, &measurement));
        CHECK(litryn_authored_reuse_get_storage_state(next, NULL, &state) == LITRYN_OK);
        /* The document and its content are made again with their handles: no node more. */
        CHECK(!measurement.renumbered && state.node_holes != 0);
        CHECK(litryn_authored_result_node_count(next) == count);
        CHECK(!litryn_authored_reuse_node_live(next, kept[removed].index));
        for (size_t k = removed + 1; k < PARAGRAPHS; ++k)
        {
            litryn_authored_handle now;
            CHECK(body_child(next, k - removed - 1, &now));
            CHECK(now.index == kept[k].index);
        }
        litryn_authored_result_destroy(current);
        current = next;
    }
    {
        litryn_authored_result *before = NULL;
        litryn_authored_result *next = NULL;
        litryn_authored_reuse_measurement measurement;
        litryn_authored_handle now;
        CHECK(remove_front(&fixture, current, &before, &measurement));
        const size_t count = litryn_authored_result_node_count(before);
        CHECK(apply_replacement(&fixture, before, 0, 0, 0, 0, made, sizeof(made) - 1, &next,
                                &measurement));
        CHECK(equal_to_oracle(next, fixture.flat));
        CHECK(litryn_authored_result_check(next) == LITRYN_OK);
        CHECK(!measurement.renumbered);
        CHECK(body_child(next, 0, &now));
        CHECK(now.index >= count);
        litryn_authored_result_destroy(next);
        litryn_authored_result_destroy(before);
    }
    litryn_authored_result_destroy(current);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

/* An edit whose holes compact the store, each allocation of it failing in turn: a failed edit
 * leaves the last result whole, and the edit made again compacts. */
static bool compaction_failure_atomicity(void)
{
    unsigned char *paragraphs = NULL;
    unsigned char *construct = NULL;
    unsigned char *combined = NULL;
    size_t paragraph_length = 0;
    size_t construct_length = 0;
    size_t combined_length = 0;
    size_t failures = 0;
    bool reached_success = false;
    CHECK(make_paragraphs(8, &paragraphs, &paragraph_length));
    CHECK(make_construct(600, false, false, &construct, &construct_length));
    CHECK(join_bytes(paragraphs, paragraph_length, construct, construct_length, &combined,
                     &combined_length));
    /* Every allocation early, then ever more sparsely through the holes and the renumbering. */
    for (size_t fail_offset = 1; !reached_success && fail_offset < 1u << 20;
         fail_offset += 1 + fail_offset / 16)
    {
        test_allocator_state state = {0};
        proof_fixture fixture;
        litryn_authored_result *old = NULL;
        litryn_authored_result *next = NULL;
        litryn_authored_reuse_measurement measurement = {0};
        CHECK(fixture_build_with_allocator(&fixture, combined, combined_length,
                                           test_allocator_make(&state)));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
        const litryn_text_change change = {paragraph_length, construct_length, 0};
        const litryn_text_transition transition = {
            1, 2, combined_length, combined_length - construct_length, &change, 1};
        CHECK(fixture_apply(&fixture, paragraph_length, construct_length, NULL, 0));
        litryn_authored_result *made = NULL;
        CHECK(made_children(&fixture, paragraph_length, 0, &made));
        const litryn_authored_reuse_span span = whole_span(8, 1, made);
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        state.fail_on_attempt = state.attempts + fail_offset;
        next = old;
        const litryn_result r = litryn_authored_reuse_splice(old, &edit, &next, &measurement);
        state.fail_on_attempt = 0;
        if (r == LITRYN_OK)
        {
            reached_success = true;
        }
        else
        {
            ++failures;
            CHECK(next == old);
            CHECK(litryn_authored_result_check(old) == LITRYN_OK);
            CHECK(litryn_authored_reuse_splice(old, &edit, &next, &measurement) == LITRYN_OK);
        }
        CHECK(measurement.renumbered);
        CHECK(equal_to_oracle(next, fixture.flat));
        CHECK(litryn_authored_result_check(next) == LITRYN_OK);
        litryn_authored_result_destroy(made);
        litryn_authored_result_destroy(next);
        litryn_authored_result_destroy(old);
        fixture_destroy(&fixture);
        CHECK(!state.metadata_error && state.live_count == 0 &&
              state.allocations == state.deallocations);
    }
    CHECK(reached_success && failures > 20);
    litryn_deallocate(litryn_allocator_system(), combined, combined_length, 1);
    litryn_deallocate(litryn_allocator_system(), construct, construct_length, 1);
    litryn_deallocate(litryn_allocator_system(), paragraphs, paragraph_length, 1);
    return true;
}

static bool allocation_failure_replacement_case(const void *old_bytes, size_t old_length,
                                                const void *replacement, size_t replacement_length)
{
    proof_fixture after;
    litryn_authored_result *made = NULL;
    size_t failure_count = 0;
    bool reached_success = false;
    CHECK(edited_build(&after, &made, old_bytes, old_length, 0, old_length, replacement,
                       replacement_length));
    for (size_t fail_offset = 1; fail_offset < FAILURE_SWEEP_LIMIT; ++fail_offset)
    {
        test_allocator_state state = {0};
        proof_fixture fixture;
        litryn_authored_result *old = NULL;
        litryn_authored_result *updated = NULL;
        litryn_authored_result *published;
        const litryn_text_change change = {0, old_length, replacement_length};
        const litryn_text_transition transition = {
            1, 2, old_length, old_length - old_length + replacement_length, &change, 1};
        const litryn_authored_reuse_span span = whole_span(0, 1, made);
        size_t baseline_attempts;
        CHECK(fixture_build_with_allocator(&fixture, old_bytes, old_length,
                                           test_allocator_make(&state)));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
        litryn_authored_result_destroy(fixture.flat);
        fixture.flat = NULL;
        {
            const litryn_source_edit source_edit = {0, old_length, replacement, replacement_length};
            CHECK(litryn_source_apply(fixture.source, 1, &source_edit, 1) == LITRYN_OK);
        }
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        baseline_attempts = state.attempts;
        state.fail_on_attempt = baseline_attempts + fail_offset;
        published = old;
        if (litryn_authored_reuse_splice(old, &edit, &published, NULL) == LITRYN_OK)
        {
            reached_success = true;
            CHECK(published != old);
            litryn_authored_result_destroy(published);
            state.fail_on_attempt = 0;
            litryn_authored_result_destroy(old);
            fixture_destroy(&fixture);
            CHECK(!state.metadata_error && state.live_count == 0 &&
                  state.allocations == state.deallocations);
            break;
        }
        ++failure_count;
        CHECK(published == old);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_result_check(old) == LITRYN_OK);
        CHECK(litryn_authored_reuse_splice(old, &edit, &updated, NULL) == LITRYN_OK);
        CHECK(litryn_authored_result_check(updated) == LITRYN_OK);
        CHECK(fixture_refresh(&fixture));
        CHECK(equal_to_oracle(updated, fixture.flat));
        litryn_authored_result_destroy(updated);
        litryn_authored_result_destroy(old);
        fixture_destroy(&fixture);
        CHECK(!state.metadata_error && state.live_count == 0 &&
              state.allocations == state.deallocations);
    }
    CHECK(reached_success && failure_count > 20);
    litryn_authored_result_destroy(made);
    fixture_destroy(&after);
    return true;
}

static bool multi_page_failure_atomicity(void)
{
    static const char small[] = "Small.";
    unsigned char *large = NULL;
    size_t large_length = 0;
    CHECK(make_construct(70, true, false, &large, &large_length));
    CHECK(allocation_failure_replacement_case(small, sizeof(small) - 1, large, large_length));
    CHECK(allocation_failure_replacement_case(large, large_length, small, sizeof(small) - 1));

    {
        proof_fixture fixture;
        proof_fixture after;
        litryn_authored_result *made = NULL;
        litryn_authored_result *old = NULL;
        size_t retain_failures = 0;
        const litryn_text_change change = {0, sizeof(small) - 1, large_length};
        const litryn_text_transition transition = {1,       2, sizeof(small) - 1, large_length,
                                                   &change, 1};
        CHECK(fixture_build(&fixture, small, sizeof(small) - 1));
        CHECK(edited_build(&after, &made, small, sizeof(small) - 1, 0, sizeof(small) - 1, large,
                           large_length));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
        {
            const litryn_source_edit source_edit = {0, sizeof(small) - 1, large, large_length};
            CHECK(litryn_source_apply(fixture.source, 1, &source_edit, 1) == LITRYN_OK);
        }
        const litryn_authored_reuse_span span = whole_span(0, 1, made);
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        for (size_t ordinal = 1; ordinal < 1024; ++ordinal)
        {
            litryn_authored_result *published = old;
            litryn_result status;
            CHECK(test_reuse_fail_retain(old, ordinal) == LITRYN_OK);
            status = litryn_authored_reuse_splice(old, &edit, &published, NULL);
            CHECK(test_reuse_fail_retain(old, 0) == LITRYN_OK);
            if (status == LITRYN_OK)
            {
                litryn_authored_result_destroy(published);
                break;
            }
            ++retain_failures;
            CHECK(status == LITRYN_ERROR_LIMIT && published == old);
            CHECK(litryn_authored_result_check(old) == LITRYN_OK);
        }
        CHECK(retain_failures > 10);
        litryn_authored_result_destroy(old);
        litryn_authored_result_destroy(made);
        fixture_destroy(&after);
        fixture_destroy(&fixture);
    }
    litryn_deallocate(litryn_allocator_system(), large, large_length, 1);
    return true;
}

static bool placement_rebase_failure_atomicity(void)
{
    static const char inserted[] = "Inserted.\n\n";
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture after;
    litryn_authored_result *made = NULL;
    size_t failures = 0;
    bool reached_success = false;
    CHECK(make_paragraphs(64, &bytes, &length));
    CHECK(edited_build(&after, &made, bytes, length, 0, 0, inserted, sizeof(inserted) - 1));
    for (size_t fail_offset = 1; fail_offset < FAILURE_SWEEP_LIMIT; ++fail_offset)
    {
        test_allocator_state state = {0};
        proof_fixture fixture;
        litryn_authored_result *base = NULL;
        litryn_authored_result *tight = NULL;
        litryn_authored_result *updated = NULL;
        litryn_authored_result *published;
        const litryn_text_change change = {0, 0, sizeof(inserted) - 1};
        const litryn_text_transition transition = {
            1, 2, length, length + sizeof(inserted) - 1, &change, 1};
        const litryn_authored_reuse_span span = whole_span(0, 0, made);
        size_t baseline_attempts;
        CHECK(fixture_build_with_allocator(&fixture, bytes, length, test_allocator_make(&state)));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &base, NULL) == LITRYN_OK);
        CHECK(test_reuse_rekey(base, 1, &tight) == LITRYN_OK);
        litryn_authored_result_destroy(base);
        litryn_authored_result_destroy(fixture.flat);
        fixture.flat = NULL;
        {
            const litryn_source_edit source_edit = {0, 0, inserted, sizeof(inserted) - 1};
            CHECK(litryn_source_apply(fixture.source, 1, &source_edit, 1) == LITRYN_OK);
        }
        const litryn_authored_reuse_edit edit =
            root_edit(tight, &transition, fixture.source, &span);
        baseline_attempts = state.attempts;
        state.fail_on_attempt = baseline_attempts + fail_offset;
        published = tight;
        if (litryn_authored_reuse_splice(tight, &edit, &published, NULL) == LITRYN_OK)
        {
            reached_success = true;
            litryn_authored_result_destroy(published);
            state.fail_on_attempt = 0;
            litryn_authored_result_destroy(tight);
            fixture_destroy(&fixture);
            CHECK(!state.metadata_error && state.live_count == 0 &&
                  state.allocations == state.deallocations);
            break;
        }
        ++failures;
        CHECK(published == tight);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_result_check(tight) == LITRYN_OK);
        CHECK(litryn_authored_reuse_splice(tight, &edit, &updated, NULL) == LITRYN_OK);
        CHECK(fixture_refresh(&fixture));
        CHECK(equal_to_oracle(updated, fixture.flat));
        litryn_authored_result_destroy(updated);
        litryn_authored_result_destroy(tight);
        fixture_destroy(&fixture);
        CHECK(!state.metadata_error && state.live_count == 0 &&
              state.allocations == state.deallocations);
    }
    CHECK(reached_success && failures > 20);
    litryn_authored_result_destroy(made);
    fixture_destroy(&after);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

static bool structural_replacement_and_old_new_views(void)
{
    static const char old_bytes[] =
        "Alpha.\n\nBeta.\n\n\\thing(width: 70%, height :  10000000cm / 2)";
    static const char replacement_bytes[] = "Alpha \\strong{bold}.\n";
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    litryn_source *old_source = NULL;
    litryn_authored_result *reusable = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_handle old_rich;
    litryn_authored_handle new_rich;
    litryn_authored_origin old_origin;
    litryn_authored_origin new_origin;
    test_reuse_probe old_probe;
    test_reuse_probe new_probe;
    litryn_authored_reuse_storage_state state;
    litryn_authored_reuse_measurement initialization = {0};
    litryn_authored_reuse_measurement update = {0};
    const litryn_text_change change = {0, 7, sizeof(replacement_bytes) - 1};
    const litryn_text_transition transition = {
        1,
        2,
        sizeof(old_bytes) - 1,
        sizeof(old_bytes) - 1 - 7 + sizeof(replacement_bytes) - 1,
        &change,
        1};
    CHECK(fixture_build(&fixture, old_bytes, sizeof(old_bytes) - 1));
    CHECK(litryn_source_create(litryn_allocator_system(), old_bytes, sizeof(old_bytes) - 1,
                               &old_source) == LITRYN_OK);
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &reusable, &initialization) == LITRYN_OK);
    CHECK(equal_to_oracle(reusable, fixture.flat));
    CHECK(body_child(reusable, 2, &old_rich));
    CHECK(whole_origin(reusable, old_rich, &old_origin));
    CHECK(old_origin.start == 15 && old_origin.length == 44);
    CHECK(test_reuse_probe_root_child(reusable, 2, &old_probe) == LITRYN_OK);
    CHECK(fixture_apply(&fixture, 0, 7, replacement_bytes, sizeof(replacement_bytes) - 1));
    CHECK(made_children(&fixture, 0, sizeof(replacement_bytes) - 1, &made));
    const litryn_authored_reuse_span span = whole_span(0, 1, made);
    const litryn_authored_reuse_edit edit = root_edit(reusable, &transition, fixture.source, &span);
    CHECK(litryn_authored_reuse_splice(reusable, &edit, &updated, &update) == LITRYN_OK);
    litryn_authored_result_destroy(made);
    CHECK(equal_to_oracle(updated, fixture.flat));
    CHECK(litryn_authored_result_node_count(updated) !=
          litryn_authored_result_node_count(reusable));
    CHECK(body_child(updated, 2, &new_rich));
    CHECK(whole_origin(updated, new_rich, &new_origin));
    CHECK(new_origin.start == 29 && new_origin.length == old_origin.length);
    CHECK(shifted_subtree(reusable, old_rich, updated, new_rich, 14));
    CHECK(test_reuse_probe_root_child(updated, 2, &new_probe) == LITRYN_OK);
    CHECK(old_probe.semantic_page_identity == new_probe.semantic_page_identity);
    CHECK(old_probe.semantic_record_identity == new_probe.semantic_record_identity);
    CHECK(old_probe.origin_group_identity == new_probe.origin_group_identity);
    CHECK(litryn_authored_reuse_get_storage_state(updated, reusable, &state) == LITRYN_OK);
    CHECK(state.shared_semantic_pages != 0 && update.semantic_pages_shared != 0);
    CHECK(update.semantic_records_copied_or_created < litryn_authored_result_node_count(updated));
    CHECK(update.validation_records_visited < litryn_authored_result_node_count(updated));
    {
        char old_name[5];
        char new_name[5];
        litryn_authored_construct_info construct;
        litryn_authored_origin segment;
        CHECK(litryn_authored_result_construct(reusable, old_rich, &construct) == LITRYN_OK);
        CHECK(litryn_authored_result_name_segment(reusable, construct.name, 0, &segment) ==
              LITRYN_OK);
        CHECK(segment.length == sizeof(old_name));
        CHECK(litryn_authored_result_copy_origin(reusable, &segment,
                                                 (litryn_source_id){PROOF_SOURCE_ID}, old_source,
                                                 old_name) == LITRYN_OK);
        CHECK(litryn_authored_result_construct(updated, new_rich, &construct) == LITRYN_OK);
        CHECK(litryn_authored_result_name_segment(updated, construct.name, 0, &segment) ==
              LITRYN_OK);
        CHECK(segment.length == sizeof(new_name));
        CHECK(litryn_authored_result_copy_origin(updated, &segment,
                                                 (litryn_source_id){PROOF_SOURCE_ID},
                                                 fixture.source, new_name) == LITRYN_OK);
        CHECK(memcmp(old_name, "thing", 5) == 0 && memcmp(new_name, "thing", 5) == 0);
    }
    litryn_authored_result_destroy(reusable);
    CHECK(litryn_authored_result_check(updated) == LITRYN_OK);
    litryn_authored_result_destroy(updated);
    litryn_source_destroy(old_source);
    fixture_destroy(&fixture);
    return true;
}

static bool replacement_keeps_the_handles_before_it(void)
{
    static const char old_bytes[] = "First.\n\nAlpha \\strong{bold}.\n\nBeta.";
    static const char replacement[] = "Alpha.\n";
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    litryn_authored_result *old = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_handle old_rich;
    litryn_authored_handle new_rich;
    test_reuse_probe old_probe;
    test_reuse_probe new_probe;
    litryn_authored_reuse_storage_state state;
    litryn_authored_reuse_measurement measurement;
    litryn_authored_handle old_bold;
    litryn_authored_origin old_bold_origin;
    litryn_text_change change;
    litryn_text_transition transition;
    CHECK(fixture_build(&fixture, old_bytes, sizeof(old_bytes) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    CHECK(body_child(old, 0, &old_rich));
    CHECK(body_child(old, 1, &old_bold));
    CHECK(whole_origin(old, old_bold, &old_bold_origin));
    CHECK(test_reuse_probe_root_child(old, 0, &old_probe) == LITRYN_OK);
    change = (litryn_text_change){old_bold_origin.start, old_bold_origin.length,
                                  sizeof(replacement) - 1};
    transition = (litryn_text_transition){1,
                                          2,
                                          sizeof(old_bytes) - 1,
                                          sizeof(old_bytes) - 1 - old_bold_origin.length +
                                              sizeof(replacement) - 1,
                                          &change,
                                          1};
    CHECK(fixture_apply(&fixture, old_bold_origin.start, old_bold_origin.length, replacement,
                        sizeof(replacement) - 1));
    CHECK(made_children(&fixture, old_bold_origin.start, sizeof(replacement) - 1, &made));
    const litryn_authored_reuse_span span = whole_span(1, 1, made);
    const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
    CHECK(litryn_authored_reuse_splice(old, &edit, &updated, &measurement) == LITRYN_OK);
    CHECK(equal_to_oracle(updated, fixture.flat));
    CHECK(body_child(updated, 0, &new_rich));
    CHECK(test_reuse_probe_root_child(updated, 0, &new_probe) == LITRYN_OK);
    CHECK(old_probe.semantic_record_identity == new_probe.semantic_record_identity);
    CHECK(old_rich.index == new_rich.index);
    CHECK(litryn_authored_reuse_get_storage_state(updated, old, &state) == LITRYN_OK);
    CHECK(state.unused_node_slots != 0 && state.shared_semantic_pages != 0);
    CHECK(measurement.catalog_entries_removed != 0);
    litryn_authored_result_destroy(updated);
    CHECK(litryn_authored_result_check(old) == LITRYN_OK);
    litryn_authored_result_destroy(old);
    litryn_authored_result_destroy(made);
    fixture_destroy(&fixture);
    return true;
}

static bool syntax_displacement_and_missing_origins(void)
{
    static const char comment_old[] = "Alpha.\n\n-- note\n\nBeta.\n";
    static const char comment_new[] = "-- longer note\n";
    static const char malformed_old[] =
        "Lead.\n\n\\figure(width :  , caption: {Still here})\n\nTail.\n";
    static const char malformed_new[] = "Leading.\n";
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    litryn_authored_result *old = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_result *fixed = NULL;
    litryn_authored_handle old_beta;
    litryn_authored_handle new_beta;
    test_reuse_probe old_probe;
    test_reuse_probe new_probe;
    litryn_authored_reuse_measurement malformed_initialization = {0};
    const litryn_text_change comment_change = {8, 8, sizeof(comment_new) - 1};
    const litryn_text_transition comment_transition = {1,
                                                       2,
                                                       sizeof(comment_old) - 1,
                                                       sizeof(comment_old) - 1 - 8 +
                                                           sizeof(comment_new) - 1,
                                                       &comment_change,
                                                       1};
    CHECK(fixture_build(&fixture, comment_old, sizeof(comment_old) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    CHECK(body_child(old, 1, &old_beta));
    CHECK(test_reuse_probe_root_child(old, 1, &old_probe) == LITRYN_OK);
    CHECK(fixture_apply(&fixture, 8, 8, comment_new, sizeof(comment_new) - 1));
    CHECK(made_children(&fixture, 8, sizeof(comment_new) - 1, &made));
    {
        const litryn_authored_reuse_span span = whole_span(1, 0, made);
        const litryn_authored_reuse_edit edit =
            root_edit(old, &comment_transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(old, &edit, &updated, NULL) == LITRYN_OK);
    }
    CHECK(equal_to_oracle(updated, fixture.flat));
    CHECK(body_child(updated, 1, &new_beta));
    CHECK(test_reuse_probe_root_child(updated, 1, &new_probe) == LITRYN_OK);
    CHECK(old_probe.semantic_record_identity == new_probe.semantic_record_identity &&
          old_probe.origin_group_identity == new_probe.origin_group_identity);
    CHECK(shifted_subtree(old, old_beta, updated, new_beta, 7));
    litryn_authored_result_destroy(updated);
    litryn_authored_result_destroy(old);
    litryn_authored_result_destroy(made);
    made = NULL;
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, malformed_old, sizeof(malformed_old) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, &malformed_initialization) ==
          LITRYN_OK);
    /* One group an item: the document's three, and the caption's child where that is an item. */
    CHECK(malformed_initialization.origin_groups_created == (LITRYN_REUSE_ITEM_NODES > 1 ? 3 : 4));
    {
        litryn_authored_handle construct;
        litryn_authored_handle missing;
        litryn_authored_node_info construct_info;
        litryn_authored_origin origin;
        litryn_authored_origin construct_whole;
        litryn_authored_issue issue;
        test_reuse_origin_probe construct_probe;
        test_reuse_origin_probe missing_probe;
        size_t construct_whole_index = SIZE_MAX;
        CHECK(body_child(old, 1, &construct));
        CHECK(find_first_kind(old, LITRYN_AUTHORED_MISSING, &missing));
        CHECK(litryn_authored_result_node(old, construct, &construct_info) == LITRYN_OK);
        for (size_t i = 0; i < construct_info.origin_count; ++i)
        {
            CHECK(litryn_authored_result_origin(old, construct, i, &construct_whole) == LITRYN_OK);
            if (construct_whole.role == LITRYN_AUTHORED_ORIGIN_WHOLE &&
                construct_whole.occurrence == 0)
            {
                construct_whole_index = i;
                break;
            }
        }
        CHECK(construct_whole_index != SIZE_MAX);
        CHECK(litryn_authored_result_origin(old, missing, 0, &origin) == LITRYN_OK);
        CHECK(origin.start == 24 && origin.length == 0 &&
              origin.role == LITRYN_AUTHORED_ORIGIN_INSERTION_POINT);
        CHECK(construct_whole.start <= origin.start &&
              origin.start <= construct_whole.start + construct_whole.length);
        CHECK(test_reuse_probe_origin(old, construct, construct_whole_index, &construct_probe) ==
              LITRYN_OK);
        CHECK(test_reuse_probe_origin(old, missing, 0, &missing_probe) == LITRYN_OK);
        /* An item is one group: every origin in it is from the one place it starts. */
        CHECK(construct_probe.group == missing_probe.group &&
              construct_probe.placement_key == missing_probe.placement_key &&
              construct_probe.current_group_base == missing_probe.current_group_base);
        CHECK(litryn_authored_result_issue(old, missing, 0, &issue) == LITRYN_OK);
        CHECK(issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
              issue.code == LITRYN_SYNTAX_DIAG_MISSING && issue.has_origin &&
              issue.origin.start == origin.start && issue.origin.length == 0);
    }
    {
        const litryn_text_change change = {0, 6, sizeof(malformed_new) - 1};
        const litryn_text_transition transition = {
            1,
            2,
            sizeof(malformed_old) - 1,
            sizeof(malformed_old) - 1 - 6 + sizeof(malformed_new) - 1,
            &change,
            1};
        CHECK(fixture_apply(&fixture, 0, 6, malformed_new, sizeof(malformed_new) - 1));
        CHECK(made_children(&fixture, 0, sizeof(malformed_new) - 1, &made));
        const litryn_authored_reuse_span span = whole_span(0, 1, made);
        const litryn_authored_reuse_edit malformed_edit =
            root_edit(old, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(old, &malformed_edit, &updated, NULL) == LITRYN_OK);
        litryn_authored_result_destroy(made);
        made = NULL;
    }
    CHECK(equal_to_oracle(updated, fixture.flat));
    {
        litryn_authored_handle missing;
        litryn_authored_origin origin;
        CHECK(find_first_kind(updated, LITRYN_AUTHORED_MISSING, &missing));
        CHECK(litryn_authored_result_origin(updated, missing, 0, &origin) == LITRYN_OK);
        CHECK(origin.start == 27 && origin.length == 0);
    }
    {
        static const char fixed_construct[] = "\\figure(width :  1, caption: {Still here})\n";
        litryn_authored_handle construct;
        litryn_authored_origin origin;
        litryn_text_change change;
        litryn_text_transition transition;
        CHECK(body_child(updated, 1, &construct));
        CHECK(whole_origin_envelope(updated, construct, &origin));
        change = (litryn_text_change){origin.start, origin.length, sizeof(fixed_construct) - 1};
        transition = (litryn_text_transition){2,
                                              3,
                                              litryn_source_length(fixture.source),
                                              litryn_source_length(fixture.source) - origin.length +
                                                  sizeof(fixed_construct) - 1,
                                              &change,
                                              1};
        CHECK(fixture_apply(&fixture, origin.start, origin.length, fixed_construct,
                            sizeof(fixed_construct) - 1));
        CHECK(made_children(&fixture, origin.start, sizeof(fixed_construct) - 1, &made));
        const litryn_authored_reuse_span span = whole_span(1, 1, made);
        const litryn_authored_reuse_edit fixed_edit =
            root_edit(updated, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(updated, &fixed_edit, &fixed, NULL) == LITRYN_OK);
        CHECK(equal_to_oracle(fixed, fixture.flat));
        for (litryn_authored_handle h = litryn_authored_handle_null();
             litryn_authored_result_next_node(fixed, &h);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(fixed, h, &info) == LITRYN_OK);
            CHECK(info.kind != LITRYN_AUTHORED_MISSING);
        }
        litryn_authored_result_destroy(made);
    }
    litryn_authored_result_destroy(fixed);
    litryn_authored_result_destroy(updated);
    litryn_authored_result_destroy(old);
    fixture_destroy(&fixture);
    return true;
}

static bool large_sequence_case(size_t count, size_t insertion_index)
{
    static const char inserted[] = "Inserted.\n\n";
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    litryn_authored_result *old = NULL;
    litryn_authored_result *inserted_result = NULL;
    litryn_authored_result *removed_result = NULL;
    litryn_authored_handle boundary;
    litryn_authored_origin boundary_origin;
    test_reuse_probe before_probe;
    test_reuse_probe after_probe;
    litryn_authored_reuse_storage_state state;
    litryn_authored_reuse_measurement insertion_measurement;
    size_t insertion_start;
    CHECK(make_paragraphs(count, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    if (insertion_index < count)
    {
        CHECK(body_child(old, insertion_index, &boundary));
        CHECK(whole_origin(old, boundary, &boundary_origin));
        insertion_start = boundary_origin.start;
        CHECK(test_reuse_probe_root_child(old, insertion_index, &before_probe) == LITRYN_OK);
    }
    else
    {
        insertion_start = length;
        CHECK(test_reuse_probe_root_child(old, count - 1, &before_probe) == LITRYN_OK);
    }
    {
        const litryn_text_change change = {insertion_start, 0, sizeof(inserted) - 1};
        const litryn_text_transition transition = {
            1, 2, length, length + sizeof(inserted) - 1, &change, 1};
        CHECK(fixture_apply(&fixture, insertion_start, 0, inserted, sizeof(inserted) - 1));
        CHECK(made_children(&fixture, insertion_start, sizeof(inserted) - 1, &made));
        const litryn_authored_reuse_span span = whole_span(insertion_index, 0, made);
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(old, &edit, &inserted_result, &insertion_measurement) ==
              LITRYN_OK);
    }
    CHECK(equal_to_oracle(inserted_result, fixture.flat));
    CHECK(litryn_authored_reuse_get_storage_state(inserted_result, old, &state) == LITRYN_OK);
    CHECK(state.root_children == count + 1 && state.sequence_height > 1 &&
          state.shared_sequence_nodes != 0 && state.shared_semantic_pages != 0);
    CHECK(insertion_measurement.semantic_records_copied_or_created < count);
    CHECK(insertion_measurement.mapping_entries_changed < count);
    CHECK(test_reuse_probe_root_child(inserted_result,
                                      insertion_index < count ? insertion_index + 1 : count - 1,
                                      &after_probe) == LITRYN_OK);
    CHECK(before_probe.semantic_record_identity == after_probe.semantic_record_identity);
    {
        const litryn_text_change change = {insertion_start, sizeof(inserted) - 1, 0};
        const litryn_text_transition transition = {2,      3,       length + sizeof(inserted) - 1,
                                                   length, &change, 1};
        CHECK(fixture_apply(&fixture, insertion_start, sizeof(inserted) - 1, NULL, 0));
        litryn_authored_result_destroy(made);
        made = NULL;
        CHECK(made_children(&fixture, insertion_start, 0, &made));
        const litryn_authored_reuse_span span = whole_span(insertion_index, 1, made);
        const litryn_authored_reuse_edit edit =
            root_edit(inserted_result, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(inserted_result, &edit, &removed_result, NULL) ==
              LITRYN_OK);
    }
    CHECK(equal_to_oracle(removed_result, fixture.flat));
    CHECK(litryn_authored_reuse_get_storage_state(removed_result, inserted_result, &state) ==
          LITRYN_OK);
    CHECK(state.root_children == count && state.shared_semantic_pages != 0);
    litryn_authored_result_destroy(inserted_result);
    CHECK(litryn_authored_result_check(old) == LITRYN_OK);
    litryn_authored_result_destroy(old);
    CHECK(litryn_authored_result_check(removed_result) == LITRYN_OK);
    litryn_authored_result_destroy(removed_result);
    litryn_authored_result_destroy(made);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

static bool large_ordered_content_and_rebase(void)
{
    static const char inserted[] = "Inserted.\n\n";
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    litryn_authored_result *base = NULL;
    litryn_authored_result *tight = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_reuse_measurement measurement;
    CHECK(large_sequence_case(257, 0));
    CHECK(large_sequence_case(257, 128));
    CHECK(large_sequence_case(257, 257));
    CHECK(make_paragraphs(64, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &base, NULL) == LITRYN_OK);
    CHECK(test_reuse_rekey(base, 1, &tight) == LITRYN_OK);
    CHECK(equal_to_oracle(tight, fixture.flat));
    {
        const litryn_text_change change = {0, 0, sizeof(inserted) - 1};
        const litryn_text_transition transition = {
            1, 2, length, length + sizeof(inserted) - 1, &change, 1};
        CHECK(fixture_apply(&fixture, 0, 0, inserted, sizeof(inserted) - 1));
        CHECK(made_children(&fixture, 0, sizeof(inserted) - 1, &made));
        const litryn_authored_reuse_span span = whole_span(0, 0, made);
        const litryn_authored_reuse_edit edit =
            root_edit(tight, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(tight, &edit, &updated, &measurement) == LITRYN_OK);
    }
    CHECK(equal_to_oracle(updated, fixture.flat));
    CHECK(measurement.placement_rebases == 1 && measurement.placement_rebase_items == 64);
    litryn_authored_result_destroy(updated);
    litryn_authored_result_destroy(tight);
    litryn_authored_result_destroy(base);
    litryn_authored_result_destroy(made);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return true;
}

static bool invalid_inputs_and_summary_detection(void)
{
    static const char old_text[] = "Alpha.\n\nBeta.\n";
    static const char replacement[] = "Longer.\n";
    static const char unsupported_root[] = "Outside.\n\n\\document{Body}";
    proof_fixture fixture;
    litryn_authored_result *made = NULL;
    proof_fixture unsupported;
    litryn_authored_result *old = NULL;
    litryn_authored_result *corrupt = NULL;
    litryn_authored_result *sentinel;
    const litryn_text_change change = {0, 7, sizeof(replacement) - 1};
    litryn_text_transition transition = {
        1, 2, sizeof(old_text) - 1, sizeof(old_text) - 1 - 7 + sizeof(replacement) - 1, &change, 1};
    CHECK(fixture_build(&fixture, old_text, sizeof(old_text) - 1));
    CHECK(fixture_build(&unsupported, unsupported_root, sizeof(unsupported_root) - 1));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    CHECK(litryn_authored_reuse_initialize(unsupported.flat, &corrupt, NULL) == LITRYN_ERROR_LIMIT);
    CHECK(corrupt == NULL);
    CHECK(fixture_apply(&fixture, 0, 7, replacement, sizeof(replacement) - 1));
    CHECK(made_children(&fixture, 0, sizeof(replacement) - 1, &made));
    litryn_authored_reuse_span span = whole_span(0, 1, made);
    litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
    sentinel = old;
    edit.source_id.value = 92;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    edit.source_id.value = PROOF_SOURCE_ID;
    span.first = 9;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    span.first = 0;
    span.count = 3;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    span.count = 1;
    span.change_count = 0;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    span.change_count = 1;
    edit.content = litryn_authored_result_root(old); /* Not a Content node. */
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    CHECK(litryn_authored_result_root_content(old, &edit.content) == LITRYN_OK);
    {
        /* Past the bytes the span holds, into the child after it. */
        litryn_text_change bad_change = change;
        bad_change.old_start = 2;
        transition.changes = &bad_change;
        CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == old);
        transition.changes = &change;
    }
    {
        litryn_authored_source_entry *made_source =
            (litryn_authored_source_entry *)(uintptr_t)litryn_authored_table_get(&made->sources, 0);
        CHECK(made_source != NULL);
        made_source->id.value = PROOF_SOURCE_ID + 1;
        CHECK(litryn_authored_result_check(made) == LITRYN_OK);
        CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == old);
        made_source->id.value = PROOF_SOURCE_ID;
    }
    transition.old_revision = 0;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          sentinel == old);
    transition.old_revision = 1;
    edit.new_source = unsupported.source;
    CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    edit.new_source = fixture.source;
    {
        litryn_authored_handle made_content;
        litryn_authored_node_record *record;
        CHECK(result_body(made, &made_content));
        record = (litryn_authored_node_record *)(uintptr_t)litryn_authored_table_get(
            &made->nodes, made_content.index);
        CHECK(record != NULL);
        ++record->children.count;
        CHECK(litryn_authored_result_check(made) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == old);
        --record->children.count;
        CHECK(litryn_authored_result_check(made) == LITRYN_OK);
    }
    CHECK(test_reuse_corrupt_summary(old, &corrupt) == LITRYN_OK);
    CHECK(litryn_authored_result_check(corrupt) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_reuse_splice(corrupt, &edit, &sentinel, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == old);
    CHECK(litryn_authored_result_check(old) == LITRYN_OK);
    litryn_authored_result_destroy(corrupt);
    litryn_authored_result_destroy(old);
    fixture_destroy(&unsupported);
    litryn_authored_result_destroy(made);
    fixture_destroy(&fixture);
    return true;
}

static bool repeated_history_and_plain_text(void)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    proof_fixture fixture;
    litryn_authored_result *current = NULL;
    litryn_authored_reuse_storage_state initial_state;
    size_t maximum_live = 0;
    size_t minimum_live = SIZE_MAX;
    CHECK(make_paragraphs(128, &bytes, &length));
    CHECK(fixture_build(&fixture, bytes, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &current, NULL) == LITRYN_OK);
    CHECK(litryn_authored_reuse_get_storage_state(current, NULL, &initial_state) == LITRYN_OK);
    for (size_t iteration = 0; iteration < 400; ++iteration)
    {
        const size_t child_index = iteration % 2 == 0 ? 1 : 100;
        const char marker = iteration % 4 < 2 ? 'Q' : 'P';
        char replacement[9];
        litryn_authored_handle child;
        litryn_authored_origin origin;
        litryn_authored_result *made = NULL;
        litryn_authored_result *next = NULL;
        litryn_authored_reuse_storage_state state;
        litryn_text_change change;
        litryn_text_transition transition;
        CHECK(body_child(current, child_index, &child));
        CHECK(whole_origin(current, child, &origin));
        CHECK(origin.length == 8);
        CHECK(snprintf(replacement, sizeof(replacement), "%c%05zu.\n", marker, child_index) == 8);
        change = (litryn_text_change){origin.start, origin.length, sizeof(replacement) - 1};
        transition = (litryn_text_transition){litryn_source_revision(fixture.source),
                                              litryn_source_revision(fixture.source) + 1,
                                              litryn_source_length(fixture.source),
                                              litryn_source_length(fixture.source),
                                              &change,
                                              1};
        CHECK(fixture_apply(&fixture, origin.start, origin.length, replacement,
                            sizeof(replacement) - 1));
        CHECK(made_children(&fixture, origin.start, sizeof(replacement) - 1, &made));
        const litryn_authored_reuse_span span = whole_span(child_index, 1, made);
        const litryn_authored_reuse_edit edit =
            root_edit(current, &transition, fixture.source, &span);
        CHECK(litryn_authored_reuse_splice(current, &edit, &next, NULL) == LITRYN_OK);
        CHECK(equal_to_oracle(next, fixture.flat));
        litryn_authored_result_destroy(made);
        litryn_authored_result_destroy(current);
        current = next;
        CHECK(litryn_authored_reuse_get_storage_state(current, NULL, &state) == LITRYN_OK);
        CHECK(state.semantic_pages <= initial_state.semantic_pages + 2);
        CHECK(state.sequence_height <= initial_state.sequence_height + 2);
        if (iteration >= 4)
        {
            if (state.domain_live_bytes > maximum_live)
            {
                maximum_live = state.domain_live_bytes;
            }
            if (state.domain_live_bytes < minimum_live)
            {
                minimum_live = state.domain_live_bytes;
            }
        }
    }
    CHECK(maximum_live >= minimum_live && maximum_live - minimum_live < 256 * 1024);
    {
        litryn_authored_reuse_storage_state state;
        CHECK(litryn_authored_reuse_get_storage_state(current, NULL, &state) == LITRYN_OK);
        CHECK(state.domain_pages_reclaimed >= 400);
    }
    litryn_authored_result_destroy(current);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);

    {
        const size_t plain_length = 1024 * 1024;
        unsigned char *plain;
        proof_fixture plain_fixture;
        litryn_authored_result *plain_reuse = NULL;
        litryn_authored_reuse_storage_state state;
        CHECK(litryn_allocate(litryn_allocator_system(), plain_length, 1, (void **)&plain) ==
              LITRYN_OK);
        memset(plain, 'x', plain_length);
        CHECK(fixture_build(&plain_fixture, plain, plain_length));
        CHECK(litryn_authored_reuse_initialize(plain_fixture.flat, &plain_reuse, NULL) ==
              LITRYN_OK);
        CHECK(litryn_authored_reuse_get_storage_state(plain_reuse, NULL, &state) == LITRYN_OK);
        CHECK(state.live_node_slots == 4 && state.semantic_pages == 2 &&
              state.domain_live_bytes < plain_length / 4);
        litryn_authored_result_destroy(plain_reuse);
        fixture_destroy(&plain_fixture);
        litryn_deallocate(litryn_allocator_system(), plain, plain_length, 1);
    }
    return true;
}

static bool allocation_and_retain_failures(void)
{
    static const char old_text[] = "Alpha.\n\nBeta.\n";
    static const char replacement[] = "Alpha \\strong{bold}.\n";
    size_t allocation_failures = 0;
    proof_fixture after;
    litryn_authored_result *made = NULL;
    CHECK(edited_build(&after, &made, old_text, sizeof(old_text) - 1, 0, 7, replacement,
                       sizeof(replacement) - 1));
    const litryn_authored_reuse_span span = whole_span(0, 1, made);
    for (size_t fail_offset = 1; fail_offset < 512; ++fail_offset)
    {
        test_allocator_state state = {0};
        proof_fixture fixture;
        litryn_authored_result *old = NULL;
        litryn_authored_result *updated = NULL;
        litryn_authored_result *sentinel;
        size_t baseline_attempts;
        const litryn_text_change change = {0, 7, sizeof(replacement) - 1};
        const litryn_text_transition transition = {
            1,       2, sizeof(old_text) - 1, sizeof(old_text) - 1 - 7 + sizeof(replacement) - 1,
            &change, 1};
        CHECK(fixture_build_with_allocator(&fixture, old_text, sizeof(old_text) - 1,
                                           test_allocator_make(&state)));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
        litryn_authored_result_destroy(fixture.flat);
        fixture.flat = NULL;
        {
            const litryn_source_edit source_edit = {0, 7, replacement, sizeof(replacement) - 1};
            CHECK(litryn_source_apply(fixture.source, 1, &source_edit, 1) == LITRYN_OK);
        }
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        baseline_attempts = state.attempts;
        state.fail_on_attempt = baseline_attempts + fail_offset;
        sentinel = old;
        if (litryn_authored_reuse_splice(old, &edit, &sentinel, NULL) == LITRYN_OK)
        {
            CHECK(sentinel != old);
            litryn_authored_result_destroy(sentinel);
            state.fail_on_attempt = 0;
            litryn_authored_result_destroy(old);
            fixture_destroy(&fixture);
            CHECK(!state.metadata_error && state.live_count == 0 &&
                  state.allocations == state.deallocations);
            break;
        }
        ++allocation_failures;
        CHECK(sentinel == old);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_result_check(old) == LITRYN_OK);
        CHECK(litryn_authored_reuse_splice(old, &edit, &updated, NULL) == LITRYN_OK);
        CHECK(litryn_authored_result_check(updated) == LITRYN_OK);
        litryn_authored_result_destroy(updated);
        litryn_authored_result_destroy(old);
        fixture_destroy(&fixture);
        CHECK(!state.metadata_error && state.live_count == 0 &&
              state.allocations == state.deallocations);
    }
    CHECK(allocation_failures > 20);

    {
        proof_fixture fixture;
        litryn_authored_result *old = NULL;
        size_t retain_failures = 0;
        const litryn_text_change change = {0, 7, sizeof(replacement) - 1};
        const litryn_text_transition transition = {
            1,       2, sizeof(old_text) - 1, sizeof(old_text) - 1 - 7 + sizeof(replacement) - 1,
            &change, 1};
        CHECK(fixture_build(&fixture, old_text, sizeof(old_text) - 1));
        CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
        {
            const litryn_source_edit source_edit = {0, 7, replacement, sizeof(replacement) - 1};
            CHECK(litryn_source_apply(fixture.source, 1, &source_edit, 1) == LITRYN_OK);
        }
        const litryn_authored_reuse_edit edit = root_edit(old, &transition, fixture.source, &span);
        for (size_t ordinal = 1; ordinal < 512; ++ordinal)
        {
            litryn_authored_result *published = old;
            litryn_result status;
            CHECK(test_reuse_fail_retain(old, ordinal) == LITRYN_OK);
            status = litryn_authored_reuse_splice(old, &edit, &published, NULL);
            CHECK(test_reuse_fail_retain(old, 0) == LITRYN_OK);
            if (status == LITRYN_OK)
            {
                CHECK(published != old);
                litryn_authored_result_destroy(published);
                break;
            }
            ++retain_failures;
            CHECK(status == LITRYN_ERROR_LIMIT && published == old);
            CHECK(litryn_authored_result_check(old) == LITRYN_OK);
        }
        CHECK(retain_failures > 10);
        {
            litryn_authored_result *updated = NULL;
            CHECK(litryn_authored_reuse_splice(old, &edit, &updated, NULL) == LITRYN_OK);
            litryn_authored_result_destroy(updated);
        }
        litryn_authored_result_destroy(old);
        fixture_destroy(&fixture);
    }
    litryn_authored_result_destroy(made);
    fixture_destroy(&after);
    return true;
}

static bool initialization_validation_failure_propagation(void)
{
    static const char text[] = "Alpha.\n\nBeta.\n";
    test_allocator_state state = {0};
    proof_fixture fixture;
    litryn_authored_result *published;
    litryn_result status;

    CHECK(fixture_build_with_allocator(&fixture, text, sizeof(text) - 1,
                                       test_allocator_make(&state)));
    published = fixture.flat;
    state.fail_on_attempt = state.attempts + 1;
    status = litryn_authored_reuse_initialize(fixture.flat, &published, NULL);
    CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(status != LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(published == fixture.flat);

    state.fail_on_attempt = 0;
    CHECK(litryn_authored_result_check(fixture.flat) == LITRYN_OK);
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &published, NULL) == LITRYN_OK);
    CHECK(published != fixture.flat);
    CHECK(litryn_authored_result_check(published) == LITRYN_OK);
    litryn_authored_result_destroy(published);
    fixture_destroy(&fixture);
    CHECK(!state.metadata_error);
    CHECK(state.live_count == 0 && state.live_bytes == 0);
    CHECK(state.allocations == state.deallocations);
    return true;
}

static bool configured_import_failure_atomicity(void)
{
    static const char text[] = "\\document\n\nBefore \\format(font-weight: 700){A.\n\nB.} after."
                               "\n\n\\widget(title: {T}){X}{Y}";
    test_allocator_state state = {0};
    proof_fixture fixture;
    CHECK(fixture_build_with_allocator(&fixture, text, sizeof(text) - 1,
                                       test_allocator_make(&state)));
    const size_t live_count = state.live_count;
    const size_t live_bytes = state.live_bytes;
    bool completed = false;
    size_t failures = 0;
    for (size_t offset = 1; offset < 512; ++offset)
    {
        litryn_authored_result *published = fixture.flat;
        litryn_authored_reuse_measurement measured = {0};
        state.fail_on_attempt = state.attempts + offset;
        const litryn_result status =
            litryn_authored_reuse_initialize(fixture.flat, &published, &measured);
        state.fail_on_attempt = 0;
        if (status != LITRYN_OK)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && published == fixture.flat);
            CHECK(state.live_count == live_count && state.live_bytes == live_bytes);
            CHECK(litryn_authored_result_check(fixture.flat) == LITRYN_OK);
            ++failures;
            CHECK(litryn_authored_reuse_initialize(fixture.flat, &published, &measured) ==
                  LITRYN_OK);
        }
        else
        {
            completed = true;
        }
        CHECK(published != fixture.flat && measured.semantic_pages_imported != 0);
        CHECK(equal_to_oracle(published, fixture.flat));
        litryn_authored_configuration_info configuration;
        CHECK(litryn_authored_result_configuration(
                  published, litryn_authored_result_root(published), &configuration) == LITRYN_OK);
        CHECK(configuration.declaration_count == 1 && configuration.structurally_valid);
        litryn_authored_result_destroy(published);
        CHECK(state.live_count == live_count && state.live_bytes == live_bytes &&
              !state.metadata_error);
        if (completed)
        {
            break;
        }
    }
    CHECK(completed && failures > 20);
    fixture_destroy(&fixture);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

/* The Content node of a construct's text. */
static bool text_of(const litryn_authored_result *result, litryn_authored_handle construct,
                    litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, construct, &info) == LITRYN_OK);
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        CHECK(litryn_authored_result_entry(result, construct, i, &entry) == LITRYN_OK);
        *out = entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ? entry.target : *out;
    }
    CHECK(litryn_authored_handle_is_valid(*out));
    return true;
}

/* The paragraphs of a text longer than an item may hold each have an origin group of their own,
 * based at their own start, so a paragraph's origins do not depend on where earlier paragraphs of
 * the text end. Origins still expand to the full lowering's (the oracle), also after a placement
 * rebase. */
static bool body_groups(void)
{
    enum
    {
        PARAGRAPHS = 70
    };

    char text[PARAGRAPHS * 32 + 64];
    size_t length = (size_t)snprintf(text, sizeof(text), "\\story(s,through:[]){");
    for (size_t i = 0; i < PARAGRAPHS; ++i)
    {
        length += (size_t)snprintf(text + length, sizeof(text) - length, "%sParagraph %zu.",
                                   i ? "\n\n" : "", i);
    }
    length += (size_t)snprintf(text + length, sizeof(text) - length, "}");
    proof_fixture fixture;
    litryn_authored_result *old = NULL;
    CHECK(fixture_build(&fixture, text, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &old, NULL) == LITRYN_OK);
    CHECK(equal_to_oracle(old, fixture.flat));
    litryn_authored_handle story;
    litryn_authored_handle body;
    litryn_authored_node_info body_info;
    CHECK(body_child(old, 0, &story));
    CHECK(text_of(old, story, &body));
    CHECK(litryn_authored_result_node(old, body, &body_info) == LITRYN_OK &&
          body_info.child_count == PARAGRAPHS);
    test_reuse_origin_probe story_probe;
    CHECK(test_reuse_probe_origin(old, story, 0, &story_probe) == LITRYN_OK);
    litryn_u32 previous = story_probe.group;
    for (size_t k = 0; k < body_info.child_count; ++k)
    {
        litryn_authored_handle paragraph;
        litryn_authored_origin whole;
        test_reuse_origin_probe probe;
        CHECK(litryn_authored_result_child(old, body, k, &paragraph) == LITRYN_OK);
        CHECK(litryn_authored_result_origin(old, paragraph, 0, &whole) == LITRYN_OK);
        CHECK(test_reuse_probe_origin(old, paragraph, 0, &probe) == LITRYN_OK);
        CHECK(probe.group != story_probe.group && probe.group != previous &&
              probe.current_group_base == whole.start);
        previous = probe.group;
    }
    litryn_authored_result *rekeyed = NULL;
    CHECK(test_reuse_rekey(old, 7, &rekeyed) == LITRYN_OK);
    CHECK(litryn_authored_result_check(rekeyed) == LITRYN_OK &&
          equal_to_oracle(rekeyed, fixture.flat));
    litryn_authored_result_destroy(rekeyed);
    litryn_authored_result_destroy(old);
    fixture_destroy(&fixture);
    return true;
}

/* Every child of a node, read in either direction by one reader and by index, is one node over
 * the bytes its whole origins give; how many start before a byte is what a walk of them counts. */
static bool children_match_walk(const litryn_authored_result *result, litryn_authored_handle owner,
                                size_t source_length)
{
    enum
    {
        MOST = 256
    };

    size_t starts[MOST];
    litryn_authored_node_info info;
    litryn_authored_child_reader reader = {0};
    litryn_authored_handle child;
    litryn_authored_child_span span = {0};
    CHECK(litryn_authored_result_node(result, owner, &info) == LITRYN_OK &&
          info.child_count <= MOST);
    for (size_t k = 0; k < info.child_count; ++k)
    {
        const size_t before = span.end;
        litryn_authored_origin whole;
        CHECK(litryn_authored_result_child(result, owner, k, &child) == LITRYN_OK);
        CHECK(whole_origin_envelope(result, child, &whole));
        CHECK(litryn_authored_reuse_child_span(result, owner, k, &span) == LITRYN_OK);
        CHECK(litryn_authored_handle_equal(span.child, child) && span.start == whole.start &&
              span.end == whole.start + whole.length && span.start >= before && !span.issues);
        starts[k] = span.start;
    }
    for (size_t pass = 0; pass < 2; ++pass)
    {
        for (size_t i = 0; i < info.child_count; ++i)
        {
            const size_t j = pass ? info.child_count - 1 - i : i;
            litryn_authored_handle read;
            CHECK(litryn_authored_result_child(result, owner, j, &child) == LITRYN_OK);
            CHECK(litryn_authored_read_child(result, owner, j, &reader, &read) == LITRYN_OK);
            CHECK(litryn_authored_handle_equal(read, child));
        }
        CHECK(litryn_authored_read_child(result, owner, SIZE_MAX, &reader, &child) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_read_child(result, owner, info.child_count, &reader, &child) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_authored_reuse_child_span(result, owner, info.child_count, &span) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    size_t expected = 0;
    for (size_t at = 0; at <= source_length; ++at)
    {
        size_t before = SIZE_MAX;
        while (expected < info.child_count && starts[expected] < at)
        {
            ++expected;
        }
        CHECK(litryn_authored_reuse_children_before(result, owner, at, &before) == LITRYN_OK);
        CHECK(before == expected);
    }
    return true;
}

/* What the planner asks of a result is what a walk of all its nodes finds, whether a body is a
 * sequence or its node's own children: the children of every Content node, and for each change
 * the Content nodes that hold it between their delimiters. */
static bool planner_queries_match_walk(size_t paragraphs)
{
    enum
    {
        MOST = 150,
        CONTENTS = 64
    };

    static const char *const gaps[] = {"\n\n", "\n\n\n", "\n \n"};
    static const char nested[] = "\\block(style:quote){In \\format{a block}.\n\n"
                                 "\\list{\\item{one}\n\\item{two\n\nmore "
                                 "\\list{\\item{deep}}}\n}\n}";
    static const size_t lengths[] = {0, 1, 2, 5, 40};
    char text[MOST * 32 + 256];
    size_t length = (size_t)snprintf(text, sizeof(text), "Before.\n\n\\story(s,through:[]){");
    CHECK(paragraphs <= MOST);
    for (size_t i = 0; i < paragraphs; ++i)
    {
        const char *gap = i == 0 ? "" : gaps[i % 3];
        length += i == paragraphs / 2
                      ? (size_t)snprintf(text + length, sizeof(text) - length, "%s%s", gap, nested)
                      : (size_t)snprintf(text + length, sizeof(text) - length, "%sP%zu%s", gap, i,
                                         i % 7 ? "" : " \\format[[longer]]");
    }
    length += (size_t)snprintf(text + length, sizeof(text) - length, "}\n\nAfter.\n");
    proof_fixture fixture;
    litryn_authored_result *result = NULL;
    CHECK(length < sizeof(text) && fixture_build(&fixture, text, length));
    CHECK(litryn_authored_reuse_initialize(fixture.flat, &result, NULL) == LITRYN_OK);
    CHECK(equal_to_oracle(result, fixture.flat));

    /* Each Content node by the bytes between its delimiters, in their order. */
    litryn_authored_body bodies[CONTENTS];
    size_t count = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &h);)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(result, h, &info) == LITRYN_OK);
        if (info.kind != LITRYN_AUTHORED_CONTENT)
        {
            continue;
        }
        litryn_authored_body body = {.content = h, .start = 0, .end = length};
        for (size_t i = 0; i < info.origin_count; ++i)
        {
            litryn_authored_origin origin;
            CHECK(litryn_authored_result_origin(result, h, i, &origin) == LITRYN_OK);
            if (origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
            {
                body.start = origin.start;
                body.end = origin.start + origin.length;
            }
        }
        CHECK(count < CONTENTS);
        size_t at = count++;
        for (; at != 0 && bodies[at - 1].start > body.start; --at)
        {
            bodies[at] = bodies[at - 1];
        }
        bodies[at] = body;
        CHECK(children_match_walk(result, h, length));
    }
    CHECK(count > 8); /* The document's, the story's, the block's, two lists', their items'. */
    litryn_vector path;
    CHECK(litryn_vector_init(&path, litryn_allocator_system(), sizeof(litryn_authored_body),
                             alignof(litryn_authored_body)) == LITRYN_OK);
    for (size_t start = 0; start <= length; ++start)
    {
        for (size_t l = 0; l < sizeof(lengths) / sizeof(*lengths); ++l)
        {
            if (lengths[l] > length - start)
            {
                continue;
            }
            size_t found = 0;
            path.length = 0;
            CHECK(litryn_authored_reuse_content_path(result, start, lengths[l], &path) ==
                  LITRYN_OK);
            for (size_t k = 0; k < count; ++k)
            {
                if (bodies[k].start <= start && start + lengths[l] <= bodies[k].end)
                {
                    CHECK(found < path.length);
                    CHECK(litryn_authored_handle_equal(
                        ((const litryn_authored_body *)path.data)[found].content,
                        bodies[k].content));
                    ++found;
                }
            }
            CHECK(found == path.length);
        }
    }
    litryn_vector_destroy(&path);
    litryn_authored_result_destroy(result);
    fixture_destroy(&fixture);
    return true;
}

static bool all_reuse_tests(void)
{
    CHECK(body_groups());
    CHECK(planner_queries_match_walk(5));
    CHECK(planner_queries_match_walk(150));
    CHECK(multi_page_boundary_cases());
    CHECK(multi_page_replacement_and_shift());
    CHECK(cardinality_and_order_key_cases());
    CHECK(repeated_equal_cardinality_keys());
    CHECK(large_deletion_compacts());
    CHECK(sustained_growth_shrink_history());
    CHECK(repeated_front_insert_remove());
    CHECK(edits_leave_holes_and_move_no_handle());
    CHECK(compaction_failure_atomicity());
    CHECK(multi_page_failure_atomicity());
    CHECK(placement_rebase_failure_atomicity());
    CHECK(structural_replacement_and_old_new_views());
    CHECK(replacement_keeps_the_handles_before_it());
    CHECK(syntax_displacement_and_missing_origins());
    CHECK(large_ordered_content_and_rebase());
    CHECK(invalid_inputs_and_summary_detection());
    CHECK(repeated_history_and_plain_text());
    CHECK(initialization_validation_failure_propagation());
    CHECK(configured_import_failure_atomicity());
    CHECK(allocation_and_retain_failures());
    return true;
}

int main(void)
{
    return all_reuse_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
}
