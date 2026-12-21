#include "authored_reuse_import.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"
#include <stdlib.h>
#include <string.h>

typedef struct reuse_page_builder
{
    litryn_vector nodes;
    litryn_vector names;
    litryn_vector children;
    litryn_vector entries;
    litryn_vector references;
    litryn_vector origins;
    litryn_vector issues;
    litryn_vector fragments;
    litryn_vector name_segments;
    /* Optional: origins are read before these changes (old starts ascending, apart) and written
     * after them. */
    const litryn_text_change *changes;
    size_t change_count;
} reuse_page_builder;

static bool align_size(size_t value, size_t alignment, size_t *out)
{
    const size_t mask = alignment - 1;
    return value <= SIZE_MAX - mask && ((*out = (value + mask) & ~mask), true);
}

static litryn_result page_builder_init(reuse_page_builder *builder, litryn_allocator allocator)
{
    litryn_result status;
#define INIT_FIELD(field, type) \
    do \
    { \
        status = litryn_vector_init(&builder->field, allocator, sizeof(type), alignof(type)); \
        if (status != LITRYN_OK) \
        { \
            goto fail; \
        } \
    } while (0)
    if (builder == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *builder = (reuse_page_builder){0};
    INIT_FIELD(nodes, reuse_node);
    INIT_FIELD(names, reuse_name);
    INIT_FIELD(children, reuse_ref);
    INIT_FIELD(entries, reuse_entry);
    INIT_FIELD(references, reuse_reference);
    INIT_FIELD(origins, reuse_origin);
    INIT_FIELD(issues, reuse_issue);
    INIT_FIELD(fragments, reuse_fragment);
    INIT_FIELD(name_segments, reuse_name_segment);
    return LITRYN_OK;
fail:
    litryn_vector_destroy(&builder->name_segments);
    litryn_vector_destroy(&builder->fragments);
    litryn_vector_destroy(&builder->issues);
    litryn_vector_destroy(&builder->origins);
    litryn_vector_destroy(&builder->references);
    litryn_vector_destroy(&builder->entries);
    litryn_vector_destroy(&builder->children);
    litryn_vector_destroy(&builder->names);
    litryn_vector_destroy(&builder->nodes);
    return status;
#undef INIT_FIELD
}

static void page_builder_destroy(reuse_page_builder *builder)
{
    if (builder == NULL)
    {
        return;
    }
    litryn_vector_destroy(&builder->name_segments);
    litryn_vector_destroy(&builder->fragments);
    litryn_vector_destroy(&builder->issues);
    litryn_vector_destroy(&builder->origins);
    litryn_vector_destroy(&builder->references);
    litryn_vector_destroy(&builder->entries);
    litryn_vector_destroy(&builder->children);
    litryn_vector_destroy(&builder->names);
    litryn_vector_destroy(&builder->nodes);
    *builder = (reuse_page_builder){0};
}

static litryn_result append_u32_length(litryn_vector *vector, const void *value)
{
    if (vector->length >= UINT32_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    return litryn_vector_append(vector, value, 1);
}

/* Only the story and its Content are rebuilt here. An insertion on
 * their interior boundary belongs to the body: the opening delimiter
 * stays put and the closing delimiter moves past the inserted bytes. */
static bool map_point(const litryn_text_change *c, size_t count, size_t p, bool after, size_t *out)
{
    size_t q = p; /* Modular: exact once every change before it is applied. */
    for (size_t i = 0;
         i < count && (p > c[i].old_start || (after && p == c[i].old_start && !c[i].old_length));
         ++i)
    {
        if (p - c[i].old_start < c[i].old_length)
        {
            return false;
        }
        q = q - c[i].old_length + c[i].new_length;
    }
    *out = q;
    return true;
}

static litryn_result builder_append_origin(reuse_page_builder *builder,
                                           litryn_authored_origin origin, litryn_u32 group,
                                           size_t base, size_t extent, litryn_u32 *out_index)
{
    reuse_origin stored;
    if (builder->changes)
    {
        size_t start;
        size_t end;
        if (origin.length > SIZE_MAX - origin.start ||
            !map_point(builder->changes, builder->change_count, origin.start,
                       origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, &start) ||
            !map_point(builder->changes, builder->change_count, origin.start + origin.length,
                       origin.role == LITRYN_AUTHORED_ORIGIN_BODY, &end) ||
            end < start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        origin.start = start;
        origin.length = end - start;
    }
    if (origin.source_entry != 0 || origin.start < base || origin.start - base > extent ||
        origin.length > extent - (origin.start - base) || builder->origins.length >= UINT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    stored = (reuse_origin){
        .group = group,
        .relative_start = origin.start - base,
        .length = origin.length,
        .role = origin.role,
        .occurrence = origin.occurrence,
    };
    *out_index = (litryn_u32)builder->origins.length;
    return append_u32_length(&builder->origins, &stored);
}

static litryn_result builder_append_name(reuse_page_builder *builder,
                                         const litryn_authored_result *source,
                                         litryn_authored_name source_name, litryn_u32 group,
                                         size_t base, size_t extent, litryn_u32 *out_name)
{
    reuse_name name = {
        .segments = {.start = builder->name_segments.length, .count = 0},
    };
    size_t count;
    litryn_result status = litryn_authored_result_name_segment_count(source, source_name, &count);
    if (status != LITRYN_OK || count > UINT32_MAX || builder->names.length >= UINT32_MAX)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_OVERFLOW : status;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_origin origin;
        litryn_u32 origin_index;
        reuse_name_segment segment;
        status = litryn_authored_result_name_segment(source, source_name, i, &origin);
        if (status == LITRYN_OK)
        {
            status = builder_append_origin(builder, origin, group, base, extent, &origin_index);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        segment.origin = origin_index;
        status = append_u32_length(&builder->name_segments, &segment);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    name.segments.count = count;
    *out_name = (litryn_u32)builder->names.length;
    return append_u32_length(&builder->names, &name);
}

static bool proof_kind_supported(litryn_authored_kind kind)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_CONTENT:
        case LITRYN_AUTHORED_PARAGRAPH:
        case LITRYN_AUTHORED_PARAGRAPH_SEPARATOR:

        case LITRYN_AUTHORED_TEXT:
        case LITRYN_AUTHORED_EMPHASIS:
        case LITRYN_AUTHORED_STRONG:
        case LITRYN_AUTHORED_STRIKE:
        case LITRYN_AUTHORED_UNDERLINE:
        case LITRYN_AUTHORED_SUPERSCRIPT:
        case LITRYN_AUTHORED_SUBSCRIPT:
        case LITRYN_AUTHORED_MATH:
        case LITRYN_AUTHORED_LUA:

        case LITRYN_AUTHORED_CONSTRUCT_INVOCATION:
        case LITRYN_AUTHORED_POSITIONAL_ARGUMENT:
        case LITRYN_AUTHORED_BINDING:
        case LITRYN_AUTHORED_STRING_LITERAL:
        case LITRYN_AUTHORED_NUMBER_LITERAL:
        case LITRYN_AUTHORED_BOOLEAN_LITERAL:
        case LITRYN_AUTHORED_SENTINEL_LITERAL:
        case LITRYN_AUTHORED_SYMBOL:
        case LITRYN_AUTHORED_CONTENT_VALUE:
        case LITRYN_AUTHORED_SEQUENCE:
        case LITRYN_AUTHORED_RECORD:

        case LITRYN_AUTHORED_UNARY:
        case LITRYN_AUTHORED_BINARY:
        case LITRYN_AUTHORED_MISSING:
        case LITRYN_AUTHORED_INVALID_CONTENT:
        case LITRYN_AUTHORED_INVALID_VALUE:
        case LITRYN_AUTHORED_INVALID_EXPRESSION:
        case LITRYN_AUTHORED_INVALID_ARGUMENT:
        case LITRYN_AUTHORED_INVALID_FIELD:
            return true;
        default:
            return false;
    }
}

static litryn_result source_whole_origin(const litryn_authored_result *source,
                                         litryn_authored_handle node,
                                         litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    litryn_authored_origin envelope = {0};
    bool found = false;
    litryn_result status = litryn_authored_result_node(source, node, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(source, node, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.occurrence == 0)
        {
            size_t origin_end;
            size_t envelope_end;
            if (origin.length > SIZE_MAX - origin.start ||
                (found && envelope.length > SIZE_MAX - envelope.start))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            origin_end = origin.start + origin.length;
            if (!found)
            {
                envelope = origin;
                found = true;
                continue;
            }
            if (origin.source_entry != envelope.source_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            envelope_end = envelope.start + envelope.length;
            if (origin.start < envelope.start)
            {
                envelope.start = origin.start;
            }
            if (origin_end > envelope_end)
            {
                envelope_end = origin_end;
            }
            envelope.length = envelope_end - envelope.start;
        }
    }
    if (!found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_origin = envelope;
    return LITRYN_OK;
}

static litryn_result collect_subtree(const litryn_authored_result *source,
                                     litryn_authored_handle root, litryn_vector *nodes)
{
    litryn_vector stack;
    litryn_result status = litryn_vector_init(
        &stack, source->allocator, sizeof(litryn_authored_handle), alignof(litryn_authored_handle));
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_append(&stack, &root, 1);
    while (status == LITRYN_OK && stack.length != 0)
    {
        litryn_authored_handle current = ((litryn_authored_handle *)stack.data)[stack.length - 1];
        litryn_authored_node_info info;
        --stack.length;
        status = litryn_authored_result_node(source, current, &info);
        if (status != LITRYN_OK || !proof_kind_supported(info.kind))
        {
            status = status == LITRYN_OK ? LITRYN_ERROR_LIMIT : status;
            break;
        }
        status = litryn_vector_append(nodes, &current, 1);
        for (size_t i = info.entry_count; status == LITRYN_OK && i != 0; --i)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(source, current, i - 1, &entry);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&stack, &entry.target, 1);
            }
        }
        for (size_t i = info.child_count; status == LITRYN_OK && i != 0; --i)
        {
            litryn_authored_handle child;
            status = litryn_authored_result_child(source, current, i - 1, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&stack, &child, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}

/* The refs a copied node's targets take: by handle in a dense array of `count` (`dense`), else
 * from `pairs`. */
typedef struct target_map
{
    const reuse_ref *dense;
    size_t count;
    const reuse_handle_ref *pairs;
    size_t pair_count;
} target_map;

static reuse_ref target_of(const target_map *m, litryn_authored_handle handle)
{
    if (m->dense)
    {
        return handle.index < m->count ? m->dense[handle.index] : REUSE_REF_NONE;
    }
    for (size_t i = 0; i < m->pair_count; ++i)
    {
        if (m->pairs[i].handle == handle.index)
        {
            return m->pairs[i].ref;
        }
    }
    return REUSE_REF_NONE;
}

/* A node copied, its targets by `map`; with `body` its children are its story's body sequence
 * (REUSE_BODY_CHILDREN). */
static litryn_result convert_node_with(reuse_page_builder *builder,
                                       const litryn_authored_result *source,
                                       litryn_authored_handle source_handle, const target_map *map,
                                       litryn_u32 group, size_t base, size_t extent, bool body);

static litryn_result convert_node(reuse_page_builder *builder, const litryn_authored_result *source,
                                  litryn_authored_handle source_handle, const reuse_ref *mapping,
                                  size_t mapping_count, litryn_u32 group, size_t base,
                                  size_t extent)
{
    if (source_handle.index >= mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const target_map map = {.dense = mapping, .count = mapping_count};
    return convert_node_with(builder, source, source_handle, &map, group, base, extent, false);
}

static litryn_result convert_node_with(reuse_page_builder *builder,
                                       const litryn_authored_result *source,
                                       litryn_authored_handle source_handle, const target_map *map,
                                       litryn_u32 group, size_t base, size_t extent, bool body)
{
    litryn_authored_node_info info;
    reuse_node node = {0};
    litryn_result status = litryn_authored_result_node(source, source_handle, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    node.kind = info.kind;
    node.flags = info.flags;
    node.payload_family = litryn_authored_payload_family_for_kind(info.kind);
    node.children = (litryn_authored_range){
        .start = body ? REUSE_BODY_CHILDREN : builder->children.length,
        .count = body ? 0 : info.child_count,
    };
    node.entries = (litryn_authored_range){
        .start = builder->entries.length,
        .count = info.entry_count,
    };
    node.references = (litryn_authored_range){
        .start = builder->references.length,
        .count = info.reference_count,
    };
    node.origins = (litryn_authored_range){
        .start = builder->origins.length,
        .count = info.origin_count,
    };
    node.issues = (litryn_authored_range){
        .start = builder->issues.length,
        .count = info.issue_count,
    };
    for (size_t i = 0; !body && i < info.child_count; ++i)
    {
        litryn_authored_handle target;
        status = litryn_authored_result_child(source, source_handle, i, &target);
        const reuse_ref ref = status == LITRYN_OK ? target_of(map, target) : REUSE_REF_NONE;
        if (ref == REUSE_REF_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = append_u32_length(&builder->children, &ref);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry source_entry;
        reuse_entry entry;
        status = litryn_authored_result_entry(source, source_handle, i, &source_entry);
        entry = (reuse_entry){
            .kind = source_entry.kind,
            .target = status == LITRYN_OK ? target_of(map, source_entry.target) : REUSE_REF_NONE,
        };
        if (entry.target == REUSE_REF_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = append_u32_length(&builder->entries, &entry);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < info.reference_count; ++i)
    {
        litryn_authored_reference source_reference;
        reuse_reference reference;
        status = litryn_authored_result_reference(source, source_handle, i, &source_reference);
        reference = (reuse_reference){
            .kind = source_reference.kind,
            .target =
                status == LITRYN_OK ? target_of(map, source_reference.target) : REUSE_REF_NONE,
        };
        if (reference.target == REUSE_REF_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = append_u32_length(&builder->references, &reference);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        litryn_u32 ignored;
        status = litryn_authored_result_origin(source, source_handle, i, &origin);
        if (status == LITRYN_OK)
        {
            status = builder_append_origin(builder, origin, group, base, extent, &ignored);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < info.issue_count; ++i)
    {
        litryn_authored_issue source_issue;
        reuse_issue issue;
        status = litryn_authored_result_issue(source, source_handle, i, &source_issue);
        if (status != LITRYN_OK)
        {
            return status;
        }
        issue.domain = source_issue.domain;
        issue.code = source_issue.code;
        issue.origin = LITRYN_AUTHORED_INDEX_NONE;
        if (source_issue.has_origin)
        {
            status = builder_append_origin(builder, source_issue.origin, group, base, extent,
                                           &issue.origin);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        status = append_u32_length(&builder->issues, &issue);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    switch (node.payload_family)
    {
        case LITRYN_AUTHORED_PAYLOAD_NONE:
            break;
        case LITRYN_AUTHORED_PAYLOAD_DOCUMENT:
            status = litryn_authored_result_configuration(source, source_handle,
                                                          &node.payload.configuration);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        case LITRYN_AUTHORED_PAYLOAD_TEXT:
        case LITRYN_AUTHORED_PAYLOAD_STRING:
        {
            size_t count;
            const bool is_string = node.payload_family == LITRYN_AUTHORED_PAYLOAD_STRING;
            status =
                is_string
                    ? litryn_authored_result_string_fragment_count(source, source_handle, &count)
                    : litryn_authored_result_text_fragment_count(source, source_handle, &count);
            if (status != LITRYN_OK || count > UINT32_MAX)
            {
                return status == LITRYN_OK ? LITRYN_ERROR_OVERFLOW : status;
            }
            node.payload.fragments.fragments_start = (litryn_u32)builder->fragments.length;
            node.payload.fragments.fragments_count = (litryn_u32)count;
            for (size_t i = 0; i < count; ++i)
            {
                reuse_fragment fragment = {0};
                litryn_authored_origin primary;
                litryn_authored_origin secondary;
                bool has_secondary;
                if (is_string)
                {
                    litryn_authored_string_fragment value;
                    status =
                        litryn_authored_result_string_fragment(source, source_handle, i, &value);
                    fragment.kind = value.kind;
                    fragment.value = value.value;
                    primary = value.origin;
                    has_secondary = value.has_secondary_origin;
                    secondary = value.secondary_origin;
                }
                else
                {
                    litryn_authored_text_fragment value;
                    status = litryn_authored_result_text_fragment(source, source_handle, i, &value);
                    fragment.kind = value.kind;
                    fragment.value = value.value;
                    primary = value.origin;
                    has_secondary = value.has_secondary_origin;
                    secondary = value.secondary_origin;
                }
                if (status == LITRYN_OK)
                {
                    status = builder_append_origin(builder, primary, group, base, extent,
                                                   &fragment.primary_origin);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                fragment.secondary_origin = LITRYN_AUTHORED_INDEX_NONE;
                if (has_secondary)
                {
                    status = builder_append_origin(builder, secondary, group, base, extent,
                                                   &fragment.secondary_origin);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                status = append_u32_length(&builder->fragments, &fragment);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_LUA:
        {
            litryn_authored_lua_info info_value;
            status = litryn_authored_result_lua(source, source_handle, &info_value);
            if (status != LITRYN_OK)
            {
                return status;
            }
            node.payload.lua.complete = info_value.complete;
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_CONSTRUCT:
        {
            litryn_authored_construct_info info_value;
            status = litryn_authored_result_construct(source, source_handle, &info_value);
            if (status != LITRYN_OK)
            {
                return status;
            }
            node.payload.construct.name = LITRYN_AUTHORED_INDEX_NONE;
            if (info_value.has_name)
            {
                status = builder_append_name(builder, source, info_value.name, group, base, extent,
                                             &node.payload.construct.name);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            node.payload.construct.core_form = info_value.core_form;
            node.payload.construct.complete = info_value.complete;
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            litryn_authored_name name;
            status = litryn_authored_result_name(source, source_handle, &name);
            if (status == LITRYN_OK)
            {
                status = builder_append_name(builder, source, name, group, base, extent,
                                             &node.payload.named.name);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_NUMBER:
            status =
                litryn_authored_result_number(source, source_handle, &node.payload.number.info);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        case LITRYN_AUTHORED_PAYLOAD_SCALAR:
            status =
                litryn_authored_result_scalar(source, source_handle, &node.payload.scalar.value);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        case LITRYN_AUTHORED_PAYLOAD_EXPRESSION:
            status = litryn_authored_result_operator(source, source_handle,
                                                     &node.payload.expression.operator_kind);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        case LITRYN_AUTHORED_PAYLOAD_MISSING:
            status = litryn_authored_result_missing(
                source, source_handle, &node.payload.missing.kind,
                &node.payload.missing.has_expected_byte, &node.payload.missing.expected_byte);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        case LITRYN_AUTHORED_PAYLOAD_INVALID:
            status =
                litryn_authored_result_invalid(source, source_handle, &node.payload.invalid.kind);
            if (status != LITRYN_OK)
            {
                return status;
            }
            break;
        default:
            return LITRYN_ERROR_LIMIT;
    }
    return append_u32_length(&builder->nodes, &node);
}

static bool layout_array(size_t *cursor, size_t count, size_t element_size, size_t alignment,
                         size_t *out_offset)
{
    size_t bytes;
    return align_size(*cursor, alignment, cursor) && multiply_size(count, element_size, &bytes) &&
           ((*out_offset = *cursor), true) && add_size(*cursor, bytes, cursor);
}

static void copy_vector_storage(unsigned char *storage, size_t offset, const litryn_vector *vector)
{
    if (vector->length != 0)
    {
        memcpy(storage + offset, vector->data, vector->length * vector->element_size);
    }
}

static litryn_result page_builder_finish(reuse_domain *domain, litryn_u32 page_id,
                                         const reuse_page_builder *builder, reuse_page **out,
                                         litryn_authored_reuse_measurement *measurement)
{
    reuse_page *page = NULL;
    size_t cursor = offsetof(reuse_page, data);
    size_t nodes_offset;
    size_t names_offset;
    size_t children_offset;
    size_t entries_offset;
    size_t references_offset;
    size_t origins_offset;
    size_t issues_offset;
    size_t fragments_offset;
    size_t name_segments_offset;
    litryn_result status;
    if (builder->nodes.length == 0 || builder->nodes.length > REUSE_PAGE_NODE_CAPACITY ||
        builder->names.length > REUSE_PAGE_NODE_CAPACITY || builder->children.length > UINT32_MAX ||
        builder->entries.length > UINT32_MAX || builder->references.length > UINT32_MAX ||
        builder->origins.length > UINT32_MAX || builder->issues.length > UINT32_MAX ||
        builder->fragments.length > UINT32_MAX || builder->name_segments.length > UINT32_MAX ||
        !layout_array(&cursor, builder->nodes.length, sizeof(reuse_node), alignof(reuse_node),
                      &nodes_offset) ||
        !layout_array(&cursor, builder->names.length, sizeof(reuse_name), alignof(reuse_name),
                      &names_offset) ||
        !layout_array(&cursor, builder->children.length, sizeof(reuse_ref), alignof(reuse_ref),
                      &children_offset) ||
        !layout_array(&cursor, builder->entries.length, sizeof(reuse_entry), alignof(reuse_entry),
                      &entries_offset) ||
        !layout_array(&cursor, builder->references.length, sizeof(reuse_reference),
                      alignof(reuse_reference), &references_offset) ||
        !layout_array(&cursor, builder->origins.length, sizeof(reuse_origin), alignof(reuse_origin),
                      &origins_offset) ||
        !layout_array(&cursor, builder->issues.length, sizeof(reuse_issue), alignof(reuse_issue),
                      &issues_offset) ||
        !layout_array(&cursor, builder->fragments.length, sizeof(reuse_fragment),
                      alignof(reuse_fragment), &fragments_offset) ||
        !layout_array(&cursor, builder->name_segments.length, sizeof(reuse_name_segment),
                      alignof(reuse_name_segment), &name_segments_offset))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = reuse_allocate(domain, cursor, (void **)&page);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(page, 0, cursor);
    page->domain = domain;
    page->allocation_size = cursor;
    page->reference_count = 1;
    page->id = page_id;
    page->node_count = (litryn_u32)builder->nodes.length;
    page->name_count = (litryn_u32)builder->names.length;
    page->child_count = (litryn_u32)builder->children.length;
    page->entry_count = (litryn_u32)builder->entries.length;
    page->reference_count_records = (litryn_u32)builder->references.length;
    page->origin_count = (litryn_u32)builder->origins.length;
    page->issue_count = (litryn_u32)builder->issues.length;
    page->fragment_count = (litryn_u32)builder->fragments.length;
    page->name_segment_count = (litryn_u32)builder->name_segments.length;
    page->nodes_offset = nodes_offset;
    page->names_offset = names_offset;
    page->children_offset = children_offset;
    page->entries_offset = entries_offset;
    page->references_offset = references_offset;
    page->origins_offset = origins_offset;
    page->issues_offset = issues_offset;
    page->fragments_offset = fragments_offset;
    page->name_segments_offset = name_segments_offset;
    copy_vector_storage((unsigned char *)page, nodes_offset, &builder->nodes);
    copy_vector_storage((unsigned char *)page, names_offset, &builder->names);
    copy_vector_storage((unsigned char *)page, children_offset, &builder->children);
    copy_vector_storage((unsigned char *)page, entries_offset, &builder->entries);
    copy_vector_storage((unsigned char *)page, references_offset, &builder->references);
    copy_vector_storage((unsigned char *)page, origins_offset, &builder->origins);
    copy_vector_storage((unsigned char *)page, issues_offset, &builder->issues);
    copy_vector_storage((unsigned char *)page, fragments_offset, &builder->fragments);
    copy_vector_storage((unsigned char *)page, name_segments_offset, &builder->name_segments);
    if (measurement != NULL)
    {
        ++measurement->semantic_pages_created;
        metric_add(&measurement->semantic_records_copied_or_created, builder->nodes.length);
        metric_add(&measurement->relationship_entries_created,
                   builder->children.length + builder->entries.length + builder->references.length);
        metric_add(&measurement->origin_records_created, builder->origins.length);
    }
    *out = page;
    return LITRYN_OK;
}

litryn_result litryn_reuse_import_init(reuse_import *import, litryn_allocator allocator)
{
    litryn_result status;
#define INIT_IMPORT(field, type) \
    do \
    { \
        status = litryn_vector_init(&import->field, allocator, sizeof(type), alignof(type)); \
        if (status != LITRYN_OK) \
        { \
            goto fail; \
        } \
    } while (0)
    *import = (reuse_import){0};
    INIT_IMPORT(pages, reuse_page *);
    INIT_IMPORT(nodes, reuse_ref);
    INIT_IMPORT(names, reuse_ref);
    INIT_IMPORT(items, reuse_rope_item);
    return LITRYN_OK;
fail:
    litryn_vector_destroy(&import->items);
    litryn_vector_destroy(&import->names);
    litryn_vector_destroy(&import->nodes);
    litryn_vector_destroy(&import->pages);
    return status;
#undef INIT_IMPORT
}

void litryn_reuse_import_destroy(reuse_import *import)
{
    if (import == NULL)
    {
        return;
    }
    for (size_t i = 0; i < import->pages.length; ++i)
    {
        litryn_reuse_store_page_release(((reuse_page **)import->pages.data)[i]);
    }
    for (size_t i = 0; i < import->items.length; ++i)
    {
        litryn_reuse_sequence_release(((reuse_rope_item *)import->items.data)[i].body);
    }
    litryn_vector_destroy(&import->items);
    litryn_vector_destroy(&import->names);
    litryn_vector_destroy(&import->nodes);
    litryn_vector_destroy(&import->pages);
    *import = (reuse_import){0};
}

static litryn_result root_content_shape(const litryn_authored_result *source,
                                        litryn_authored_handle *out_document,
                                        litryn_authored_handle *out_content)
{
    litryn_authored_handle root;

    litryn_authored_node_info info;
    litryn_result status;
    if (source == NULL || out_document == NULL || out_content == NULL ||
        litryn_authored_result_source_count(source) != 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    root = litryn_authored_result_root(source);
    status = litryn_authored_result_node(source, root, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_DOCUMENT || info.child_count != 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_configuration_info configuration;
    status = litryn_authored_result_configuration(source, root, &configuration);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (configuration.declaration_count != 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_authored_result_child(source, root, 0, out_content);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(source, *out_content, &info);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out_document = root;
    return LITRYN_OK;
}

litryn_result litryn_reuse_import_root_shape(const litryn_authored_result *source,
                                             reuse_root_shape *out)
{
    reuse_root_shape shape = {0};
    litryn_authored_node_info info;
    litryn_authored_configuration_info configuration;
    if (source == NULL || out == NULL || litryn_authored_result_source_count(source) != 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    shape.document = litryn_authored_result_root(source);
    litryn_result status = litryn_authored_result_node(source, shape.document, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.issue_count != 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_authored_result_configuration(source, shape.document, &configuration);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (configuration.declaration_count > 1 ||
        (configuration.declaration_count == 1 && !configuration.structurally_valid))
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_authored_result_root_content(source, &shape.content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    shape.configuration = litryn_authored_handle_null();
    if (configuration.declaration_count == 1)
    {
        litryn_authored_reference reference;
        status = litryn_authored_result_reference(source, shape.document, 1, &reference);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (reference.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        shape.configuration = reference.target;
    }
    *out = shape;
    return LITRYN_OK;
}

static litryn_result allocate_page_id(reuse_domain *domain, litryn_u32 *out_id)
{
    if (domain->next_page_id == 0 || domain->next_page_id == UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out_id = domain->next_page_id++;
    return LITRYN_OK;
}

/* A root child's body: the Content argument of a construct without a core form (a story's), whose
 * children become a sequence of their own. None: a null handle. */
static litryn_result body_of(const litryn_authored_result *source, litryn_authored_handle child,
                             const litryn_authored_node_info *info, litryn_authored_handle *out,
                             litryn_authored_handle *out_after)
{
    *out = litryn_authored_handle_null();
    *out_after = litryn_authored_handle_null();
    if (info->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    litryn_result status = litryn_authored_result_construct(source, child, &construct);
    if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_NONE)
    {
        return status;
    }
    for (size_t i = 0; i < info->entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(source, child, i, &entry);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            litryn_authored_node_info body;
            status = litryn_authored_result_node(source, entry.target, &body);
            if (status == LITRYN_OK && body.kind == LITRYN_AUTHORED_CONTENT && body.child_count)
            {
                *out = entry.target;
                litryn_authored_entry after;
                if (i + 1 < info->entry_count)
                {
                    status = litryn_authored_result_entry(source, child, i + 1, &after);
                    *out_after = status == LITRYN_OK ? after.target : *out_after;
                }
            }
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result allocate_group_id(reuse_domain *domain, litryn_u32 *out_id)
{
    if (domain->next_group_id == 0 || domain->next_group_id == UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out_id = domain->next_group_id++;
    return LITRYN_OK;
}

static litryn_result
finalize_import_page(reuse_domain *domain, const litryn_authored_result *source,
                     const litryn_vector *batch_nodes, const litryn_vector *batch_groups,
                     const litryn_vector *batch_bases, const litryn_vector *batch_extents,
                     size_t first, size_t count, litryn_u32 page_id,
                     const reuse_ref *source_mapping, size_t mapping_count, reuse_import *import,
                     litryn_authored_reuse_measurement *measurement)
{
    reuse_page_builder builder;
    reuse_page *page = NULL;
    litryn_result status;
    if (count == 0)
    {
        return LITRYN_OK;
    }
    if (count > REUSE_PAGE_NODE_CAPACITY || first > batch_nodes->length ||
        count > batch_nodes->length - first || batch_groups->length != batch_nodes->length ||
        batch_bases->length != batch_nodes->length || batch_extents->length != batch_nodes->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_handle handle = ((litryn_authored_handle *)batch_nodes->data)[first + i];
        if (handle.index >= mapping_count ||
            source_mapping[handle.index] != make_ref(page_id, (litryn_u32)i))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    status = page_builder_init(&builder, domain->allocator);
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        const size_t index = first + i;
        status = convert_node(
            &builder, source, ((litryn_authored_handle *)batch_nodes->data)[index], source_mapping,
            mapping_count, ((litryn_u32 *)batch_groups->data)[index],
            ((size_t *)batch_bases->data)[index], ((size_t *)batch_extents->data)[index]);
    }
    if (status == LITRYN_OK)
    {
        status = page_builder_finish(domain, page_id, &builder, &page, measurement);
    }
    page_builder_destroy(&builder);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* Successful finalization must supply the page before staging takes ownership. */
    if (page == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_vector_append(&import->pages, &page, 1);
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_page_release(page);
        return status;
    }
    if (measurement != NULL)
    {
        ++measurement->semantic_pages_imported;
    }
    for (litryn_u32 slot = 0; status == LITRYN_OK && slot < page->node_count; ++slot)
    {
        const reuse_ref ref = make_ref(page_id, slot);
        status = litryn_vector_append(&import->nodes, &ref, 1);
    }
    for (litryn_u32 slot = 0; status == LITRYN_OK && slot < page->name_count; ++slot)
    {
        const reuse_ref ref = make_ref(page_id, slot);
        status = litryn_vector_append(&import->names, &ref, 1);
    }
    return status;
}

litryn_result litryn_reuse_import_rebuild(reuse_domain *domain,
                                          const litryn_authored_result *source,
                                          const litryn_authored_handle *handles, size_t count,
                                          const reuse_handle_ref *targets, size_t target_count,
                                          const litryn_text_transition *transition,
                                          litryn_u32 group, size_t base, size_t extent, size_t body,
                                          litryn_u32 page_id, reuse_import *import,
                                          litryn_authored_reuse_measurement *measurement)
{
    reuse_page_builder builder;
    reuse_page *page = NULL;
    if (count == 0 || count > REUSE_PAGE_NODE_CAPACITY || !transition || !transition->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const target_map map = {.pairs = targets, .pair_count = target_count};
    for (size_t i = 0; i < count; ++i)
    {
        if (target_of(&map, handles[i]) != make_ref(page_id, (litryn_u32)i))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_result status = page_builder_init(&builder, domain->allocator);
    builder.changes = transition->changes;
    builder.change_count = transition->count;
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        status =
            convert_node_with(&builder, source, handles[i], &map, group, base, extent, i == body);
    }
    if (status == LITRYN_OK)
    {
        status = page_builder_finish(domain, page_id, &builder, &page, measurement);
    }
    page_builder_destroy(&builder);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (page == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_vector_append(&import->pages, &page, 1);
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_page_release(page);
        return status;
    }
    for (litryn_u32 slot = 0; status == LITRYN_OK && slot < page->node_count; ++slot)
    {
        const reuse_ref ref = make_ref(page_id, slot);
        status = litryn_vector_append(&import->nodes, &ref, 1);
    }
    for (litryn_u32 slot = 0; status == LITRYN_OK && slot < page->name_count; ++slot)
    {
        const reuse_ref ref = make_ref(page_id, slot);
        status = litryn_vector_append(&import->names, &ref, 1);
    }
    return status;
}

litryn_result litryn_reuse_import_page_id(reuse_domain *domain, litryn_u32 *out)
{
    return allocate_page_id(domain, out);
}

litryn_result litryn_reuse_import_children(
    reuse_domain *domain, const litryn_authored_result *source, reuse_import *import,
    size_t region_start, size_t region_end, bool bodies, const reuse_root_shape *requested_shape,
    reuse_ref **out_source_mapping, litryn_authored_handle *out_document,
    litryn_authored_handle *out_content, litryn_authored_reuse_measurement *measurement)
{
    reuse_root_shape local_shape = {0};
    const reuse_root_shape *shape = requested_shape;
    litryn_authored_source_entry source_entry;
    litryn_authored_node_info content_info;
    litryn_vector batch_nodes = {0};
    litryn_vector batch_groups = {0};
    litryn_vector batch_bases = {0};
    litryn_vector batch_extents = {0};
    litryn_vector page_ids = {0};
    /* Body items of every root child, their nodes and bases, and per root item its range. */
    litryn_vector body_items = {0};
    litryn_vector body_handles = {0};
    litryn_vector body_bases = {0};
    litryn_vector body_ranges = {0};
    reuse_ref *mapping = NULL;
    unsigned char *included = NULL;
    litryn_u32 *nest = NULL; /* Per node, 1 + its body item among its root child's, or 0. */
    size_t mapping_bytes;
    size_t included_bytes;
    size_t nest_bytes = 0;
    size_t previous_end = region_start;
    litryn_result status;
    if (region_start > region_end || domain == NULL || source == NULL || import == NULL ||
        out_source_mapping == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (shape == NULL)
    {
        status = root_content_shape(source, &local_shape.document, &local_shape.content);

        local_shape.configuration = litryn_authored_handle_null();
        shape = &local_shape;
    }
    else
    {
        status = LITRYN_OK;
    }
    *out_document = shape->document;
    *out_content = shape->content;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_source(source, 0, &source_entry);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(source, *out_content, &content_info);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!multiply_size(litryn_authored_result_node_count(source), sizeof(*mapping),
                       &mapping_bytes) ||
        !multiply_size(litryn_authored_result_node_count(source), sizeof(*included),
                       &included_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status =
        litryn_allocate(domain->allocator, mapping_bytes, alignof(reuse_ref), (void **)&mapping);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_allocate(domain->allocator, included_bytes, alignof(unsigned char),
                             (void **)&included);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(domain->allocator, mapping, mapping_bytes, alignof(reuse_ref));
        return status;
    }
    memset(included, 0, included_bytes);
    for (size_t i = 0; i < litryn_authored_result_node_count(source); ++i)
    {
        mapping[i] = REUSE_REF_NONE;
    }
    if (!multiply_size(litryn_authored_result_node_count(source), sizeof(*nest), &nest_bytes))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    status = litryn_allocate(domain->allocator, nest_bytes ? nest_bytes : sizeof(*nest),
                             alignof(litryn_u32), (void **)&nest);
    if (status != LITRYN_OK)
    {
        nest = NULL;
        goto done;
    }
    if (nest_bytes)
    {
        memset(nest, 0, nest_bytes);
    }
#define INIT_BATCH(field, type) \
    do \
    { \
        status = litryn_vector_init(&(field), domain->allocator, sizeof(type), alignof(type)); \
        if (status != LITRYN_OK) \
        { \
            goto done; \
        } \
    } while (0)
    INIT_BATCH(batch_nodes, litryn_authored_handle);
    INIT_BATCH(batch_groups, litryn_u32);
    INIT_BATCH(batch_bases, size_t);
    INIT_BATCH(batch_extents, size_t);
    INIT_BATCH(page_ids, litryn_u32);
    INIT_BATCH(body_items, reuse_rope_item);
    INIT_BATCH(body_handles, litryn_authored_handle);
    INIT_BATCH(body_bases, size_t);
    status =
        litryn_vector_init(&body_ranges, domain->allocator, 2 * sizeof(size_t), alignof(size_t));
    if (status != LITRYN_OK)
    {
        goto done;
    }
#undef INIT_BATCH
    for (size_t child_index = 0; status == LITRYN_OK && child_index < content_info.child_count;
         ++child_index)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_vector subtree;
        litryn_u32 group = 0;
        litryn_u32 group_count = 1;
        reuse_rope_item item;
        litryn_authored_node_info child_info;
        status = litryn_authored_result_child(source, *out_content, child_index, &child);
        if (status == LITRYN_OK)
        {
            status = source_whole_origin(source, child, &whole);
        }
        if (status != LITRYN_OK || whole.source_entry != 0 || whole.start > region_end ||
            whole.start < previous_end || whole.length > region_end - whole.start)
        {
            break;
        }
        status = litryn_vector_init(&subtree, domain->allocator, sizeof(litryn_authored_handle),
                                    alignof(litryn_authored_handle));
        if (status != LITRYN_OK)
        {
            break;
        }
        status = collect_subtree(source, child, &subtree);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(source, child, &child_info);
        }
        /* A story's body children each become an item of the body's sequence: their subtrees'
         * nodes are marked with their place in it (nest), and counted for their groups. */
        litryn_authored_handle body = litryn_authored_handle_null();
        litryn_authored_handle after_body = litryn_authored_handle_null();
        litryn_authored_origin body_whole = {0};
        size_t body_count = 0;
        const size_t body_first = body_items.length;
        if (status == LITRYN_OK && bodies)
        {
            status = body_of(source, child, &child_info, &body, &after_body);
        }
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(body))
        {
            litryn_authored_node_info body_info;
            status = litryn_authored_result_node(source, body, &body_info);
            if (status == LITRYN_OK)
            {
                status = source_whole_origin(source, body, &body_whole);
            }
            size_t body_end = body_whole.start;
            const bool inside = status == LITRYN_OK && body_whole.source_entry == 0 &&
                                body_whole.start >= whole.start &&
                                body_whole.length <= whole.start + whole.length - body_whole.start;
            for (size_t k = 0; inside && status == LITRYN_OK && k < body_info.child_count; ++k)
            {
                litryn_authored_handle member_child;
                litryn_authored_origin child_whole;
                litryn_authored_node_info member_info;
                status = litryn_authored_result_child(source, body, k, &member_child);
                if (status == LITRYN_OK)
                {
                    status = source_whole_origin(source, member_child, &child_whole);
                }
                if (status == LITRYN_OK)
                {
                    status = litryn_authored_result_node(source, member_child, &member_info);
                }
                if (status != LITRYN_OK || child_whole.source_entry != 0 ||
                    child_whole.start < body_end ||
                    child_whole.length > body_whole.start + body_whole.length - child_whole.start ||
                    k + 1 > UINT64_MAX / domain->order_stride)
                {
                    body_count = 0;
                    break;
                }
                const reuse_rope_item nested = {
                    .child = REUSE_REF_NONE,
                    .group_count = 1,
                    .order_key = (litryn_u64)(k + 1) * domain->order_stride,
                    .gap_before = child_whole.start - body_end,
                    .extent = child_whole.length,
                    .subtree_incomplete =
                        (member_info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) != 0,
                    .subtree_issues =
                        (member_info.flags & (LITRYN_AUTHORED_NODE_HAS_ISSUES |
                                              LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0};
                status = litryn_vector_append(&body_items, &nested, 1);
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_append(&body_handles, &member_child, 1);
                }
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_append(&body_bases, &child_whole.start, 1);
                }
                body_end = child_whole.start + child_whole.length;
                body_count += status == LITRYN_OK;
            }
            if (status != LITRYN_OK || body_count != body_info.child_count)
            {
                /* Not a sequence after all (an origin out of place): the body stays inline. */
                body_items.length = body_handles.length = body_bases.length = body_first;
                body_count = 0;
            }
            if (status != LITRYN_OK)
            {
                body_count = 0;
            }
            /* The subtree is depth first: each body child's subtree follows it contiguously,
             * until the story's next entry (whose subtrees are the story's own). */
            size_t next = 0;
            litryn_u32 current = 0;
            for (size_t i = 0; status == LITRYN_OK && body_count && i < subtree.length; ++i)
            {
                const litryn_authored_handle m = ((litryn_authored_handle *)subtree.data)[i];
                if (m.index >= litryn_authored_result_node_count(source))
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                if (next < body_count &&
                    litryn_authored_handle_equal(
                        m, ((litryn_authored_handle *)body_handles.data)[body_first + next]))
                {
                    current = (litryn_u32)++next;
                }
                else if (current && litryn_authored_handle_equal(m, after_body))
                {
                    current = 0;
                }
                nest[m.index] = current;
            }
        }
        /* Groups: the root item's first, then each body item's, each a consecutive range (a
         * MISSING node has a group of its own after its item's first). */
        size_t root_missing = 0;
        for (size_t i = 0; status == LITRYN_OK && i < subtree.length; ++i)
        {
            const litryn_authored_handle member = ((litryn_authored_handle *)subtree.data)[i];
            litryn_authored_node_info member_info;
            status = litryn_authored_result_node(source, member, &member_info);
            if (status == LITRYN_OK && member_info.kind == LITRYN_AUTHORED_MISSING)
            {
                if (member.index < litryn_authored_result_node_count(source) && nest[member.index])
                {
                    ++((reuse_rope_item *)body_items.data)[body_first + nest[member.index] - 1]
                          .group_count;
                }
                else
                {
                    ++root_missing;
                }
            }
        }
        for (size_t k = 0; status == LITRYN_OK && k <= root_missing; ++k)
        {
            litryn_u32 id;
            status = allocate_group_id(domain, &id);
            if (status == LITRYN_OK && k == 0)
            {
                group = id;
            }
        }
        group_count = (litryn_u32)(root_missing + 1);
        if (status == LITRYN_OK && root_missing >= UINT32_MAX)
        {
            status = LITRYN_ERROR_LIMIT;
        }
        for (size_t k = 0; status == LITRYN_OK && k < body_count; ++k)
        {
            reuse_rope_item *nested = (reuse_rope_item *)body_items.data + body_first + k;
            for (litryn_u32 g = 0; status == LITRYN_OK && g < nested->group_count; ++g)
            {
                litryn_u32 id;
                status = allocate_group_id(domain, &id);
                if (status == LITRYN_OK && g == 0)
                {
                    nested->group = id;
                }
            }
        }
        if (status == LITRYN_OK && measurement != NULL)
        {
            metric_add(&measurement->origin_groups_created, root_missing);
            for (size_t k = 0; k < body_count; ++k)
            {
                metric_add(&measurement->origin_groups_created,
                           ((reuse_rope_item *)body_items.data)[body_first + k].group_count);
            }
        }
        /* Each member with its group and the base its origins are relative to. */
        litryn_u32 root_used = 0;
        for (size_t k = 0; k < body_count; ++k)
        {
            ((reuse_rope_item *)body_items.data)[body_first + k].body_start = 0; /* Used count. */
        }
        for (size_t i = 0; status == LITRYN_OK && i < subtree.length; ++i)
        {
            litryn_authored_handle member = ((litryn_authored_handle *)subtree.data)[i];
            litryn_authored_node_info member_info;
            if (member.index >= litryn_authored_result_node_count(source) ||
                included[member.index] != 0)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            status = litryn_authored_result_node(source, member, &member_info);
            if (status != LITRYN_OK)
            {
                break;
            }
            const bool missing = member_info.kind == LITRYN_AUTHORED_MISSING;
            litryn_u32 member_group = group;
            size_t base = whole.start;
            size_t extent = whole.length;
            const litryn_u32 at = nest[member.index];
            if (at)
            {
                reuse_rope_item *nested = (reuse_rope_item *)body_items.data + body_first + at - 1;
                member_group = nested->group + (missing ? (litryn_u32)++nested->body_start : 0u);
                base = ((size_t *)body_bases.data)[body_first + at - 1];
                extent = nested->extent;
            }
            else if (missing)
            {
                member_group = group + ++root_used;
            }
            included[member.index] = 1;
            status = litryn_vector_append(&batch_nodes, &member, 1);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&batch_groups, &member_group, 1);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&batch_bases, &base, 1);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&batch_extents, &extent, 1);
            }
        }
        for (size_t i = 0; i < subtree.length; ++i)
        {
            const litryn_authored_handle member = ((litryn_authored_handle *)subtree.data)[i];
            if (member.index < litryn_authored_result_node_count(source))
            {
                nest[member.index] = 0;
            }
        }
        for (size_t k = 0; k < body_count; ++k)
        {
            ((reuse_rope_item *)body_items.data)[body_first + k].body_start = 0;
        }
        litryn_vector_destroy(&subtree);
        if (status != LITRYN_OK)
        {
            break;
        }
        if (child_index + 1 > UINT64_MAX / domain->order_stride)
        {
            status = LITRYN_ERROR_LIMIT;
            break;
        }
        item = (reuse_rope_item){
            .child = REUSE_REF_NONE,
            .group = group,
            .group_count = group_count,
            .order_key = (litryn_u64)(child_index + 1) * domain->order_stride,
            .gap_before = whole.start - previous_end,
            .extent = whole.length,
            .body_start = body_count ? body_whole.start - whole.start : 0,
            .subtree_incomplete = (child_info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) != 0,
            .subtree_issues = (child_info.flags & (LITRYN_AUTHORED_NODE_HAS_ISSUES |
                                                   LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0,
        };
        status = litryn_vector_append(&import->items, &item, 1);
        if (status == LITRYN_OK)
        {
            const size_t range[2] = {body_first, body_count};
            status = litryn_vector_append(&body_ranges, range, 1);
        }
        if (!add_size(whole.start, whole.length, &previous_end))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
    }

    if (status == LITRYN_OK)
    {
        for (size_t first = 0; status == LITRYN_OK && first < batch_nodes.length;
             first += REUSE_PAGE_NODE_CAPACITY)
        {
            litryn_u32 page_id;
            const size_t remaining = batch_nodes.length - first;
            const size_t count =
                remaining < REUSE_PAGE_NODE_CAPACITY ? remaining : REUSE_PAGE_NODE_CAPACITY;
            status = allocate_page_id(domain, &page_id);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&page_ids, &page_id, 1);
            }
            for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
            {
                const litryn_authored_handle handle =
                    ((litryn_authored_handle *)batch_nodes.data)[first + i];
                if (handle.index >= litryn_authored_result_node_count(source) ||
                    mapping[handle.index] != REUSE_REF_NONE)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    mapping[handle.index] = make_ref(page_id, (litryn_u32)i);
                }
            }
        }
    }
    for (size_t page_index = 0, first = 0; status == LITRYN_OK && page_index < page_ids.length;
         ++page_index, first += REUSE_PAGE_NODE_CAPACITY)
    {
        const size_t remaining = batch_nodes.length - first;
        const size_t count =
            remaining < REUSE_PAGE_NODE_CAPACITY ? remaining : REUSE_PAGE_NODE_CAPACITY;
        status = finalize_import_page(
            domain, source, &batch_nodes, &batch_groups, &batch_bases, &batch_extents, first, count,
            ((litryn_u32 *)page_ids.data)[page_index], mapping,
            litryn_authored_result_node_count(source), import, measurement);
    }
    for (size_t i = 0; status == LITRYN_OK && i < content_info.child_count; ++i)
    {
        litryn_authored_handle child;
        status = litryn_authored_result_child(source, *out_content, i, &child);
        if (status == LITRYN_OK && mapping[child.index] != REUSE_REF_NONE)
        {
            ((reuse_rope_item *)import->items.data)[i].child = mapping[child.index];
        }
        else
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Each body's items name their nodes, and become its sequence, held by the root item. */
    for (size_t i = 0; status == LITRYN_OK && i < body_ranges.length; ++i)
    {
        const size_t *range = (const size_t *)body_ranges.data + 2 * i;
        reuse_rope_item *nested = (reuse_rope_item *)body_items.data + range[0];
        const litryn_authored_handle *handles =
            (const litryn_authored_handle *)body_handles.data + range[0];
        if (!range[1])
        {
            continue;
        }
        for (size_t k = 0; status == LITRYN_OK && k < range[1]; ++k)
        {
            if (handles[k].index >= litryn_authored_result_node_count(source) ||
                mapping[handles[k].index] == REUSE_REF_NONE)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                nested[k].child = mapping[handles[k].index];
            }
        }
        reuse_rope *rope = NULL;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_sequence_build(domain, nested, range[1], &rope, measurement);
        }
        if (status == LITRYN_OK)
        {
            ((reuse_rope_item *)import->items.data)[import->items.length - body_ranges.length + i]
                .body = rope;
        }
    }
    if (status == LITRYN_OK)
    {
        import->tail_gap = region_end - previous_end;
        *out_source_mapping = mapping;
        mapping = NULL;
        if (measurement != NULL)
        {
            metric_add(&measurement->origin_groups_created, content_info.child_count);
        }
    }
done:
    litryn_vector_destroy(&body_ranges);
    litryn_vector_destroy(&body_bases);
    litryn_vector_destroy(&body_handles);
    litryn_vector_destroy(&body_items);
    if (nest)
    {
        litryn_deallocate(domain->allocator, nest, nest_bytes ? nest_bytes : sizeof(*nest),
                          alignof(litryn_u32));
    }
    litryn_vector_destroy(&page_ids);
    litryn_vector_destroy(&batch_extents);
    litryn_vector_destroy(&batch_bases);
    litryn_vector_destroy(&batch_groups);
    litryn_vector_destroy(&batch_nodes);
    litryn_deallocate(domain->allocator, included, included_bytes, alignof(unsigned char));
    litryn_deallocate(domain->allocator, mapping, mapping_bytes, alignof(reuse_ref));
    return status;
}

litryn_result litryn_reuse_import_create_header_page(
    reuse_domain *domain, size_t source_length, size_t root_child_count,
    bool descendants_have_issues, reuse_ref configuration, reuse_page **out_page,
    reuse_ref *out_content, reuse_ref *out_document, litryn_authored_reuse_measurement *measurement)
{
    reuse_page_builder builder;
    reuse_node content = {0};
    reuse_node document = {0};
    reuse_origin whole = {
        .group = 0,
        .relative_start = 0,
        .length = source_length,
        .role = LITRYN_AUTHORED_ORIGIN_WHOLE,
        .occurrence = 0,
    };
    reuse_ref content_ref;
    reuse_reference body;
    litryn_u32 page_id;
    litryn_result status = allocate_page_id(domain, &page_id);
    if (status == LITRYN_OK)
    {
        status = page_builder_init(&builder, domain->allocator);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    content_ref = make_ref(page_id, 0);
    body = (reuse_reference){
        .kind = LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT,
        .target = content_ref,
    };
    content.kind = LITRYN_AUTHORED_CONTENT;
    content.flags = descendants_have_issues ? LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES : 0;
    content.payload_family = LITRYN_AUTHORED_PAYLOAD_NONE;
    content.children = (litryn_authored_range){.start = 0, .count = root_child_count};
    content.origins = (litryn_authored_range){.start = 0, .count = 1};
    document.kind = LITRYN_AUTHORED_DOCUMENT;
    document.flags = content.flags;
    document.payload_family = LITRYN_AUTHORED_PAYLOAD_DOCUMENT;
    document.children = (litryn_authored_range){.start = 0, .count = 1};
    document.references =
        (litryn_authored_range){.start = 0, .count = configuration == REUSE_REF_NONE ? 1u : 2u};
    document.payload.configuration = (litryn_authored_configuration_info){
        .declaration_count = configuration == REUSE_REF_NONE ? 0u : 1u,
        .structurally_valid = configuration != REUSE_REF_NONE};
    document.origins = (litryn_authored_range){.start = 1, .count = 1};

    status = append_u32_length(&builder.origins, &whole);
    if (status == LITRYN_OK)
    {
        status = append_u32_length(&builder.origins, &whole);
    }
    if (status == LITRYN_OK)
    {
        status = append_u32_length(&builder.children, &content_ref);
    }
    if (status == LITRYN_OK)
    {
        status = append_u32_length(&builder.references, &body);
    }
    if (status == LITRYN_OK && configuration != REUSE_REF_NONE)
    {
        const reuse_reference reference = {.kind = LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION,
                                           .target = configuration};
        status = append_u32_length(&builder.references, &reference);
    }
    if (status == LITRYN_OK)
    {
        status = append_u32_length(&builder.nodes, &content);
    }
    if (status == LITRYN_OK)
    {
        status = append_u32_length(&builder.nodes, &document);
    }
    if (status == LITRYN_OK)
    {
        status = page_builder_finish(domain, page_id, &builder, out_page, measurement);
        if (status == LITRYN_OK && measurement != NULL)
        {
            metric_add(&measurement->shell_records_created, 2);
        }
    }
    page_builder_destroy(&builder);
    if (status == LITRYN_OK)
    {
        *out_content = content_ref;
        *out_document = make_ref(page_id, 1);
    }
    return status;
}

bool litryn_authored_reuse_eligible(const litryn_authored_result *result, size_t *visited)
{
    reuse_root_shape shape;
    litryn_authored_node_info info;
    if (result == NULL || result->backend != LITRYN_AUTHORED_BACKEND_FLAT ||
        litryn_reuse_import_root_shape(result, &shape) != LITRYN_OK)
    {
        return false;
    }
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &handle);)
    {
        if (visited != NULL)
        {
            ++*visited;
        }
        if (litryn_authored_result_node(result, handle, &info) != LITRYN_OK)
        {
            return false;
        }
        if (handle.index == shape.document.index || handle.index == shape.content.index)
        {
            if (info.issue_count != 0)
            {
                return false;
            }
        }
        else if (!proof_kind_supported(info.kind))
        {
            return false;
        }
    }
    return true;
}
