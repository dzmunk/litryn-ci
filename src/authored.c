#include "authored_internal.h"
#include "authored_origin.h"
#include "authored_reads.h"
#include "authored_table_access.h"

#include "space_kind.h"
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static litryn_result
authored_result_check_measured(const litryn_authored_result *result,
                               litryn_authored_builder_measurement *measurement);

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (left > SIZE_MAX - right)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static bool multiply_size(size_t left, size_t right, size_t *out)
{
    if (left != 0 && right > SIZE_MAX / left)
    {
        return false;
    }
    *out = left * right;
    return true;
}

static void measurement_add(size_t *counter, size_t amount)
{
    if (*counter > SIZE_MAX - amount)
    {
        *counter = SIZE_MAX;
    }
    else
    {
        *counter += amount;
    }
}

litryn_authored_payload_family litryn_authored_payload_family_for_kind(litryn_authored_kind kind)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_DOCUMENT:
            return LITRYN_AUTHORED_PAYLOAD_DOCUMENT;
        case LITRYN_AUTHORED_TEXT:
            return LITRYN_AUTHORED_PAYLOAD_TEXT;
        case LITRYN_AUTHORED_STRING_LITERAL:
            return LITRYN_AUTHORED_PAYLOAD_STRING;

        case LITRYN_AUTHORED_LUA:
            return LITRYN_AUTHORED_PAYLOAD_LUA;
        case LITRYN_AUTHORED_CONSTRUCT_INVOCATION:

            return LITRYN_AUTHORED_PAYLOAD_CONSTRUCT;
        case LITRYN_AUTHORED_BINDING:
            return LITRYN_AUTHORED_PAYLOAD_BINDING;
        case LITRYN_AUTHORED_NUMBER_LITERAL:
            return LITRYN_AUTHORED_PAYLOAD_NUMBER;

        case LITRYN_AUTHORED_BOOLEAN_LITERAL:
        case LITRYN_AUTHORED_SENTINEL_LITERAL:
            return LITRYN_AUTHORED_PAYLOAD_SCALAR;
        case LITRYN_AUTHORED_SYMBOL:
            return LITRYN_AUTHORED_PAYLOAD_NAMED;
        case LITRYN_AUTHORED_UNARY:
        case LITRYN_AUTHORED_BINARY:
            return LITRYN_AUTHORED_PAYLOAD_EXPRESSION;
        case LITRYN_AUTHORED_MISSING:
            return LITRYN_AUTHORED_PAYLOAD_MISSING;
        case LITRYN_AUTHORED_INVALID_CONTENT:
        case LITRYN_AUTHORED_INVALID_VALUE:
        case LITRYN_AUTHORED_INVALID_EXPRESSION:
        case LITRYN_AUTHORED_INVALID_ARGUMENT:
        case LITRYN_AUTHORED_INVALID_FIELD:
            return LITRYN_AUTHORED_PAYLOAD_INVALID;
        case LITRYN_AUTHORED_CONTENT:
        case LITRYN_AUTHORED_PARAGRAPH:
        case LITRYN_AUTHORED_PARAGRAPH_SEPARATOR:

        case LITRYN_AUTHORED_EMPHASIS:
        case LITRYN_AUTHORED_STRONG:
        case LITRYN_AUTHORED_STRIKE:
        case LITRYN_AUTHORED_UNDERLINE:
        case LITRYN_AUTHORED_SUPERSCRIPT:
        case LITRYN_AUTHORED_SUBSCRIPT:
        case LITRYN_AUTHORED_MATH:
        case LITRYN_AUTHORED_POSITIONAL_ARGUMENT:
        case LITRYN_AUTHORED_CONTENT_VALUE:
        case LITRYN_AUTHORED_SEQUENCE:
        case LITRYN_AUTHORED_RECORD:
            return LITRYN_AUTHORED_PAYLOAD_NONE;
    }
    return (litryn_authored_payload_family)UINT32_MAX;
}

static bool range_is_valid(litryn_authored_range range, size_t count)
{
    return range.start <= count && range.count <= count - range.start;
}

static bool handle_is_in(const litryn_authored_table *nodes, litryn_authored_handle handle)
{
    return handle.index != LITRYN_AUTHORED_INDEX_NONE && (size_t)handle.index < nodes->count;
}

static bool result_handle_is_in(const litryn_authored_result *result, litryn_authored_handle handle)
{
    return result != NULL && handle.index != LITRYN_AUTHORED_INDEX_NONE &&
           (size_t)handle.index < result->nodes.count;
}

litryn_authored_handle litryn_authored_handle_null(void)
{
    return (litryn_authored_handle){LITRYN_AUTHORED_INDEX_NONE};
}

bool litryn_authored_handle_is_valid(litryn_authored_handle handle)
{
    return handle.index != LITRYN_AUTHORED_INDEX_NONE;
}

bool litryn_authored_handle_equal(litryn_authored_handle left, litryn_authored_handle right)
{
    return left.index == right.index;
}

/* The builder appends into the result's own tables, which finish hands over: records are never
 * copied, and a table holds at most one block's slack. */
#define INIT_BUILDER_TABLE(field, type) \
    do \
    { \
        result = \
            litryn_authored_table_init(&builder->field, allocator, sizeof(type), alignof(type)); \
        if (result != LITRYN_OK) \
        { \
            litryn_authored_builder_destroy(builder); \
            return result; \
        } \
    } while (0)

litryn_result litryn_authored_builder_init(litryn_authored_builder *builder,
                                           litryn_allocator allocator)
{
    litryn_result result;
    if (builder == NULL || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *builder = (litryn_authored_builder){0};
    builder->allocator = allocator;
    builder->status = LITRYN_OK;
    builder->root = litryn_authored_handle_null();
    INIT_BUILDER_TABLE(sources, litryn_authored_source_entry);
    INIT_BUILDER_TABLE(origin_groups, litryn_authored_origin_group_record);
    INIT_BUILDER_TABLE(origin_records, litryn_authored_origin_record);
    INIT_BUILDER_TABLE(origin_refs, litryn_u32);
    INIT_BUILDER_TABLE(children, litryn_authored_handle);
    INIT_BUILDER_TABLE(entries, litryn_authored_entry);
    INIT_BUILDER_TABLE(references, litryn_authored_reference);
    INIT_BUILDER_TABLE(issues, litryn_authored_issue_record);
    INIT_BUILDER_TABLE(names, litryn_authored_name_record);
    INIT_BUILDER_TABLE(name_segments, litryn_authored_name_segment_record);
    INIT_BUILDER_TABLE(text_fragments, litryn_authored_fragment_record);
    INIT_BUILDER_TABLE(string_fragments, litryn_authored_fragment_record);
    INIT_BUILDER_TABLE(nodes, litryn_authored_node_record);
    INIT_BUILDER_TABLE(documents, litryn_authored_document_payload);
    INIT_BUILDER_TABLE(texts, litryn_authored_fragment_payload);
    INIT_BUILDER_TABLE(strings, litryn_authored_fragment_payload);
    INIT_BUILDER_TABLE(lua_payloads, litryn_authored_lua_payload);
    INIT_BUILDER_TABLE(constructs, litryn_authored_construct_payload);
    INIT_BUILDER_TABLE(bindings, litryn_authored_binding_payload);
    INIT_BUILDER_TABLE(numbers, litryn_authored_number_payload);
    INIT_BUILDER_TABLE(scalars, litryn_authored_scalar_payload);
    INIT_BUILDER_TABLE(named, litryn_authored_named_payload);
    INIT_BUILDER_TABLE(expressions, litryn_authored_expression_payload);
    INIT_BUILDER_TABLE(missings, litryn_authored_missing_payload);
    INIT_BUILDER_TABLE(invalids, litryn_authored_invalid_payload);
    return LITRYN_OK;
}

#undef INIT_BUILDER_TABLE

#define DESTROY_BUILDER_TABLE(field) litryn_authored_table_destroy(&builder->field)

void litryn_authored_builder_destroy(litryn_authored_builder *builder)
{
    if (builder == NULL)
    {
        return;
    }
    DESTROY_BUILDER_TABLE(sources);
    DESTROY_BUILDER_TABLE(origin_groups);
    DESTROY_BUILDER_TABLE(origin_records);
    DESTROY_BUILDER_TABLE(origin_refs);
    DESTROY_BUILDER_TABLE(children);
    DESTROY_BUILDER_TABLE(entries);
    DESTROY_BUILDER_TABLE(references);
    DESTROY_BUILDER_TABLE(issues);
    DESTROY_BUILDER_TABLE(names);
    DESTROY_BUILDER_TABLE(name_segments);
    DESTROY_BUILDER_TABLE(text_fragments);
    DESTROY_BUILDER_TABLE(string_fragments);
    DESTROY_BUILDER_TABLE(nodes);
    DESTROY_BUILDER_TABLE(documents);
    DESTROY_BUILDER_TABLE(texts);
    DESTROY_BUILDER_TABLE(strings);
    DESTROY_BUILDER_TABLE(lua_payloads);
    DESTROY_BUILDER_TABLE(constructs);
    DESTROY_BUILDER_TABLE(bindings);
    DESTROY_BUILDER_TABLE(numbers);
    DESTROY_BUILDER_TABLE(scalars);
    DESTROY_BUILDER_TABLE(named);
    DESTROY_BUILDER_TABLE(expressions);
    DESTROY_BUILDER_TABLE(missings);
    DESTROY_BUILDER_TABLE(invalids);
    *builder = (litryn_authored_builder){0};
}

#undef DESTROY_BUILDER_TABLE

static litryn_result builder_fail(litryn_authored_builder *builder, litryn_result result)
{
    if (builder != NULL && builder->status == LITRYN_OK)
    {
        builder->status = result;
    }
    return result;
}

static litryn_result append_checked_u32(litryn_authored_builder *builder,
                                        litryn_authored_table *table, const void *entry,
                                        litryn_u32 *out_index)
{
    litryn_result result;
    if (table->count >= LITRYN_AUTHORED_INDEX_NONE)
    {
        return builder_fail(builder, LITRYN_ERROR_LIMIT);
    }
    result = litryn_authored_table_append(table, entry);
    if (result != LITRYN_OK)
    {
        return builder_fail(builder, result);
    }
    *out_index = (litryn_u32)(table->count - 1);
    return LITRYN_OK;
}

/* Appends `count` records in order; a failure leaves the builder failed, so a partial run is
 * never read. */
static litryn_result table_append_all(litryn_authored_table *table, const void *entries,
                                      size_t count)
{
    litryn_result result = LITRYN_OK;
    for (size_t index = 0; result == LITRYN_OK && index < count; ++index)
    {
        result = litryn_authored_table_append(table, (const unsigned char *)entries +
                                                         index * table->entry_size);
    }
    return result;
}

litryn_result litryn_authored_builder_add_source(litryn_authored_builder *builder,
                                                 litryn_authored_source_entry entry,
                                                 litryn_u32 *out_index)
{
    size_t index;
    if (builder == NULL || out_index == NULL || builder->status != LITRYN_OK ||
        !litryn_source_id_is_valid(entry.id) || entry.revision == 0)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    for (index = 0; index < builder->sources.count; ++index)
    {
        const litryn_authored_source_entry *existing =
            (const litryn_authored_source_entry *)litryn_authored_table_lookup(&builder->sources,
                                                                               index);
        if (litryn_source_id_equal(existing->id, entry.id))
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    return append_checked_u32(builder, &builder->sources, &entry, out_index);
}

litryn_result litryn_authored_builder_add_origin_group(litryn_authored_builder *builder,
                                                       litryn_u32 source_entry, size_t base,
                                                       size_t length, litryn_u32 *out_group)
{
    const litryn_authored_source_entry *source;
    litryn_authored_origin_group_record group;
    if (builder == NULL || out_group == NULL || builder->status != LITRYN_OK ||
        (size_t)source_entry >= builder->sources.count)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    source = (const litryn_authored_source_entry *)litryn_authored_table_lookup(&builder->sources,
                                                                                source_entry);
    if (base > source->length || length > source->length - base)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    group.source_entry = source_entry;
    group.base = base;
    group.length = length;
    return append_checked_u32(builder, &builder->origin_groups, &group, out_group);
}

litryn_result litryn_authored_builder_add_origin(litryn_authored_builder *builder, litryn_u32 group,
                                                 size_t relative_start, size_t length,
                                                 litryn_authored_origin_role role,
                                                 litryn_u32 occurrence, litryn_u32 *out_origin)
{
    const litryn_authored_origin_group_record *group_record;
    litryn_authored_origin_record origin;
    if (builder == NULL || out_origin == NULL || builder->status != LITRYN_OK ||
        (size_t)group >= builder->origin_groups.count || role < LITRYN_AUTHORED_ORIGIN_WHOLE ||
        role > LITRYN_AUTHORED_ORIGIN_INSERTION_POINT)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    group_record = (const litryn_authored_origin_group_record *)litryn_authored_table_lookup(
        &builder->origin_groups, group);
    if (relative_start > group_record->length || length > group_record->length - relative_start)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    origin.group = group;
    origin.relative_start = relative_start;
    origin.length = length;
    origin.role = role;
    origin.occurrence = occurrence;
    return append_checked_u32(builder, &builder->origin_records, &origin, out_origin);
}

litryn_result litryn_authored_builder_add_name(litryn_authored_builder *builder,
                                               const litryn_u32 *segment_origins,
                                               size_t segment_count, litryn_authored_name *out_name)
{
    litryn_authored_name_record name;
    size_t index;
    litryn_u32 name_index;
    if (builder == NULL || out_name == NULL || builder->status != LITRYN_OK || segment_count == 0 ||
        segment_origins == NULL)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if (segment_count > SIZE_MAX - builder->name_segments.count)
    {
        return builder_fail(builder, LITRYN_ERROR_OVERFLOW);
    }
    for (index = 0; index < segment_count; ++index)
    {
        litryn_authored_name_segment_record segment;
        litryn_result result;
        if ((size_t)segment_origins[index] >= builder->origin_records.count)
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        segment.origin = segment_origins[index];
        result = litryn_authored_table_append(&builder->name_segments, &segment);
        if (result != LITRYN_OK)
        {
            return builder_fail(builder, result);
        }
    }
    name.segments.start = builder->name_segments.count - segment_count;
    name.segments.count = segment_count;
    if (append_checked_u32(builder, &builder->names, &name, &name_index) != LITRYN_OK)
    {
        return builder->status;
    }
    out_name->index = name_index;
    return LITRYN_OK;
}

static litryn_authored_table *builder_payload_table(litryn_authored_builder *builder,
                                                    litryn_authored_payload_family family)
{
    switch (family)
    {
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
            return &builder->documents;
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
            return &builder->texts;
        case LITRYN_AUTHORED_PAYLOAD_STRING:
            return &builder->strings;
        case LITRYN_AUTHORED_PAYLOAD_LUA:
            return &builder->lua_payloads;
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
            return &builder->constructs;
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
            return &builder->bindings;
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
            return &builder->numbers;
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
            return &builder->scalars;
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
            return &builder->named;
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
            return &builder->expressions;
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
            return &builder->missings;
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
            return &builder->invalids;
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            break;
    }
    return NULL;
}

static const litryn_authored_node_record *builder_node(const litryn_authored_builder *builder,
                                                       litryn_authored_handle handle)
{
    if (!handle_is_in(&builder->nodes, handle))
    {
        return NULL;
    }
    return (const litryn_authored_node_record *)litryn_authored_table_lookup(&builder->nodes,
                                                                             handle.index);
}

static bool name_is_valid(const litryn_authored_builder *builder, litryn_u32 name)
{
    return name == LITRYN_AUTHORED_INDEX_NONE || (size_t)name < builder->names.count;
}

static litryn_result validate_links(litryn_authored_builder *builder,
                                    const litryn_authored_builder_links *links,
                                    litryn_u32 *out_flags)
{
    size_t index;
    litryn_u32 flags;
    if (links == NULL || out_flags == NULL ||
        (links->child_count != 0 && links->children == NULL) ||
        (links->entry_count != 0 && links->entries == NULL) ||
        (links->reference_count != 0 && links->references == NULL) ||
        (links->origin_count != 0 && links->origins == NULL) ||
        (links->issue_count != 0 && links->issues == NULL))
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if ((links->flags & ~(LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE)) != 0)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    flags = links->flags;
    for (index = 0; index < links->child_count; ++index)
    {
        const litryn_authored_node_record *child = builder_node(builder, links->children[index]);
        if (child == NULL)
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        flags |= litryn_authored_flags_above(child->flags, false);
    }
    for (index = 0; index < links->entry_count; ++index)
    {
        const litryn_authored_entry *entry = &links->entries[index];
        if (entry->kind < LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            entry->kind > LITRYN_AUTHORED_ENTRY_RECOVERY)
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        const litryn_authored_node_record *child = builder_node(builder, entry->target);
        if (child == NULL || (entry->kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
                              child->kind != LITRYN_AUTHORED_CONTENT))
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        flags |= litryn_authored_flags_above(child->flags, true);
    }
    for (index = 0; index < links->reference_count; ++index)
    {
        if (links->references[index].kind < LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT ||
            links->references[index].kind > LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION ||
            builder_node(builder, links->references[index].target) == NULL)
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    for (index = 0; index < links->origin_count; ++index)
    {
        if ((size_t)links->origins[index] >= builder->origin_records.count)
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    for (index = 0; index < links->issue_count; ++index)
    {
        if (links->issues[index].domain < LITRYN_AUTHORED_ISSUE_SYNTAX ||
            links->issues[index].domain > LITRYN_AUTHORED_ISSUE_SEMANTIC_VALIDATION ||
            (links->issues[index].origin != LITRYN_AUTHORED_INDEX_NONE &&
             (size_t)links->issues[index].origin >= builder->origin_records.count))
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    if (links->issue_count != 0)
    {
        flags |= LITRYN_AUTHORED_NODE_HAS_ISSUES;
    }
    else
    {
        flags &= ~LITRYN_AUTHORED_NODE_HAS_ISSUES;
    }
    *out_flags = flags;
    return LITRYN_OK;
}

static litryn_result append_links(litryn_authored_builder *builder,
                                  const litryn_authored_builder_links *links,
                                  litryn_authored_node_record *node)
{
    size_t index;
    litryn_result result;
    node->children = (litryn_authored_range){
        .start = builder->children.count,
        .count = links->child_count,
    };
    node->entries = (litryn_authored_range){
        .start = builder->entries.count,
        .count = links->entry_count,
    };
    node->references = (litryn_authored_range){
        .start = builder->references.count,
        .count = links->reference_count,
    };
    node->origins = (litryn_authored_range){
        .start = builder->origin_refs.count,
        .count = links->origin_count,
    };
    node->issues = (litryn_authored_range){
        .start = builder->issues.count,
        .count = links->issue_count,
    };
    result = table_append_all(&builder->children, links->children, links->child_count);
    if (result == LITRYN_OK)
    {
        result = table_append_all(&builder->entries, links->entries, links->entry_count);
    }
    if (result == LITRYN_OK)
    {
        result = table_append_all(&builder->references, links->references, links->reference_count);
    }
    if (result == LITRYN_OK)
    {
        result = table_append_all(&builder->origin_refs, links->origins, links->origin_count);
    }
    for (index = 0; result == LITRYN_OK && index < links->issue_count; ++index)
    {
        litryn_authored_issue_record issue = {
            .domain = links->issues[index].domain,
            .code = links->issues[index].code,
            .origin = links->issues[index].origin,
        };
        result = litryn_authored_table_append(&builder->issues, &issue);
    }
    return result == LITRYN_OK ? LITRYN_OK : builder_fail(builder, result);
}

static litryn_result add_node(litryn_authored_builder *builder, litryn_authored_kind kind,
                              litryn_authored_payload_family family, const void *payload,
                              const litryn_authored_builder_links *links,
                              litryn_authored_handle *out_node)
{
    litryn_authored_node_record node;
    litryn_authored_table *payloads;
    litryn_u32 flags;
    litryn_u32 node_index;
    litryn_result result;
    if (builder == NULL || out_node == NULL || links == NULL || builder->status != LITRYN_OK ||
        litryn_authored_payload_family_for_kind(kind) != family ||
        (family != LITRYN_AUTHORED_PAYLOAD_NONE && payload == NULL))
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if (builder->nodes.count >= LITRYN_AUTHORED_INDEX_NONE)
    {
        return builder_fail(builder, LITRYN_ERROR_LIMIT);
    }
    result = validate_links(builder, links, &flags);
    if (result != LITRYN_OK)
    {
        return result;
    }
    node = (litryn_authored_node_record){0};
    node.kind = kind;
    node.flags = flags;
    node.payload_family = family;
    node.payload_index = LITRYN_AUTHORED_INDEX_NONE;
    result = append_links(builder, links, &node);
    if (result != LITRYN_OK)
    {
        return result;
    }
    payloads = builder_payload_table(builder, family);
    if (payloads != NULL)
    {
        if (payloads->count >= LITRYN_AUTHORED_INDEX_NONE)
        {
            return builder_fail(builder, LITRYN_ERROR_LIMIT);
        }
        node.payload_index = (litryn_u32)payloads->count;
        result = litryn_authored_table_append(payloads, payload);
        if (result != LITRYN_OK)
        {
            return builder_fail(builder, result);
        }
    }
    result = append_checked_u32(builder, &builder->nodes, &node, &node_index);
    if (result != LITRYN_OK)
    {
        return result;
    }
    out_node->index = node_index;
    return LITRYN_OK;
}

litryn_result litryn_authored_builder_add_plain(litryn_authored_builder *builder,
                                                litryn_authored_kind kind,
                                                const litryn_authored_builder_links *links,
                                                litryn_authored_handle *out_node)
{
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_NONE, NULL, links, out_node);
}

litryn_result litryn_authored_builder_add_document(litryn_authored_builder *builder,
                                                   litryn_authored_document_payload payload,
                                                   const litryn_authored_builder_links *links,
                                                   litryn_authored_handle *out_node)
{
    if (payload.configuration.structurally_valid && payload.configuration.declaration_count != 1)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, LITRYN_AUTHORED_DOCUMENT, LITRYN_AUTHORED_PAYLOAD_DOCUMENT, &payload,
                    links, out_node);
}

static bool fragment_kind_valid(litryn_u32 kind, bool string_fragment)
{
    return string_fragment ? kind <= (litryn_u32)LITRYN_AUTHORED_STRING_INVALID
                           : kind <= (litryn_u32)LITRYN_AUTHORED_TEXT_VERBATIM;
}

static bool fragment_value_valid(const litryn_authored_fragment_record *fragment,
                                 bool string_fragment)
{
    if (!string_fragment && fragment->kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
    {
        return fragment->value == '\n' && fragment->secondary_origin == LITRYN_AUTHORED_INDEX_NONE;
    }
    if (!string_fragment && fragment->kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE)
    {
        /* ' ', or a `\\space(kind)` scalar. */
        return litryn_space_scalar_valid(fragment->value) &&
               fragment->secondary_origin == LITRYN_AUTHORED_INDEX_NONE;
    }
    return string_fragment || fragment->kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
           (fragment->value == ' ' && fragment->secondary_origin == LITRYN_AUTHORED_INDEX_NONE);
}

static litryn_result add_fragment_node(litryn_authored_builder *builder, litryn_authored_kind kind,
                                       litryn_authored_table *fragment_table,
                                       const litryn_authored_fragment_record *fragments,
                                       size_t fragment_count,
                                       const litryn_authored_builder_links *links,
                                       litryn_authored_handle *out_node)
{
    litryn_authored_fragment_payload payload;
    size_t index;
    litryn_result result;
    bool string_fragment = kind == LITRYN_AUTHORED_STRING_LITERAL;
    if (builder == NULL || (fragment_count != 0 && fragments == NULL) ||
        builder->status != LITRYN_OK)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    for (index = 0; index < fragment_count; ++index)
    {
        if (!fragment_kind_valid(fragments[index].kind, string_fragment) ||
            !fragment_value_valid(&fragments[index], string_fragment) ||
            (size_t)fragments[index].primary_origin >= builder->origin_records.count ||
            (fragments[index].secondary_origin != LITRYN_AUTHORED_INDEX_NONE &&
             (size_t)fragments[index].secondary_origin >= builder->origin_records.count))
        {
            return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    payload.fragments.start = fragment_table->count;
    payload.fragments.count = fragment_count;
    result = table_append_all(fragment_table, fragments, fragment_count);
    if (result != LITRYN_OK)
    {
        return builder_fail(builder, result);
    }
    return add_node(builder, kind,
                    string_fragment ? LITRYN_AUTHORED_PAYLOAD_STRING : LITRYN_AUTHORED_PAYLOAD_TEXT,
                    &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_text(litryn_authored_builder *builder,
                                               const litryn_authored_fragment_record *fragments,
                                               size_t fragment_count,
                                               const litryn_authored_builder_links *links,
                                               litryn_authored_handle *out_node)
{
    return add_fragment_node(builder, LITRYN_AUTHORED_TEXT,
                             builder == NULL ? NULL : &builder->text_fragments, fragments,
                             fragment_count, links, out_node);
}

litryn_result litryn_authored_builder_add_string(litryn_authored_builder *builder,
                                                 const litryn_authored_fragment_record *fragments,
                                                 size_t fragment_count,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node)
{
    return add_fragment_node(builder, LITRYN_AUTHORED_STRING_LITERAL,
                             builder == NULL ? NULL : &builder->string_fragments, fragments,
                             fragment_count, links, out_node);
}

litryn_result litryn_authored_builder_add_lua(litryn_authored_builder *builder,
                                              litryn_authored_lua_payload payload,
                                              const litryn_authored_builder_links *links,
                                              litryn_authored_handle *out_node)
{
    return add_node(builder, LITRYN_AUTHORED_LUA, LITRYN_AUTHORED_PAYLOAD_LUA, &payload, links,
                    out_node);
}

litryn_result litryn_authored_builder_add_construct(litryn_authored_builder *builder,
                                                    litryn_authored_kind kind,
                                                    litryn_authored_construct_payload payload,
                                                    const litryn_authored_builder_links *links,
                                                    litryn_authored_handle *out_node)
{
    if (builder == NULL || !name_is_valid(builder, payload.name) ||
        payload.core_form < LITRYN_AUTHORED_CORE_NONE ||
        payload.core_form > LITRYN_AUTHORED_CORE_LAST)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    bool content_seen = false;
    if (links != NULL && links->entries != NULL)
    {
        for (size_t i = 0; i < links->entry_count; ++i)
        {
            const litryn_authored_entry entry = links->entries[i];
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                if (kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                {
                    return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
                }
                content_seen = true;
            }
            else if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && content_seen)
            {
                return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
            }
        }
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_CONSTRUCT, &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_binding(litryn_authored_builder *builder,
                                                  litryn_authored_kind kind,
                                                  litryn_authored_binding_payload payload,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node)
{
    if (builder == NULL || !name_is_valid(builder, payload.name))
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_BINDING, &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_number(litryn_authored_builder *builder,
                                                 litryn_authored_number_payload payload,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node)
{
    if (payload.category < LITRYN_AUTHORED_NUMBER_INTEGER ||
        payload.category > LITRYN_AUTHORED_NUMBER_PERCENTAGE ||
        (payload.spelling_flags &
         ~(LITRYN_AUTHORED_NUMBER_HAS_SIGN | LITRYN_AUTHORED_NUMBER_HAS_FRACTION |
           LITRYN_AUTHORED_NUMBER_HAS_UNIT | LITRYN_AUTHORED_NUMBER_HAS_PERCENT)) != 0)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, LITRYN_AUTHORED_NUMBER_LITERAL, LITRYN_AUTHORED_PAYLOAD_NUMBER,
                    &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_scalar(litryn_authored_builder *builder,
                                                 litryn_authored_kind kind, litryn_u32 value,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node)
{
    litryn_authored_scalar_payload payload = {value};
    if ((kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && value > 1) ||
        (kind == LITRYN_AUTHORED_SENTINEL_LITERAL &&
         value > (litryn_u32)LITRYN_AUTHORED_SENTINEL_NONE))
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_SCALAR, &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_named(litryn_authored_builder *builder,
                                                litryn_authored_kind kind,
                                                litryn_authored_name name,
                                                const litryn_authored_builder_links *links,
                                                litryn_authored_handle *out_node)
{
    litryn_authored_named_payload payload = {name.index};
    if (builder == NULL || !name_is_valid(builder, name.index) ||
        name.index == LITRYN_AUTHORED_INDEX_NONE)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                               : builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_NAMED, &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_expression(litryn_authored_builder *builder,
                                                     litryn_authored_kind kind,
                                                     litryn_authored_operator operator_kind,
                                                     const litryn_authored_builder_links *links,
                                                     litryn_authored_handle *out_node)
{
    litryn_authored_expression_payload payload = {operator_kind};
    if (operator_kind <= LITRYN_AUTHORED_OPERATOR_NONE ||
        operator_kind > LITRYN_AUTHORED_OPERATOR_DIVIDE)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_EXPRESSION, &payload, links, out_node);
}

litryn_result litryn_authored_builder_add_missing(litryn_authored_builder *builder,
                                                  litryn_authored_missing_payload payload,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node)
{
    if (payload.kind < LITRYN_AUTHORED_MISSING_NAME ||
        payload.kind > LITRYN_AUTHORED_MISSING_CONTENT)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, LITRYN_AUTHORED_MISSING, LITRYN_AUTHORED_PAYLOAD_MISSING, &payload,
                    links, out_node);
}

litryn_result litryn_authored_builder_add_invalid(litryn_authored_builder *builder,
                                                  litryn_authored_kind kind,
                                                  litryn_authored_invalid_kind invalid_kind,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node)
{
    litryn_authored_invalid_payload payload = {invalid_kind};
    litryn_authored_invalid_kind expected;
    if (kind < LITRYN_AUTHORED_INVALID_CONTENT || kind > LITRYN_AUTHORED_INVALID_FIELD)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    expected = (litryn_authored_invalid_kind)(kind - LITRYN_AUTHORED_INVALID_CONTENT);
    if (invalid_kind != expected)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return add_node(builder, kind, LITRYN_AUTHORED_PAYLOAD_INVALID, &payload, links, out_node);
}

litryn_result litryn_authored_builder_set_root(litryn_authored_builder *builder,
                                               litryn_authored_handle root)
{
    const litryn_authored_node_record *node;
    if (builder == NULL || builder->status != LITRYN_OK)
    {
        return builder == NULL ? LITRYN_ERROR_INVALID_ARGUMENT : builder->status;
    }
    node = builder_node(builder, root);
    if (node == NULL || node->kind != LITRYN_AUTHORED_DOCUMENT)
    {
        return builder_fail(builder, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    builder->root = root;
    return LITRYN_OK;
}

/* Each table goes to the result as it is, records in place. */
#define MOVE_RESULT_TABLE(field) \
    do \
    { \
        result->field = builder->field; \
        builder->field = (litryn_authored_table){0}; \
    } while (0)

static void result_take_tables(litryn_authored_result *result, litryn_authored_builder *builder)
{
    MOVE_RESULT_TABLE(sources);
    MOVE_RESULT_TABLE(origin_groups);
    MOVE_RESULT_TABLE(origin_records);
    MOVE_RESULT_TABLE(origin_refs);
    MOVE_RESULT_TABLE(children);
    MOVE_RESULT_TABLE(entries);
    MOVE_RESULT_TABLE(references);
    MOVE_RESULT_TABLE(issues);
    MOVE_RESULT_TABLE(names);
    MOVE_RESULT_TABLE(name_segments);
    MOVE_RESULT_TABLE(text_fragments);
    MOVE_RESULT_TABLE(string_fragments);
    MOVE_RESULT_TABLE(nodes);
    MOVE_RESULT_TABLE(documents);
    MOVE_RESULT_TABLE(texts);
    MOVE_RESULT_TABLE(strings);
    MOVE_RESULT_TABLE(lua_payloads);
    MOVE_RESULT_TABLE(constructs);
    MOVE_RESULT_TABLE(bindings);
    MOVE_RESULT_TABLE(numbers);
    MOVE_RESULT_TABLE(scalars);
    MOVE_RESULT_TABLE(named);
    MOVE_RESULT_TABLE(expressions);
    MOVE_RESULT_TABLE(missings);
    MOVE_RESULT_TABLE(invalids);
}

#undef MOVE_RESULT_TABLE

/* Consumes the builder's records, whether or not it succeeds: afterwards only its measurement
 * may be read and litryn_authored_builder_destroy called. */
litryn_result litryn_authored_builder_finish(litryn_authored_builder *builder,
                                             litryn_authored_result **out_result)
{
    litryn_authored_result *result = NULL;
    litryn_result result_code;
    if (builder == NULL || out_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (builder->status != LITRYN_OK)
    {
        return builder->status;
    }
    if (!handle_is_in(&builder->nodes, builder->root) || builder->sources.count == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result_code = litryn_allocate(builder->allocator, sizeof(*result),
                                  alignof(litryn_authored_result), (void **)&result);
    if (result_code != LITRYN_OK)
    {
        return result_code;
    }
    *result = (litryn_authored_result){0};
    result->allocator = builder->allocator;
    result->contract_version = LITRYN_AUTHORED_CONTRACT_VERSION;
    result->root = builder->root;
    result_take_tables(result, builder);
    result_code = authored_result_check_measured(result, &builder->measurement);
    if (result_code != LITRYN_OK)
    {
        litryn_authored_result_destroy(result);
        return result_code;
    }
    *out_result = result;
    return LITRYN_OK;
}

#define DESTROY_RESULT_TABLE(field) litryn_authored_table_destroy(&result->field)

void litryn_authored_result_destroy(litryn_authored_result *result)
{
    litryn_allocator allocator;
    if (result == NULL)
    {
        return;
    }
    if (result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        allocator = result->allocator;
        litryn_authored_reads_destroy(result->reads);
        litryn_authored_reuse_destroy(result->reuse);
        litryn_deallocate(allocator, result, sizeof(*result), alignof(litryn_authored_result));
        return;
    }
    allocator = result->allocator;
    if (result->bound != NULL)
    {
        litryn_deallocate(allocator, (void *)result->bound,
                          result->bound_count * sizeof(*result->bound), alignof(litryn_source *));
    }
    DESTROY_RESULT_TABLE(sources);
    DESTROY_RESULT_TABLE(origin_groups);
    DESTROY_RESULT_TABLE(origin_records);
    DESTROY_RESULT_TABLE(origin_refs);
    DESTROY_RESULT_TABLE(children);
    DESTROY_RESULT_TABLE(entries);
    DESTROY_RESULT_TABLE(references);
    DESTROY_RESULT_TABLE(issues);
    DESTROY_RESULT_TABLE(names);
    DESTROY_RESULT_TABLE(name_segments);
    DESTROY_RESULT_TABLE(text_fragments);
    DESTROY_RESULT_TABLE(string_fragments);
    DESTROY_RESULT_TABLE(nodes);
    DESTROY_RESULT_TABLE(documents);
    DESTROY_RESULT_TABLE(texts);
    DESTROY_RESULT_TABLE(strings);
    DESTROY_RESULT_TABLE(lua_payloads);
    DESTROY_RESULT_TABLE(constructs);
    DESTROY_RESULT_TABLE(bindings);
    DESTROY_RESULT_TABLE(numbers);
    DESTROY_RESULT_TABLE(scalars);
    DESTROY_RESULT_TABLE(named);
    DESTROY_RESULT_TABLE(expressions);
    DESTROY_RESULT_TABLE(missings);
    DESTROY_RESULT_TABLE(invalids);
    litryn_deallocate(allocator, result, sizeof(*result), alignof(litryn_authored_result));
}

#undef DESTROY_RESULT_TABLE

litryn_u32 litryn_authored_result_contract_version(const litryn_authored_result *result)
{
    return result == NULL ? 0 : result->contract_version;
}

size_t litryn_authored_result_source_count(const litryn_authored_result *result)
{
    return result == NULL ? 0
           : result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF
               ? litryn_authored_reuse_source_count(result)
               : result->sources.count;
}

size_t litryn_authored_result_main_entry(const litryn_authored_result *result)
{
    return result == NULL || result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF
               ? 0
               : result->main_entry;
}

size_t litryn_authored_result_file_count(const litryn_authored_result *result)
{
    const size_t sources = litryn_authored_result_source_count(result);
    return sources && result->detached ? sources - 1 : sources;
}

size_t litryn_authored_result_node_count(const litryn_authored_result *result)
{
    return result == NULL ? 0
           : result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF
               ? litryn_authored_reuse_node_count(result)
               : result->nodes.count;
}

size_t litryn_authored_result_issue_total(const litryn_authored_result *result)
{
    if (result != NULL)
    {
        litryn_authored_reads_note_all(result->reads);
    }
    return result == NULL ? 0
           : result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF
               ? litryn_authored_reuse_issue_total(result)
               : result->issues.count;
}

bool litryn_authored_result_next_node(const litryn_authored_result *result,
                                      litryn_authored_handle *handle)
{
    if (result == NULL || handle == NULL)
    {
        return false;
    }
    litryn_authored_reads_note_all(result->reads);
    const size_t count = litryn_authored_result_node_count(result);
    size_t i = handle->index == LITRYN_AUTHORED_INDEX_NONE ? 0 : (size_t)handle->index + 1;
    while (i < count && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF &&
           !litryn_authored_reuse_node_live(result, i))
    {
        ++i;
    }
    if (i >= count)
    {
        return false;
    }
    handle->index = (litryn_u32)i;
    return true;
}

litryn_authored_handle litryn_authored_result_root(const litryn_authored_result *result)
{
    return result == NULL ? litryn_authored_handle_null()
           : result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF
               ? litryn_authored_reuse_root(result)
               : result->root;
}

litryn_result litryn_authored_result_source(const litryn_authored_result *result, size_t index,
                                            litryn_authored_source_entry *out_entry)
{
    const litryn_authored_source_entry *entry;
    if (result == NULL || out_entry == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_source(result, index, out_entry);
    }
    entry =
        (const litryn_authored_source_entry *)litryn_authored_table_lookup(&result->sources, index);
    if (entry == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = *entry;
    return LITRYN_OK;
}

static const litryn_authored_node_record *result_node(const litryn_authored_result *result,
                                                      litryn_authored_handle handle)
{
    if (!result_handle_is_in(result, handle))
    {
        return NULL;
    }
    return (const litryn_authored_node_record *)litryn_authored_table_lookup(&result->nodes,
                                                                             handle.index);
}

litryn_result litryn_authored_result_node(const litryn_authored_result *result,
                                          litryn_authored_handle handle,
                                          litryn_authored_node_info *out_info)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_node(result, handle, out_info);
    }
    const litryn_authored_node_record *node = result_node(result, handle);
    if (node == NULL || out_info == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->kind = node->kind;
    out_info->flags = node->flags;
    out_info->child_count = node->children.count;
    out_info->entry_count = node->entries.count;
    out_info->reference_count = node->references.count;
    out_info->origin_count = node->origins.count;
    out_info->issue_count = node->issues.count;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_child(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_handle *out_child)
{
    return litryn_authored_read_child(result, owner, index, NULL, out_child);
}

litryn_result litryn_authored_read_child(const litryn_authored_result *result,
                                         litryn_authored_handle owner, size_t index,
                                         litryn_authored_child_reader *reader,
                                         litryn_authored_handle *out_child)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_child(result, owner, index, reader, out_child);
    }
    const litryn_authored_node_record *node = result_node(result, owner);
    const litryn_authored_handle *child;
    if (node == NULL || out_child == NULL || index >= node->children.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    child = (const litryn_authored_handle *)litryn_authored_table_lookup(
        &result->children, node->children.start + index);
    if (child == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_child = *child;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_entry(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_entry *out_entry)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_entry(result, owner, index, out_entry);
    }
    const litryn_authored_node_record *node = result_node(result, owner);
    const litryn_authored_entry *entry;
    if (node == NULL || out_entry == NULL || index >= node->entries.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    entry = (const litryn_authored_entry *)litryn_authored_table_lookup(
        &result->entries, node->entries.start + index);
    if (entry == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = *entry;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_reference(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t index,
                                               litryn_authored_reference *out_reference)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_reference(result, owner, index, out_reference);
    }
    const litryn_authored_node_record *node = result_node(result, owner);
    const litryn_authored_reference *reference;
    if (node == NULL || out_reference == NULL || index >= node->references.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reference = (const litryn_authored_reference *)litryn_authored_table_lookup(
        &result->references, node->references.start + index);
    if (reference == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_reference = *reference;
    return LITRYN_OK;
}

static litryn_result expand_origin(const litryn_authored_result *result, litryn_u32 origin_index,
                                   litryn_authored_origin *out_origin)
{
    const litryn_authored_origin_record *origin;
    const litryn_authored_origin_group_record *group;
    size_t start;
    if (result == NULL || out_origin == NULL || origin_index == LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    origin = (const litryn_authored_origin_record *)litryn_authored_table_lookup(
        &result->origin_records, origin_index);
    if (origin == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    group = (const litryn_authored_origin_group_record *)litryn_authored_table_lookup(
        &result->origin_groups, origin->group);
    if (group == NULL || !add_size(group->base, origin->relative_start, &start))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_origin->source_entry = group->source_entry;
    out_origin->start = start;
    out_origin->length = origin->length;
    out_origin->role = origin->role;
    out_origin->occurrence = origin->occurrence;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_origin(const litryn_authored_result *result,
                                            litryn_authored_handle owner, size_t index,
                                            litryn_authored_origin *out_origin)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_origin(result, owner, index, out_origin);
    }
    const litryn_authored_node_record *node = result_node(result, owner);
    const litryn_u32 *origin_ref;
    if (node == NULL || out_origin == NULL || index >= node->origins.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    origin_ref = (const litryn_u32 *)litryn_authored_table_lookup(&result->origin_refs,
                                                                  node->origins.start + index);
    return origin_ref == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                              : expand_origin(result, *origin_ref, out_origin);
}

/* Where `owner` is written: the first of its whole origins, or the last with `lines`, which a
 * construct standing on lines of its own has besides (authored_lower.c). */
static litryn_result node_extent(const litryn_authored_result *result, litryn_authored_handle owner,
                                 bool lines, litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    const bool noting = litryn_authored_reads_pause(result);
    litryn_result status = out_origin == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                                              : litryn_authored_result_node(result, owner, &info);
    litryn_authored_reads_resume(result, noting, owner,
                                 status == LITRYN_OK ? LITRYN_ASKED_NODE : 0);
    bool found = false;
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count && (lines || !found); ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, owner, i, &origin);
        if (status == LITRYN_OK && origin.role == (info.kind == LITRYN_AUTHORED_MISSING
                                                       ? LITRYN_AUTHORED_ORIGIN_INSERTION_POINT
                                                       : LITRYN_AUTHORED_ORIGIN_WHOLE))
        {
            *out_origin = origin;
            found = true;
        }
    }
    return status == LITRYN_OK && !found ? LITRYN_ERROR_INVALID_ARGUMENT : status;
}

litryn_result litryn_authored_result_whole(const litryn_authored_result *result,
                                           litryn_authored_handle owner,
                                           litryn_authored_origin *out_origin)
{
    return node_extent(result, owner, false, out_origin);
}

litryn_result litryn_authored_result_lines(const litryn_authored_result *result,
                                           litryn_authored_handle owner,
                                           litryn_authored_origin *out_origin)
{
    return node_extent(result, owner, true, out_origin);
}

litryn_result litryn_authored_result_issue(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_issue *out_issue)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_issue(result, owner, index, out_issue);
    }
    const litryn_authored_node_record *node = result_node(result, owner);
    const litryn_authored_issue_record *issue;
    if (node == NULL || out_issue == NULL || index >= node->issues.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    issue = (const litryn_authored_issue_record *)litryn_authored_table_lookup(
        &result->issues, node->issues.start + index);
    if (issue == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_issue->domain = issue->domain;
    out_issue->code = issue->code;
    out_issue->has_origin = issue->origin != LITRYN_AUTHORED_INDEX_NONE;
    out_issue->origin = (litryn_authored_origin){0};
    return !out_issue->has_origin ? LITRYN_OK
                                  : expand_origin(result, issue->origin, &out_issue->origin);
}

static litryn_result fragment_payload(const litryn_authored_result *result,
                                      litryn_authored_handle node_handle,
                                      litryn_authored_kind expected_kind,
                                      litryn_authored_range *out_range)
{
    const litryn_authored_node_record *node = result_node(result, node_handle);
    const litryn_authored_fragment_payload *payload;
    const litryn_authored_table *table;
    if (node == NULL || out_range == NULL || node->kind != expected_kind)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    table = expected_kind == LITRYN_AUTHORED_TEXT ? &result->texts : &result->strings;
    payload = (const litryn_authored_fragment_payload *)litryn_authored_table_lookup(
        table, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_range = payload->fragments;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_text_fragment_count(const litryn_authored_result *result,
                                                         litryn_authored_handle text,
                                                         size_t *out_count)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_text_fragment_count(result, text, out_count);
    }
    litryn_authored_range range;
    if (out_count == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = fragment_payload(result, text, LITRYN_AUTHORED_TEXT, &range);
    if (status == LITRYN_OK)
    {
        *out_count = range.count;
    }
    return status;
}

static litryn_result public_fragment(const litryn_authored_result *result,
                                     const litryn_authored_table *table,
                                     litryn_authored_range range, size_t index,
                                     bool string_fragment, void *out_fragment)
{
    const litryn_authored_fragment_record *fragment;
    litryn_authored_origin primary;
    litryn_authored_origin secondary = {0};
    litryn_result status;
    if (index >= range.count || out_fragment == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    fragment = (const litryn_authored_fragment_record *)litryn_authored_table_lookup(
        table, range.start + index);
    if (fragment == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = expand_origin(result, fragment->primary_origin, &primary);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (fragment->secondary_origin != LITRYN_AUTHORED_INDEX_NONE)
    {
        status = expand_origin(result, fragment->secondary_origin, &secondary);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (string_fragment)
    {
        litryn_authored_string_fragment *out = (litryn_authored_string_fragment *)out_fragment;
        out->kind = (litryn_authored_string_fragment_kind)fragment->kind;
        out->value = fragment->value;
        out->origin = primary;
        out->has_secondary_origin = fragment->secondary_origin != LITRYN_AUTHORED_INDEX_NONE;
        out->secondary_origin = secondary;
    }
    else
    {
        litryn_authored_text_fragment *out = (litryn_authored_text_fragment *)out_fragment;
        out->kind = (litryn_authored_text_fragment_kind)fragment->kind;
        out->value = fragment->value;
        out->origin = primary;
        out->has_secondary_origin = fragment->secondary_origin != LITRYN_AUTHORED_INDEX_NONE;
        out->secondary_origin = secondary;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_result_text_fragment(const litryn_authored_result *result,
                                                   litryn_authored_handle text, size_t index,
                                                   litryn_authored_text_fragment *out_fragment)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_text_fragment(result, text, index, out_fragment);
    }
    litryn_authored_range range;
    litryn_result status = fragment_payload(result, text, LITRYN_AUTHORED_TEXT, &range);
    return status == LITRYN_OK
               ? public_fragment(result, &result->text_fragments, range, index, false, out_fragment)
               : status;
}

litryn_result litryn_authored_result_string_fragment_count(const litryn_authored_result *result,
                                                           litryn_authored_handle string,
                                                           size_t *out_count)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_string_fragment_count(result, string, out_count);
    }
    litryn_authored_range range;
    if (out_count == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = fragment_payload(result, string, LITRYN_AUTHORED_STRING_LITERAL, &range);
    if (status == LITRYN_OK)
    {
        *out_count = range.count;
    }
    return status;
}

litryn_result litryn_authored_result_string_fragment(const litryn_authored_result *result,
                                                     litryn_authored_handle string, size_t index,
                                                     litryn_authored_string_fragment *out_fragment)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_string_fragment(result, string, index, out_fragment);
    }
    litryn_authored_range range;
    litryn_result status = fragment_payload(result, string, LITRYN_AUTHORED_STRING_LITERAL, &range);
    return status == LITRYN_OK ? public_fragment(result, &result->string_fragments, range, index,
                                                 true, out_fragment)
                               : status;
}

litryn_result litryn_authored_result_root_content(const litryn_authored_result *result,
                                                  litryn_authored_handle *out_content)
{
    if (result == NULL || out_content == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_handle root = litryn_authored_result_root(result);
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, root, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_DOCUMENT || info.child_count != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_child(result, root, 0, out_content);
}

litryn_result litryn_authored_result_configuration(const litryn_authored_result *result,
                                                   litryn_authored_handle document,
                                                   litryn_authored_configuration_info *out_info)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_configuration(result, document, out_info);
    }
    const litryn_authored_node_record *node = result_node(result, document);
    const litryn_authored_document_payload *payload;
    if (node == NULL || node->kind != LITRYN_AUTHORED_DOCUMENT || out_info == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_document_payload *)litryn_authored_table_lookup(
        &result->documents, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_info = payload->configuration;
    return LITRYN_OK;
}

static litryn_result public_name(const litryn_authored_result *result, litryn_u32 name_index,
                                 litryn_authored_name *out_name)
{
    if (result == NULL || out_name == NULL || name_index == LITRYN_AUTHORED_INDEX_NONE ||
        litryn_authored_table_lookup(&result->names, name_index) == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_name->index = name_index;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_name(const litryn_authored_result *result,
                                          litryn_authored_handle handle,
                                          litryn_authored_name *out_name)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_name(result, handle, out_name);
    }
    const litryn_authored_node_record *node = result_node(result, handle);
    litryn_u32 name = LITRYN_AUTHORED_INDEX_NONE;
    if (node == NULL || out_name == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    switch (node->payload_family)
    {
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
        {
            const litryn_authored_construct_payload *payload =
                (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
                    &result->constructs, node->payload_index);
            if (payload == NULL)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            name = payload->name;
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        {
            const litryn_authored_binding_payload *payload =
                (const litryn_authored_binding_payload *)litryn_authored_table_lookup(
                    &result->bindings, node->payload_index);
            if (payload == NULL)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            name = payload->name;
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            const litryn_authored_named_payload *payload =
                (const litryn_authored_named_payload *)litryn_authored_table_lookup(
                    &result->named, node->payload_index);
            if (payload == NULL)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            name = payload->name;
            break;
        }
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return public_name(result, name, out_name);
}

litryn_result litryn_authored_result_name_segment_count(const litryn_authored_result *result,
                                                        litryn_authored_name name,
                                                        size_t *out_count)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_name_segment_count(result, name, out_count);
    }
    const litryn_authored_name_record *record;
    if (result == NULL || out_count == NULL || name.index == LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    record = (const litryn_authored_name_record *)litryn_authored_table_lookup(&result->names,
                                                                               name.index);
    if (record == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_count = record->segments.count;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_name_segment(const litryn_authored_result *result,
                                                  litryn_authored_name name, size_t index,
                                                  litryn_authored_origin *out_origin)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_name_segment(result, name, index, out_origin);
    }
    const litryn_authored_name_record *record;
    const litryn_authored_name_segment_record *segment;
    if (result == NULL || out_origin == NULL || name.index == LITRYN_AUTHORED_INDEX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    record = (const litryn_authored_name_record *)litryn_authored_table_lookup(&result->names,
                                                                               name.index);
    if (record == NULL || index >= record->segments.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    segment = (const litryn_authored_name_segment_record *)litryn_authored_table_lookup(
        &result->name_segments, record->segments.start + index);
    return segment == NULL ? LITRYN_ERROR_INVALID_ARGUMENT
                           : expand_origin(result, segment->origin, out_origin);
}

litryn_result litryn_authored_result_lua(const litryn_authored_result *result,
                                         litryn_authored_handle lua,
                                         litryn_authored_lua_info *out_info)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_lua(result, lua, out_info);
    }
    const litryn_authored_node_record *node = result_node(result, lua);
    const litryn_authored_lua_payload *payload;
    if (node == NULL || out_info == NULL || node->payload_family != LITRYN_AUTHORED_PAYLOAD_LUA)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_lua_payload *)litryn_authored_table_lookup(
        &result->lua_payloads, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->complete = payload->complete;
    return LITRYN_OK;
}

static litryn_result flat_construct(const litryn_authored_result *result,
                                    litryn_authored_handle construct,
                                    litryn_authored_construct_info *out_info)
{
    const litryn_authored_node_record *node = result_node(result, construct);
    const litryn_authored_construct_payload *payload;
    if (node == NULL || out_info == NULL ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
        &result->constructs, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->has_name = payload->name != LITRYN_AUTHORED_INDEX_NONE;
    out_info->name.index = payload->name;
    out_info->core_form = payload->core_form;
    out_info->complete = (node->flags & LITRYN_AUTHORED_NODE_INCOMPLETE) == 0;
    return LITRYN_OK;
}

/* Whether a construct that is not complete closes where it recovers: what it is written with is
 * whole but for its body's closer, and the body is no line of text. */
static litryn_result construct_closes(const litryn_authored_result *result,
                                      litryn_authored_handle construct,
                                      litryn_authored_core_form core, bool *out)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, construct, &info);
    *out = status == LITRYN_OK && info.issue_count == 0 && core != LITRYN_AUTHORED_CORE_STYLE &&
           core != LITRYN_AUTHORED_CORE_HEADING && core != LITRYN_AUTHORED_CORE_LINK &&
           core != LITRYN_AUTHORED_CORE_CAPTION;
    for (size_t i = 0; status == LITRYN_OK && *out && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info held = {0};
        status = litryn_authored_result_entry(result, construct, i, &entry);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(result, entry.target, &held);
        }
        *out = status == LITRYN_OK && (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ||
                                       (held.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) == 0);
    }
    return status;
}

litryn_result litryn_authored_result_construct(const litryn_authored_result *result,
                                               litryn_authored_handle construct,
                                               litryn_authored_construct_info *out_info)
{
    const bool shared = result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF;
    const litryn_result status = shared
                                     ? litryn_authored_reuse_construct(result, construct, out_info)
                                     : flat_construct(result, construct, out_info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (out_info->complete)
    {
        out_info->closes = true;
        return LITRYN_OK;
    }
    return construct_closes(result, construct, out_info->core_form, &out_info->closes);
}

litryn_result litryn_authored_result_number(const litryn_authored_result *result,
                                            litryn_authored_handle number,
                                            litryn_authored_number_info *out_info)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_number(result, number, out_info);
    }
    const litryn_authored_node_record *node = result_node(result, number);
    const litryn_authored_number_payload *payload;
    if (node == NULL || out_info == NULL || node->kind != LITRYN_AUTHORED_NUMBER_LITERAL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_number_payload *)litryn_authored_table_lookup(
        &result->numbers, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out_info->category = payload->category;
    out_info->has_sign = (payload->spelling_flags & LITRYN_AUTHORED_NUMBER_HAS_SIGN) != 0;
    out_info->has_fraction = (payload->spelling_flags & LITRYN_AUTHORED_NUMBER_HAS_FRACTION) != 0;
    out_info->has_unit = (payload->spelling_flags & LITRYN_AUTHORED_NUMBER_HAS_UNIT) != 0;
    out_info->has_percentage = (payload->spelling_flags & LITRYN_AUTHORED_NUMBER_HAS_PERCENT) != 0;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_scalar(const litryn_authored_result *result,
                                            litryn_authored_handle scalar, litryn_u32 *out_value)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_scalar(result, scalar, out_value);
    }
    const litryn_authored_node_record *node = result_node(result, scalar);
    const litryn_authored_scalar_payload *payload;
    if (node == NULL || out_value == NULL || node->payload_family != LITRYN_AUTHORED_PAYLOAD_SCALAR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_scalar_payload *)litryn_authored_table_lookup(
        &result->scalars, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_value = payload->value;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_operator(const litryn_authored_result *result,
                                              litryn_authored_handle expression,
                                              litryn_authored_operator *out_operator)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_operator(result, expression, out_operator);
    }
    const litryn_authored_node_record *node = result_node(result, expression);
    const litryn_authored_expression_payload *payload;
    if (node == NULL || out_operator == NULL ||
        node->payload_family != LITRYN_AUTHORED_PAYLOAD_EXPRESSION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_expression_payload *)litryn_authored_table_lookup(
        &result->expressions, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_operator = payload->operator_kind;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_missing(const litryn_authored_result *result,
                                             litryn_authored_handle missing,
                                             litryn_authored_missing_kind *out_kind,
                                             bool *out_has_expected_byte,
                                             unsigned char *out_expected_byte)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_missing(result, missing, out_kind, out_has_expected_byte,
                                             out_expected_byte);
    }
    const litryn_authored_node_record *node = result_node(result, missing);
    const litryn_authored_missing_payload *payload;
    if (node == NULL || node->kind != LITRYN_AUTHORED_MISSING || out_kind == NULL ||
        out_has_expected_byte == NULL || out_expected_byte == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_missing_payload *)litryn_authored_table_lookup(
        &result->missings, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_kind = payload->kind;
    *out_has_expected_byte = payload->has_expected_byte;
    *out_expected_byte = payload->expected_byte;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_invalid(const litryn_authored_result *result,
                                             litryn_authored_handle invalid,
                                             litryn_authored_invalid_kind *out_kind)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_invalid(result, invalid, out_kind);
    }
    const litryn_authored_node_record *node = result_node(result, invalid);
    const litryn_authored_invalid_payload *payload;
    if (node == NULL || out_kind == NULL || node->payload_family != LITRYN_AUTHORED_PAYLOAD_INVALID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    payload = (const litryn_authored_invalid_payload *)litryn_authored_table_lookup(
        &result->invalids, node->payload_index);
    if (payload == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_kind = payload->kind;
    return LITRYN_OK;
}

litryn_result litryn_authored_result_validate_source(const litryn_authored_result *result,
                                                     size_t source_entry,
                                                     litryn_source_id source_id,
                                                     const litryn_source *source)
{
    litryn_authored_source_entry entry;
    if (result == NULL || source == NULL || !litryn_source_id_is_valid(source_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_authored_result_source(result, source_entry, &entry) != LITRYN_OK ||
        !litryn_source_id_equal(entry.id, source_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != entry.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return litryn_source_length(source) == entry.length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

const litryn_source *litryn_authored_result_origin_source(const litryn_authored_result *result,
                                                          const litryn_authored_origin *origin,
                                                          litryn_source_id source_id,
                                                          const litryn_source *source)
{
    litryn_authored_source_entry entry;
    if (result == NULL || origin == NULL ||
        litryn_authored_result_source(result, origin->source_entry, &entry) != LITRYN_OK)
    {
        return NULL;
    }
    const litryn_source *own = NULL;
    if (source != NULL && litryn_source_id_equal(entry.id, source_id))
    {
        own = source;
    }
    else if (result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF && origin->source_entry != 0 &&
             origin->source_entry < result->bound_count)
    {
        own = result->bound[origin->source_entry];
    }
    return own != NULL && litryn_source_revision(own) == entry.revision &&
                   litryn_source_length(own) == entry.length
               ? own
               : NULL;
}

bool litryn_authored_result_origin_fits(const litryn_authored_result *result,
                                        const litryn_authored_origin *origin)
{
    litryn_authored_source_entry entry;
    return result != NULL && origin != NULL &&
           litryn_authored_result_source(result, origin->source_entry, &entry) == LITRYN_OK &&
           origin->start <= entry.length && origin->length <= entry.length - origin->start;
}

litryn_result litryn_authored_result_copy_origin(const litryn_authored_result *result,
                                                 const litryn_authored_origin *origin,
                                                 litryn_source_id source_id,
                                                 const litryn_source *source, void *destination)
{
    litryn_authored_source_entry entry;
    litryn_result status;
    if (result == NULL || origin == NULL || (destination == NULL && origin->length != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status =
        litryn_authored_result_validate_source(result, origin->source_entry, source_id, source);
    if (status == LITRYN_ERROR_INVALID_ARGUMENT && source != NULL &&
        litryn_source_id_is_valid(source_id))
    {
        /* An origin in another file of a composed result reads that file's own bytes. */
        const litryn_source *own =
            litryn_authored_result_origin_source(result, origin, source_id, source);
        if (own != NULL && own != source)
        {
            source = own;
            status = LITRYN_OK;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_authored_result_source(result, origin->source_entry, &entry) != LITRYN_OK ||
        origin->start > entry.length || origin->length > entry.length - origin->start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_reads_note_bytes(result, origin);
    return litryn_source_copy(source, entry.revision, origin->start, origin->length, destination);
}

static const litryn_authored_table *payload_table(const litryn_authored_result *result,
                                                  litryn_authored_payload_family family)
{
    switch (family)
    {
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
            return &result->documents;
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
            return &result->texts;
        case LITRYN_AUTHORED_PAYLOAD_STRING:
            return &result->strings;
        case LITRYN_AUTHORED_PAYLOAD_LUA:
            return &result->lua_payloads;
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
            return &result->constructs;
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
            return &result->bindings;
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
            return &result->numbers;
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
            return &result->scalars;
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
            return &result->named;
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
            return &result->expressions;
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
            return &result->missings;
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
            return &result->invalids;
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            break;
    }
    return NULL;
}

static const litryn_authored_table *result_table_at(const litryn_authored_result *result,
                                                    size_t index)
{
    switch (index)
    {
        case 0:
            return &result->sources;
        case 1:
            return &result->origin_groups;
        case 2:
            return &result->origin_records;
        case 3:
            return &result->origin_refs;
        case 4:
            return &result->children;
        case 5:
            return &result->entries;
        case 6:
            return &result->references;
        case 7:
            return &result->issues;
        case 8:
            return &result->names;
        case 9:
            return &result->name_segments;
        case 10:
            return &result->text_fragments;
        case 11:
            return &result->string_fragments;
        case 12:
            return &result->nodes;
        case 13:
            return &result->documents;
        case 14:
            return &result->texts;
        case 15:
            return &result->strings;
        case 16:
            return &result->lua_payloads;
        case 17:
            return &result->constructs;
        case 18:
            return &result->bindings;
        case 19:
            return &result->numbers;
        case 20:
            return &result->scalars;
        case 21:
            return &result->named;
        case 22:
            return &result->expressions;
        case 23:
            return &result->missings;
        case 24:
            return &result->invalids;
        default:
            return NULL;
    }
}

static bool origin_record_valid(const litryn_authored_result *result, litryn_u32 origin_index)
{
    const litryn_authored_origin_record *origin =
        (const litryn_authored_origin_record *)litryn_authored_table_lookup(&result->origin_records,
                                                                            origin_index);
    const litryn_authored_origin_group_record *group;
    if (origin == NULL || origin->role < LITRYN_AUTHORED_ORIGIN_WHOLE ||
        origin->role > LITRYN_AUTHORED_ORIGIN_INSERTION_POINT)
    {
        return false;
    }
    group = (const litryn_authored_origin_group_record *)litryn_authored_table_lookup(
        &result->origin_groups, origin->group);
    return group != NULL && origin->relative_start <= group->length &&
           origin->length <= group->length - origin->relative_start &&
           (origin->role != LITRYN_AUTHORED_ORIGIN_INSERTION_POINT || origin->length == 0);
}

static bool result_name_index_valid(const litryn_authored_result *result, litryn_u32 name,
                                    bool optional)
{
    return optional && name == LITRYN_AUTHORED_INDEX_NONE
               ? true
               : litryn_authored_table_lookup(&result->names, name) != NULL;
}

static litryn_result validate_payload_ranges(const litryn_authored_result *result,
                                             const litryn_authored_node_record *node)
{
    const litryn_authored_fragment_payload *fragments;
    if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_NONE)
    {
        return node->payload_index == LITRYN_AUTHORED_INDEX_NONE ? LITRYN_OK
                                                                 : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node->payload_index == LITRYN_AUTHORED_INDEX_NONE ||
        payload_table(result, node->payload_family) == NULL ||
        litryn_authored_table_lookup(payload_table(result, node->payload_family),
                                     node->payload_index) == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_TEXT ||
        node->payload_family == LITRYN_AUTHORED_PAYLOAD_STRING)
    {
        const litryn_authored_table *payloads = node->payload_family == LITRYN_AUTHORED_PAYLOAD_TEXT
                                                    ? &result->texts
                                                    : &result->strings;
        const litryn_authored_table *records = node->payload_family == LITRYN_AUTHORED_PAYLOAD_TEXT
                                                   ? &result->text_fragments
                                                   : &result->string_fragments;
        fragments = (const litryn_authored_fragment_payload *)litryn_authored_table_lookup(
            payloads, node->payload_index);
        if (!range_is_valid(fragments->fragments, records->count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    switch (node->payload_family)
    {
        case LITRYN_AUTHORED_PAYLOAD_NONE:
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
        case LITRYN_AUTHORED_PAYLOAD_STRING:
            break;
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
        {
            const litryn_authored_document_payload *payload =
                (const litryn_authored_document_payload *)litryn_authored_table_lookup(
                    &result->documents, node->payload_index);
            if (payload->configuration.structurally_valid &&
                payload->configuration.declaration_count != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_LUA:
            break;
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
        {
            const litryn_authored_construct_payload *payload =
                (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
                    &result->constructs, node->payload_index);
            if (!result_name_index_valid(result, payload->name, true) ||
                payload->core_form < LITRYN_AUTHORED_CORE_NONE ||
                payload->core_form > LITRYN_AUTHORED_CORE_LAST)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        {
            const litryn_authored_binding_payload *payload =
                (const litryn_authored_binding_payload *)litryn_authored_table_lookup(
                    &result->bindings, node->payload_index);
            if (!result_name_index_valid(result, payload->name, false))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
        {
            const litryn_authored_number_payload *payload =
                (const litryn_authored_number_payload *)litryn_authored_table_lookup(
                    &result->numbers, node->payload_index);
            if (payload->category < LITRYN_AUTHORED_NUMBER_INTEGER ||
                payload->category > LITRYN_AUTHORED_NUMBER_PERCENTAGE ||
                (payload->spelling_flags &
                 ~(LITRYN_AUTHORED_NUMBER_HAS_SIGN | LITRYN_AUTHORED_NUMBER_HAS_FRACTION |
                   LITRYN_AUTHORED_NUMBER_HAS_UNIT | LITRYN_AUTHORED_NUMBER_HAS_PERCENT)) != 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
        {
            const litryn_authored_scalar_payload *payload =
                (const litryn_authored_scalar_payload *)litryn_authored_table_lookup(
                    &result->scalars, node->payload_index);
            if ((node->kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && payload->value > 1) ||
                (node->kind == LITRYN_AUTHORED_SENTINEL_LITERAL &&
                 payload->value > (litryn_u32)LITRYN_AUTHORED_SENTINEL_NONE))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            const litryn_authored_named_payload *payload =
                (const litryn_authored_named_payload *)litryn_authored_table_lookup(
                    &result->named, node->payload_index);
            if (!result_name_index_valid(result, payload->name, true))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
        {
            const litryn_authored_expression_payload *payload =
                (const litryn_authored_expression_payload *)litryn_authored_table_lookup(
                    &result->expressions, node->payload_index);
            if (payload->operator_kind <= LITRYN_AUTHORED_OPERATOR_NONE ||
                payload->operator_kind > LITRYN_AUTHORED_OPERATOR_DIVIDE)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
        {
            const litryn_authored_missing_payload *payload =
                (const litryn_authored_missing_payload *)litryn_authored_table_lookup(
                    &result->missings, node->payload_index);
            if (payload->kind < LITRYN_AUTHORED_MISSING_NAME ||
                payload->kind > LITRYN_AUTHORED_MISSING_CONTENT)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
        {
            const litryn_authored_invalid_payload *payload =
                (const litryn_authored_invalid_payload *)litryn_authored_table_lookup(
                    &result->invalids, node->payload_index);
            if (payload->kind !=
                (litryn_authored_invalid_kind)(node->kind - LITRYN_AUTHORED_INVALID_CONTENT))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
    }
    return LITRYN_OK;
}

static bool is_document_candidate(const litryn_authored_result *result,
                                  const litryn_authored_node_record *node)
{
    const litryn_authored_construct_payload *payload;
    if (node->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return false;
    }
    payload = (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
        &result->constructs, node->payload_index);
    if (payload == NULL || payload->core_form != LITRYN_AUTHORED_CORE_DOCUMENT ||
        payload->name == LITRYN_AUTHORED_INDEX_NONE)
    {
        return false;
    }
    {
        const litryn_authored_name_record *name =
            (const litryn_authored_name_record *)litryn_authored_table_lookup(&result->names,
                                                                              payload->name);
        return name != NULL && name->segments.count == 1;
    }
}

/* A mark's bit beside the flags a node gives the one that holds it. */
enum
{
    NODE_READ = 16
};

static litryn_result allocate_validation_arrays(const litryn_authored_result *result,
                                                size_t **out_parents, size_t **out_stack,
                                                unsigned char **out_marks)
{
    size_t bytes;
    size_t stack_count;
    size_t stack_bytes;
    litryn_result status;
    *out_parents = NULL;
    *out_stack = NULL;
    *out_marks = NULL;
    if (!multiply_size(result->nodes.count, sizeof(size_t), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(result->allocator, bytes, alignof(size_t), (void **)out_parents);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!multiply_size(result->nodes.count, 2, &stack_count) ||
        !multiply_size(stack_count, sizeof(size_t), &stack_bytes))
    {
        litryn_deallocate(result->allocator, *out_parents, bytes, alignof(size_t));
        *out_parents = NULL;
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(result->allocator, stack_bytes, alignof(size_t), (void **)out_stack);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(result->allocator, *out_parents, bytes, alignof(size_t));
        *out_parents = NULL;
        return status;
    }
    status = litryn_allocate(result->allocator, result->nodes.count, 1, (void **)out_marks);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(result->allocator, *out_stack, stack_bytes, alignof(size_t));
        litryn_deallocate(result->allocator, *out_parents, bytes, alignof(size_t));
        *out_parents = NULL;
        *out_stack = NULL;
        return status;
    }
    memset(*out_parents, 0xff, bytes);
    memset(*out_marks, 0, result->nodes.count);
    return LITRYN_OK;
}

static void free_validation_arrays(const litryn_authored_result *result, size_t *parents,
                                   size_t *stack, unsigned char *marks)
{
    size_t bytes = result->nodes.count * sizeof(size_t);
    size_t stack_bytes = result->nodes.count * 2 * sizeof(size_t);
    litryn_deallocate(result->allocator, marks, result->nodes.count, 1);
    litryn_deallocate(result->allocator, stack, stack_bytes, alignof(size_t));
    litryn_deallocate(result->allocator, parents, bytes, alignof(size_t));
}

static litryn_result
authored_result_check_measured(const litryn_authored_result *result,
                               litryn_authored_builder_measurement *measurement)
{
    size_t *parents = NULL;
    size_t *stack = NULL;
    /* Of each node: 0 before it is met, 1 while what it holds is being read, then NODE_READ with
     * its flags. */
    unsigned char *marks = NULL;
    size_t index;
    size_t stack_count = 0;
    size_t visited = 0;
    litryn_result status;
    if (result == NULL || result->contract_version != LITRYN_AUTHORED_CONTRACT_VERSION ||
        result->nodes.count == 0 || result->sources.count == 0 ||
        !result_handle_is_in(result, result->root))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (index = 0; index < 25; ++index)
    {
        if (!litryn_authored_table_is_valid(result_table_at(result, index)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (index = 0; index < result->sources.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        const litryn_authored_source_entry *entry =
            (const litryn_authored_source_entry *)litryn_authored_table_lookup(&result->sources,
                                                                               index);
        size_t other;
        if (entry == NULL || !litryn_source_id_is_valid(entry->id) || entry->revision == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (other = 0; other < index; ++other)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_source_entry *prior =
                (const litryn_authored_source_entry *)litryn_authored_table_lookup(&result->sources,
                                                                                   other);
            if (prior == NULL || litryn_source_id_equal(entry->id, prior->id))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    for (index = 0; index < result->origin_groups.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        const litryn_authored_origin_group_record *group =
            (const litryn_authored_origin_group_record *)litryn_authored_table_lookup(
                &result->origin_groups, index);
        const litryn_authored_source_entry *source =
            group == NULL ? NULL
                          : (const litryn_authored_source_entry *)litryn_authored_table_lookup(
                                &result->sources, group->source_entry);
        if (source == NULL || group->base > source->length ||
            group->length > source->length - group->base)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (index = 0; index < result->origin_records.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        if (index >= LITRYN_AUTHORED_INDEX_NONE || !origin_record_valid(result, (litryn_u32)index))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (index = 0; index < result->names.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        const litryn_authored_name_record *name =
            (const litryn_authored_name_record *)litryn_authored_table_lookup(&result->names,
                                                                              index);
        size_t segment;
        if (name == NULL || name->segments.count == 0 ||
            !range_is_valid(name->segments, result->name_segments.count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (segment = 0; segment < name->segments.count; ++segment)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_name_segment_record *record =
                (const litryn_authored_name_segment_record *)litryn_authored_table_lookup(
                    &result->name_segments, name->segments.start + segment);
            if (record == NULL || !origin_record_valid(result, record->origin))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    for (index = 0; index < result->text_fragments.count + result->string_fragments.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        const litryn_authored_table *table = index < result->text_fragments.count
                                                 ? &result->text_fragments
                                                 : &result->string_fragments;
        size_t local =
            index < result->text_fragments.count ? index : index - result->text_fragments.count;
        const litryn_authored_fragment_record *fragment =
            (const litryn_authored_fragment_record *)litryn_authored_table_lookup(table, local);
        bool string_fragment = table == &result->string_fragments;
        if (fragment == NULL || !fragment_kind_valid(fragment->kind, string_fragment) ||
            !fragment_value_valid(fragment, string_fragment) ||
            !origin_record_valid(result, fragment->primary_origin) ||
            (fragment->secondary_origin != LITRYN_AUTHORED_INDEX_NONE &&
             !origin_record_valid(result, fragment->secondary_origin)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    status = allocate_validation_arrays(result, &parents, &stack, &marks);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (index = 0; index < result->nodes.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        const litryn_authored_node_record *node =
            (const litryn_authored_node_record *)litryn_authored_table_lookup(&result->nodes,
                                                                              index);
        size_t relation;
        bool missing_insertion = false;
        if (node == NULL ||
            (node->kind == LITRYN_AUTHORED_DOCUMENT && index != result->root.index) ||
            litryn_authored_payload_family_for_kind(node->kind) != node->payload_family ||
            validate_payload_ranges(result, node) != LITRYN_OK ||
            !range_is_valid(node->children, result->children.count) ||
            !range_is_valid(node->entries, result->entries.count) ||
            !range_is_valid(node->references, result->references.count) ||
            !range_is_valid(node->origins, result->origin_refs.count) ||
            !range_is_valid(node->issues, result->issues.count) ||
            (node->flags &
             ~(LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
               LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0 ||
            ((node->issues.count != 0) != ((node->flags & LITRYN_AUTHORED_NODE_HAS_ISSUES) != 0)))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        for (relation = 0; relation < node->children.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_handle *target =
                (const litryn_authored_handle *)litryn_authored_table_lookup(
                    &result->children, node->children.start + relation);
            if (target == NULL || !result_handle_is_in(result, *target) ||
                parents[target->index] != SIZE_MAX)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            parents[target->index] = index;
        }
        bool content_seen = false;
        for (relation = 0; relation < node->entries.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_entry *entry =
                (const litryn_authored_entry *)litryn_authored_table_lookup(
                    &result->entries, node->entries.start + relation);
            if (entry == NULL || entry->kind < LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                entry->kind > LITRYN_AUTHORED_ENTRY_RECOVERY ||
                !result_handle_is_in(result, entry->target) ||
                parents[entry->target.index] != SIZE_MAX)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            if (entry->kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                const litryn_authored_node_record *argument = result_node(result, entry->target);
                if (argument == NULL || argument->kind != LITRYN_AUTHORED_CONTENT)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
                content_seen = true;
            }
            else if (entry->kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && content_seen &&
                     node->payload_family == LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            parents[entry->target.index] = index;
        }
        for (relation = 0; relation < node->references.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_reference *reference =
                (const litryn_authored_reference *)litryn_authored_table_lookup(
                    &result->references, node->references.start + relation);
            if (reference == NULL || reference->kind < LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT ||
                reference->kind > LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION ||
                !result_handle_is_in(result, reference->target))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            {
                const litryn_authored_node_record *target = result_node(result, reference->target);
                bool compatible =
                    target != NULL &&
                    (((reference->kind == LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT) &&
                      node->kind == LITRYN_AUTHORED_DOCUMENT &&
                      target->kind == LITRYN_AUTHORED_CONTENT) ||
                     (reference->kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION &&
                      node->kind == LITRYN_AUTHORED_DOCUMENT &&
                      target->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION));
                if (!compatible)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
            }
        }
        for (relation = 0; relation < node->origins.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_u32 *origin = (const litryn_u32 *)litryn_authored_table_lookup(
                &result->origin_refs, node->origins.start + relation);
            const litryn_authored_origin_record *record;
            if (origin == NULL || !origin_record_valid(result, *origin))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            record = (const litryn_authored_origin_record *)litryn_authored_table_lookup(
                &result->origin_records, *origin);
            if (node->kind == LITRYN_AUTHORED_MISSING &&
                record->role == LITRYN_AUTHORED_ORIGIN_INSERTION_POINT && record->length == 0)
            {
                missing_insertion = true;
            }
        }
        if (node->kind == LITRYN_AUTHORED_MISSING && !missing_insertion)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (node->kind == LITRYN_AUTHORED_CONTENT_VALUE)
        {
            const litryn_authored_handle *content =
                node->children.count == 1
                    ? (const litryn_authored_handle *)litryn_authored_table_lookup(
                          &result->children, node->children.start)
                    : NULL;
            const litryn_authored_node_record *target =
                content == NULL ? NULL : result_node(result, *content);
            if (node->children.count != 1 || node->entries.count != 0 ||
                node->references.count != 0 || content == NULL || target == NULL ||
                target->kind != LITRYN_AUTHORED_CONTENT)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
        }
        for (relation = 0; relation < node->issues.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_issue_record *issue =
                (const litryn_authored_issue_record *)litryn_authored_table_lookup(
                    &result->issues, node->issues.start + relation);
            if (issue == NULL || issue->domain < LITRYN_AUTHORED_ISSUE_SYNTAX ||
                issue->domain > LITRYN_AUTHORED_ISSUE_SEMANTIC_VALIDATION ||
                (issue->origin != LITRYN_AUTHORED_INDEX_NONE &&
                 !origin_record_valid(result, issue->origin)))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
        }
    }
    {
        const litryn_authored_node_record *root = result_node(result, result->root);
        const litryn_authored_handle *root_content;
        const litryn_authored_node_record *root_content_node;
        const litryn_authored_document_payload *document;
        if (root == NULL || root->kind != LITRYN_AUTHORED_DOCUMENT || root->children.count != 1 ||
            root->entries.count != 0)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        root_content = (const litryn_authored_handle *)litryn_authored_table_lookup(
            &result->children, root->children.start);
        root_content_node = root_content == NULL ? NULL : result_node(result, *root_content);
        if (root_content_node == NULL || root_content_node->kind != LITRYN_AUTHORED_CONTENT)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        document = (const litryn_authored_document_payload *)litryn_authored_table_lookup(
            &result->documents, root->payload_index);
        if (document == NULL || !root->references.count ||
            document->configuration.declaration_count != root->references.count - 1)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        const litryn_authored_reference *body =
            litryn_authored_table_lookup(&result->references, root->references.start);
        if (body == NULL || body->kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT ||
            !litryn_authored_handle_equal(body->target, *root_content))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        /* The first reference names the body. Each declaration must have exactly
         * one further reference, in child order. */
        size_t ordinal = 1;
        bool valid = false;
        for (size_t child = 0; child < root_content_node->children.count; ++child)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_handle *candidate = litryn_authored_table_lookup(
                &result->children, root_content_node->children.start + child);
            const litryn_authored_node_record *node =
                candidate == NULL ? NULL : result_node(result, *candidate);
            if (node == NULL)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            if (!is_document_candidate(result, node))
            {
                continue;
            }
            const litryn_authored_reference *entry =
                ordinal < root->references.count
                    ? litryn_authored_table_lookup(&result->references,
                                                   root->references.start + ordinal)
                    : NULL;
            if (entry == NULL || entry->kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION ||
                !litryn_authored_handle_equal(entry->target, *candidate))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            valid = ordinal == 1 && node->issues.count == 0 &&
                    (node->flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                                    LITRYN_AUTHORED_NODE_HAS_ISSUES |
                                    LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) == 0;
            ++ordinal;
        }
        if (ordinal != root->references.count ||
            document->configuration.structurally_valid != valid)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
    }
    if (parents[result->root.index] != SIZE_MAX)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    for (index = 0; index < result->nodes.count; ++index)
    {
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        if (index != result->root.index && parents[index] == SIZE_MAX)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
    }
    /* The first pass proves ownership ranges. Keep lookup/handle checks local
     * to both traversal phases as well, before indexing scratch storage. */
    stack[stack_count++] = result->root.index;
    while (stack_count != 0)
    {
        const litryn_authored_node_record *node;
        size_t relation;
        size_t current = stack[--stack_count];
        if (measurement != NULL)
        {
            measurement_add(&measurement->validation_records_visited, 1);
        }
        if (current >= result->nodes.count)
        {
            litryn_u32 given = 0;
            current -= result->nodes.count;
            node = (const litryn_authored_node_record *)litryn_authored_table_lookup(&result->nodes,
                                                                                     current);
            if (node == NULL)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            for (relation = 0; relation < node->children.count; ++relation)
            {
                if (measurement != NULL)
                {
                    measurement_add(&measurement->validation_relations_visited, 1);
                }
                const litryn_authored_handle *target =
                    (const litryn_authored_handle *)litryn_authored_table_lookup(
                        &result->children, node->children.start + relation);
                if (target == NULL || !result_handle_is_in(result, *target))
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
                if ((marks[target->index] & NODE_READ) == 0)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
                given |= litryn_authored_flags_above(marks[target->index], false);
            }
            for (relation = 0; relation < node->entries.count; ++relation)
            {
                if (measurement != NULL)
                {
                    measurement_add(&measurement->validation_relations_visited, 1);
                }
                const litryn_authored_entry *entry =
                    (const litryn_authored_entry *)litryn_authored_table_lookup(
                        &result->entries, node->entries.start + relation);
                if (entry == NULL || !result_handle_is_in(result, entry->target))
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
                if ((marks[entry->target.index] & NODE_READ) == 0)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto done;
                }
                given |= litryn_authored_flags_above(marks[entry->target.index], true);
            }
            if (!litryn_authored_flags_stand(node->flags, given, node->issues.count))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            marks[current] = (unsigned char)(NODE_READ | node->flags);
            ++visited;
            continue;
        }
        if (marks[current] != 0)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        marks[current] = 1;
        node = (const litryn_authored_node_record *)litryn_authored_table_lookup(&result->nodes,
                                                                                 current);
        if (node == NULL)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        stack[stack_count++] = result->nodes.count + current;
        for (relation = 0; relation < node->children.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_handle *target =
                (const litryn_authored_handle *)litryn_authored_table_lookup(
                    &result->children, node->children.start + relation);
            if (target == NULL || !result_handle_is_in(result, *target))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            stack[stack_count++] = target->index;
        }
        for (relation = 0; relation < node->entries.count; ++relation)
        {
            if (measurement != NULL)
            {
                measurement_add(&measurement->validation_relations_visited, 1);
            }
            const litryn_authored_entry *entry =
                (const litryn_authored_entry *)litryn_authored_table_lookup(
                    &result->entries, node->entries.start + relation);
            if (entry == NULL || !result_handle_is_in(result, entry->target))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            stack[stack_count++] = entry->target.index;
        }
    }
    if (visited != result->nodes.count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    status = LITRYN_OK;
done:
    free_validation_arrays(result, parents, stack, marks);
    return status;
}

litryn_result litryn_authored_result_check(const litryn_authored_result *result)
{
    if (result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_result_check(result);
    }
    return authored_result_check_measured(result, NULL);
}

static bool name_equal(const litryn_authored_result *left, litryn_u32 left_name,
                       const litryn_authored_result *right, litryn_u32 right_name)
{
    const litryn_authored_name_record *left_record;
    const litryn_authored_name_record *right_record;
    size_t index;
    if (left_name == LITRYN_AUTHORED_INDEX_NONE || right_name == LITRYN_AUTHORED_INDEX_NONE)
    {
        return left_name == right_name;
    }
    left_record =
        (const litryn_authored_name_record *)litryn_authored_table_lookup(&left->names, left_name);
    right_record = (const litryn_authored_name_record *)litryn_authored_table_lookup(&right->names,
                                                                                     right_name);
    if (left_record == NULL || right_record == NULL ||
        left_record->segments.count != right_record->segments.count)
    {
        return false;
    }
    for (index = 0; index < left_record->segments.count; ++index)
    {
        const litryn_authored_name_segment_record *left_segment =
            (const litryn_authored_name_segment_record *)litryn_authored_table_lookup(
                &left->name_segments, left_record->segments.start + index);
        const litryn_authored_name_segment_record *right_segment =
            (const litryn_authored_name_segment_record *)litryn_authored_table_lookup(
                &right->name_segments, right_record->segments.start + index);
        litryn_authored_origin left_origin;
        litryn_authored_origin right_origin;
        if (left_segment == NULL || right_segment == NULL ||
            expand_origin(left, left_segment->origin, &left_origin) != LITRYN_OK ||
            expand_origin(right, right_segment->origin, &right_origin) != LITRYN_OK ||
            !litryn_authored_origin_same(left_origin, right_origin))
        {
            return false;
        }
    }
    return true;
}

static bool
fragment_ranges_equal(const litryn_authored_result *left, const litryn_authored_table *left_table,
                      litryn_authored_range left_range, const litryn_authored_result *right,
                      const litryn_authored_table *right_table, litryn_authored_range right_range)
{
    size_t index;
    if (left_range.count != right_range.count)
    {
        return false;
    }
    for (index = 0; index < left_range.count; ++index)
    {
        const litryn_authored_fragment_record *left_fragment =
            (const litryn_authored_fragment_record *)litryn_authored_table_lookup(
                left_table, left_range.start + index);
        const litryn_authored_fragment_record *right_fragment =
            (const litryn_authored_fragment_record *)litryn_authored_table_lookup(
                right_table, right_range.start + index);
        litryn_authored_origin left_primary;
        litryn_authored_origin right_primary;
        litryn_authored_origin left_secondary;
        litryn_authored_origin right_secondary;
        if (left_fragment == NULL || right_fragment == NULL ||
            left_fragment->kind != right_fragment->kind ||
            left_fragment->value != right_fragment->value ||
            (left_fragment->secondary_origin == LITRYN_AUTHORED_INDEX_NONE) !=
                (right_fragment->secondary_origin == LITRYN_AUTHORED_INDEX_NONE) ||
            expand_origin(left, left_fragment->primary_origin, &left_primary) != LITRYN_OK ||
            expand_origin(right, right_fragment->primary_origin, &right_primary) != LITRYN_OK ||
            !litryn_authored_origin_same(left_primary, right_primary))
        {
            return false;
        }
        if (left_fragment->secondary_origin != LITRYN_AUTHORED_INDEX_NONE &&
            (expand_origin(left, left_fragment->secondary_origin, &left_secondary) != LITRYN_OK ||
             expand_origin(right, right_fragment->secondary_origin, &right_secondary) !=
                 LITRYN_OK ||
             !litryn_authored_origin_same(left_secondary, right_secondary)))
        {
            return false;
        }
    }
    return true;
}

static bool payload_equal(const litryn_authored_result *left,
                          const litryn_authored_node_record *left_node,
                          const litryn_authored_result *right,
                          const litryn_authored_node_record *right_node)
{
    switch (left_node->payload_family)
    {
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            return true;
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
        {
            const litryn_authored_document_payload *a =
                (const litryn_authored_document_payload *)litryn_authored_table_lookup(
                    &left->documents, left_node->payload_index);
            const litryn_authored_document_payload *b =
                (const litryn_authored_document_payload *)litryn_authored_table_lookup(
                    &right->documents, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->configuration.declaration_count == b->configuration.declaration_count &&
                   a->configuration.structurally_valid == b->configuration.structurally_valid;
        }
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
        case LITRYN_AUTHORED_PAYLOAD_STRING:
        {
            bool text = left_node->payload_family == LITRYN_AUTHORED_PAYLOAD_TEXT;
            const litryn_authored_fragment_payload *a =
                (const litryn_authored_fragment_payload *)litryn_authored_table_lookup(
                    text ? &left->texts : &left->strings, left_node->payload_index);
            const litryn_authored_fragment_payload *b =
                (const litryn_authored_fragment_payload *)litryn_authored_table_lookup(
                    text ? &right->texts : &right->strings, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return fragment_ranges_equal(
                left, text ? &left->text_fragments : &left->string_fragments, a->fragments, right,
                text ? &right->text_fragments : &right->string_fragments, b->fragments);
        }
        case LITRYN_AUTHORED_PAYLOAD_LUA:
        {
            const litryn_authored_lua_payload *a =
                (const litryn_authored_lua_payload *)litryn_authored_table_lookup(
                    &left->lua_payloads, left_node->payload_index);
            const litryn_authored_lua_payload *b =
                (const litryn_authored_lua_payload *)litryn_authored_table_lookup(
                    &right->lua_payloads, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->complete == b->complete;
        }
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
        {
            const litryn_authored_construct_payload *a =
                (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
                    &left->constructs, left_node->payload_index);
            const litryn_authored_construct_payload *b =
                (const litryn_authored_construct_payload *)litryn_authored_table_lookup(
                    &right->constructs, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->core_form == b->core_form && name_equal(left, a->name, right, b->name);
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        {
            const litryn_authored_binding_payload *a =
                (const litryn_authored_binding_payload *)litryn_authored_table_lookup(
                    &left->bindings, left_node->payload_index);
            const litryn_authored_binding_payload *b =
                (const litryn_authored_binding_payload *)litryn_authored_table_lookup(
                    &right->bindings, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return name_equal(left, a->name, right, b->name);
        }
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
        {
            const litryn_authored_number_payload *a =
                (const litryn_authored_number_payload *)litryn_authored_table_lookup(
                    &left->numbers, left_node->payload_index);
            const litryn_authored_number_payload *b =
                (const litryn_authored_number_payload *)litryn_authored_table_lookup(
                    &right->numbers, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->category == b->category && a->spelling_flags == b->spelling_flags;
        }
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
        {
            const litryn_authored_scalar_payload *a =
                (const litryn_authored_scalar_payload *)litryn_authored_table_lookup(
                    &left->scalars, left_node->payload_index);
            const litryn_authored_scalar_payload *b =
                (const litryn_authored_scalar_payload *)litryn_authored_table_lookup(
                    &right->scalars, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->value == b->value;
        }
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            const litryn_authored_named_payload *a =
                (const litryn_authored_named_payload *)litryn_authored_table_lookup(
                    &left->named, left_node->payload_index);
            const litryn_authored_named_payload *b =
                (const litryn_authored_named_payload *)litryn_authored_table_lookup(
                    &right->named, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return name_equal(left, a->name, right, b->name);
        }
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
        {
            const litryn_authored_expression_payload *a =
                (const litryn_authored_expression_payload *)litryn_authored_table_lookup(
                    &left->expressions, left_node->payload_index);
            const litryn_authored_expression_payload *b =
                (const litryn_authored_expression_payload *)litryn_authored_table_lookup(
                    &right->expressions, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->operator_kind == b->operator_kind;
        }
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
        {
            const litryn_authored_missing_payload *a =
                (const litryn_authored_missing_payload *)litryn_authored_table_lookup(
                    &left->missings, left_node->payload_index);
            const litryn_authored_missing_payload *b =
                (const litryn_authored_missing_payload *)litryn_authored_table_lookup(
                    &right->missings, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->kind == b->kind && a->has_expected_byte == b->has_expected_byte &&
                   a->expected_byte == b->expected_byte;
        }
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
        {
            const litryn_authored_invalid_payload *a =
                (const litryn_authored_invalid_payload *)litryn_authored_table_lookup(
                    &left->invalids, left_node->payload_index);
            const litryn_authored_invalid_payload *b =
                (const litryn_authored_invalid_payload *)litryn_authored_table_lookup(
                    &right->invalids, right_node->payload_index);
            if (a == NULL || b == NULL)
            {
                return false;
            }
            return a->kind == b->kind;
        }
    }
    return false;
}

static bool node_metadata_equal(const litryn_authored_result *left,
                                const litryn_authored_node_record *left_node,
                                const litryn_authored_result *right,
                                const litryn_authored_node_record *right_node)
{
    size_t index;
    if (left_node->kind != right_node->kind || left_node->flags != right_node->flags ||
        left_node->children.count != right_node->children.count ||
        left_node->entries.count != right_node->entries.count ||
        left_node->references.count != right_node->references.count ||
        left_node->origins.count != right_node->origins.count ||
        left_node->issues.count != right_node->issues.count ||
        !payload_equal(left, left_node, right, right_node))
    {
        return false;
    }
    for (index = 0; index < left_node->origins.count; ++index)
    {
        const litryn_u32 *left_origin = (const litryn_u32 *)litryn_authored_table_lookup(
            &left->origin_refs, left_node->origins.start + index);
        const litryn_u32 *right_origin = (const litryn_u32 *)litryn_authored_table_lookup(
            &right->origin_refs, right_node->origins.start + index);
        litryn_authored_origin a;
        litryn_authored_origin b;
        if (left_origin == NULL || right_origin == NULL ||
            expand_origin(left, *left_origin, &a) != LITRYN_OK ||
            expand_origin(right, *right_origin, &b) != LITRYN_OK ||
            !litryn_authored_origin_same(a, b))
        {
            return false;
        }
    }
    for (index = 0; index < left_node->issues.count; ++index)
    {
        const litryn_authored_issue_record *a =
            (const litryn_authored_issue_record *)litryn_authored_table_lookup(
                &left->issues, left_node->issues.start + index);
        const litryn_authored_issue_record *b =
            (const litryn_authored_issue_record *)litryn_authored_table_lookup(
                &right->issues, right_node->issues.start + index);
        litryn_authored_origin ao;
        litryn_authored_origin bo;
        if (a == NULL || b == NULL || a->domain != b->domain || a->code != b->code ||
            (a->origin == LITRYN_AUTHORED_INDEX_NONE) != (b->origin == LITRYN_AUTHORED_INDEX_NONE))
        {
            return false;
        }
        if (a->origin != LITRYN_AUTHORED_INDEX_NONE &&
            (expand_origin(left, a->origin, &ao) != LITRYN_OK ||
             expand_origin(right, b->origin, &bo) != LITRYN_OK ||
             !litryn_authored_origin_same(ao, bo)))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_authored_result_equal(const litryn_authored_result *left,
                                           const litryn_authored_result *right, bool *out_equal)
{
    litryn_u32 *left_to_right = NULL;
    litryn_u32 *right_to_left = NULL;
    litryn_authored_handle *left_stack = NULL;
    litryn_authored_handle *right_stack = NULL;
    size_t bytes;
    size_t handle_bytes;
    size_t stack_count = 0;
    size_t index;
    litryn_result status;
    if (left == NULL || right == NULL || out_equal == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (left->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        right->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_result_equal(left, right, out_equal);
    }
    *out_equal = false;
    status = litryn_authored_result_check(left);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_check(right);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (left->sources.count != right->sources.count || left->nodes.count != right->nodes.count)
    {
        return LITRYN_OK;
    }
    for (index = 0; index < left->sources.count; ++index)
    {
        const litryn_authored_source_entry *a =
            (const litryn_authored_source_entry *)litryn_authored_table_lookup(&left->sources,
                                                                               index);
        const litryn_authored_source_entry *b =
            (const litryn_authored_source_entry *)litryn_authored_table_lookup(&right->sources,
                                                                               index);
        if (a == NULL || b == NULL || !litryn_source_id_equal(a->id, b->id) ||
            a->revision != b->revision || a->length != b->length)
        {
            return LITRYN_OK;
        }
    }
    if (!multiply_size(left->nodes.count, sizeof(litryn_u32), &bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (!multiply_size(left->nodes.count, sizeof(litryn_authored_handle), &handle_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(left->allocator, bytes, alignof(litryn_u32), (void **)&left_to_right);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_allocate(left->allocator, bytes, alignof(litryn_u32), (void **)&right_to_left);
    if (status != LITRYN_OK)
    {
        goto cleanup;
    }
    status = litryn_allocate(left->allocator, handle_bytes, alignof(litryn_authored_handle),
                             (void **)&left_stack);
    if (status != LITRYN_OK)
    {
        goto cleanup;
    }
    status = litryn_allocate(left->allocator, handle_bytes, alignof(litryn_authored_handle),
                             (void **)&right_stack);
    if (status != LITRYN_OK)
    {
        goto cleanup;
    }
    for (index = 0; index < left->nodes.count; ++index)
    {
        left_to_right[index] = LITRYN_AUTHORED_INDEX_NONE;
        right_to_left[index] = LITRYN_AUTHORED_INDEX_NONE;
    }
    left_stack[stack_count] = left->root;
    right_stack[stack_count++] = right->root;
    while (stack_count != 0)
    {
        litryn_authored_handle a_handle = left_stack[--stack_count];
        litryn_authored_handle b_handle = right_stack[stack_count];
        const litryn_authored_node_record *a = result_node(left, a_handle);
        const litryn_authored_node_record *b = result_node(right, b_handle);
        size_t relation;
        if (a == NULL || b == NULL ||
            (left_to_right[a_handle.index] != LITRYN_AUTHORED_INDEX_NONE &&
             left_to_right[a_handle.index] != b_handle.index) ||
            (right_to_left[b_handle.index] != LITRYN_AUTHORED_INDEX_NONE &&
             right_to_left[b_handle.index] != a_handle.index) ||
            !node_metadata_equal(left, a, right, b))
        {
            status = LITRYN_OK;
            goto cleanup;
        }
        if (left_to_right[a_handle.index] != LITRYN_AUTHORED_INDEX_NONE)
        {
            continue;
        }
        left_to_right[a_handle.index] = b_handle.index;
        right_to_left[b_handle.index] = a_handle.index;
        for (relation = 0; relation < a->children.count; ++relation)
        {
            const litryn_authored_handle *ac =
                (const litryn_authored_handle *)litryn_authored_table_lookup(
                    &left->children, a->children.start + relation);
            const litryn_authored_handle *bc =
                (const litryn_authored_handle *)litryn_authored_table_lookup(
                    &right->children, b->children.start + relation);
            if (ac == NULL || bc == NULL)
            {
                status = LITRYN_OK;
                goto cleanup;
            }
            left_stack[stack_count] = *ac;
            right_stack[stack_count++] = *bc;
        }
        for (relation = 0; relation < a->entries.count; ++relation)
        {
            const litryn_authored_entry *ae =
                (const litryn_authored_entry *)litryn_authored_table_lookup(
                    &left->entries, a->entries.start + relation);
            const litryn_authored_entry *be =
                (const litryn_authored_entry *)litryn_authored_table_lookup(
                    &right->entries, b->entries.start + relation);
            if (ae == NULL || be == NULL || ae->kind != be->kind)
            {
                status = LITRYN_OK;
                goto cleanup;
            }
            left_stack[stack_count] = ae->target;
            right_stack[stack_count++] = be->target;
        }
    }
    for (index = 0; index < left->nodes.count; ++index)
    {
        const litryn_authored_node_record *a =
            (const litryn_authored_node_record *)litryn_authored_table_lookup(&left->nodes, index);
        const litryn_authored_node_record *b =
            (const litryn_authored_node_record *)litryn_authored_table_lookup(&right->nodes,
                                                                              left_to_right[index]);
        size_t relation;
        if (a == NULL || b == NULL)
        {
            status = LITRYN_OK;
            goto cleanup;
        }
        for (relation = 0; relation < a->references.count; ++relation)
        {
            const litryn_authored_reference *ar =
                (const litryn_authored_reference *)litryn_authored_table_lookup(
                    &left->references, a->references.start + relation);
            const litryn_authored_reference *br =
                (const litryn_authored_reference *)litryn_authored_table_lookup(
                    &right->references, b->references.start + relation);
            if (ar == NULL || br == NULL || ar->kind != br->kind ||
                left_to_right[ar->target.index] != br->target.index)
            {
                status = LITRYN_OK;
                goto cleanup;
            }
        }
    }
    *out_equal = true;
    status = LITRYN_OK;
cleanup:
    litryn_deallocate(left->allocator, right_stack, handle_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, left_stack, handle_bytes, alignof(litryn_authored_handle));
    litryn_deallocate(left->allocator, right_to_left, bytes, alignof(litryn_u32));
    litryn_deallocate(left->allocator, left_to_right, bytes, alignof(litryn_u32));
    return status;
}

litryn_authored_measurement litryn_authored_measure(const litryn_authored_result *result)
{
    litryn_authored_measurement measurement = {0};
    size_t index;
    if (result == NULL)
    {
        return measurement;
    }
    if (result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF)
    {
        return litryn_authored_reuse_measure(result);
    }
    measurement.nodes = result->nodes.count;
    measurement.text_fragments = result->text_fragments.count;
    measurement.string_fragments = result->string_fragments.count;
    measurement.origins = result->origin_records.count;
    measurement.origin_groups = result->origin_groups.count;
    measurement.ownership_relations = result->children.count + result->entries.count;
    measurement.reference_relations = result->references.count;
    measurement.issues = result->issues.count;
    measurement.names = result->names.count;
    measurement.name_segments = result->name_segments.count;
    for (index = 0; index < 25; ++index)
    {
        const litryn_authored_table *table = result_table_at(result, index);
        size_t bytes;
        if (table == NULL)
        {
            measurement.minimum_payload_bytes = SIZE_MAX;
            return measurement;
        }
        measurement.allocated_blocks += table->blocks.length;
        if (measurement.records <= SIZE_MAX - table->count)
        {
            measurement.records += table->count;
        }
        else
        {
            measurement.records = SIZE_MAX;
        }
        if (multiply_size(table->count, table->entry_size, &bytes) &&
            measurement.minimum_payload_bytes <= SIZE_MAX - bytes)
        {
            measurement.minimum_payload_bytes += bytes;
        }
        else
        {
            measurement.minimum_payload_bytes = SIZE_MAX;
        }
    }
    return measurement;
}

const char *litryn_authored_kind_name(litryn_authored_kind kind)
{
    static const char *const names[] = {"Document",
                                        "Content",
                                        "Paragraph",
                                        "ParagraphSeparator",
                                        "Text",
                                        "Emphasis",
                                        "Strong",
                                        "Strike",
                                        "Underline",
                                        "Superscript",
                                        "Subscript",
                                        "Math",
                                        "ConstructInvocation",
                                        "PositionalArgument",
                                        "Binding",
                                        "StringLiteral",
                                        "NumberLiteral",
                                        "BooleanLiteral",
                                        "SentinelLiteral",
                                        "Symbol",
                                        "ContentValue",
                                        "Sequence",
                                        "Record",
                                        "Unary",
                                        "Binary",
                                        "Missing",
                                        "InvalidContent",
                                        "InvalidValue",
                                        "InvalidExpression",
                                        "InvalidArgument",
                                        "InvalidField",
                                        "Lua"};
    _Static_assert(sizeof(names) / sizeof(names[0]) == (size_t)LITRYN_AUTHORED_LUA + 1,
                   "update authored inspection names for every kind");
    size_t index = (size_t)kind;
    return index < sizeof(names) / sizeof(names[0]) ? names[index] : "UnknownAuthoredKind";
}
