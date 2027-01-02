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
    /* The item of the node being stored: what its origins are relative to and lie in. */
    litryn_u32 group;
    size_t base, extent;
    /* A kept node's, whose origins are read as the last source has them: how far the edit moves
     * them, or for one round the edit where it lies (moved_origin). */
    size_t moved;
    const reuse_opening *round;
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

/* An origin of a node round the edit after it. The edit lies between the delimiters of a Content
 * node: what ends before that node stands, what starts after it moves by its growth, and what
 * holds it grows. An insertion beside a delimiter of that node belongs to its body, so the opening
 * one stands and the closing one moves; those of a body written before the node, or after it as a
 * command's Lua is after its inputs, are told by their place as all else. */
static litryn_authored_origin origin_round(const reuse_opening *o, litryn_authored_origin origin)
{
    const size_t end = origin.start + origin.length;
    const bool opens =
        origin.role == LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER && origin.start < o->end;
    const bool closes = origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER && end > o->start;
    const bool body =
        origin.role == LITRYN_AUTHORED_ORIGIN_BODY && origin.start <= o->end && end >= o->start;
    const bool start_moves = closes || (!opens && !body && origin.start >= o->end);
    const bool end_moves = closes || body || (!opens && end >= o->end);
    origin.start += start_moves ? o->growth : 0;
    origin.length = end + (end_moves ? o->growth : 0) - origin.start;
    return origin;
}

static litryn_result builder_append_origin(reuse_page_builder *builder,
                                           litryn_authored_origin origin, litryn_u32 *out_index)
{
    reuse_origin stored;
    if (builder->round != NULL)
    {
        origin = origin_round(builder->round, origin);
    }
    origin.start += builder->moved;
    if (origin.source_entry != 0 || origin.start < builder->base ||
        origin.start - builder->base > builder->extent ||
        origin.length > builder->extent - (origin.start - builder->base) ||
        builder->origins.length >= UINT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    stored = (reuse_origin){
        .group = builder->group,
        .relative_start = origin.start - builder->base,
        .length = origin.length,
        .role = origin.role,
        .occurrence = origin.occurrence,
    };
    *out_index = (litryn_u32)builder->origins.length;
    return append_u32_length(&builder->origins, &stored);
}

static litryn_result builder_append_name(reuse_page_builder *builder,
                                         const litryn_authored_result *source,
                                         litryn_authored_name source_name, litryn_u32 *out_name)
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
            status = builder_append_origin(builder, origin, &origin_index);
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

static const litryn_authored_result *import_source(const reuse_import *import, litryn_u32 number)
{
    return ((const reuse_import_source *)import->sources.data)[number].result;
}

/* Node `at` of an import stored in the page being built: its children and entries are the nodes
 * after it (reuse_import_node.end), or its children a body's items. */
static litryn_result convert_node(reuse_page_builder *builder, const reuse_import *import,
                                  size_t at)
{
    const reuse_import_node *n = import_node(import, at);
    const litryn_authored_result *source = import_source(import, n->source);
    const litryn_authored_handle source_handle = n->handle;
    const reuse_import_item *item = import_item(import, n->item);
    litryn_authored_node_info info;
    reuse_node node = {0};
    size_t next = at + 1;
    litryn_result status = litryn_authored_result_node(source, source_handle, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    builder->group = item->group;
    builder->base = item->base;
    builder->extent = item->extent;
    builder->moved = n->moved;
    builder->round = n->round ? import->opening : NULL;
    node.kind = info.kind;
    node.flags = n->flags;
    node.payload_family = litryn_authored_payload_family_for_kind(info.kind);
    node.made = import->number;
    if (n->kept)
    {
        reuse_view *view;
        reuse_node *was;
        status =
            litryn_reuse_query_public_to_node_ref(source->reuse, source_handle, NULL, &view, &was);
        if (status != LITRYN_OK)
        {
            return status;
        }
        node.made = was->made;
    }
    node.children = (litryn_authored_range){
        .start = n->body != 0 ? REUSE_BODY_CHILDREN : builder->children.length,
        .count = n->body != 0 ? n->body : n->children,
    };
    node.entries = (litryn_authored_range){
        .start = builder->entries.length,
        .count = info.entry_count,
    };
    node.references = (litryn_authored_range){.start = builder->references.length, .count = 0};
    node.origins = (litryn_authored_range){
        .start = builder->origins.length,
        .count = info.origin_count,
    };
    node.issues = (litryn_authored_range){
        .start = builder->issues.length,
        .count = info.issue_count,
    };
    for (size_t i = 0; status == LITRYN_OK && i < n->children; ++i)
    {
        const reuse_ref ref = import_ref(import, next);
        status = n->body != 0 ? LITRYN_OK : append_u32_length(&builder->children, &ref);
        next = import_node(import, next)->end;
    }
    for (size_t i = 0; status == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry source_entry;
        status = litryn_authored_result_entry(source, source_handle, i, &source_entry);
        const reuse_entry entry = {.kind = source_entry.kind, .target = import_ref(import, next)};
        status = status == LITRYN_OK ? append_u32_length(&builder->entries, &entry) : status;
        next = import_node(import, next)->end;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        litryn_u32 ignored;
        status = litryn_authored_result_origin(source, source_handle, i, &origin);
        if (status == LITRYN_OK)
        {
            status = builder_append_origin(builder, origin, &ignored);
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
            status = builder_append_origin(builder, source_issue.origin, &issue.origin);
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
                    status = builder_append_origin(builder, primary, &fragment.primary_origin);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                fragment.secondary_origin = LITRYN_AUTHORED_INDEX_NONE;
                if (has_secondary)
                {
                    status = builder_append_origin(builder, secondary, &fragment.secondary_origin);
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
                status = builder_append_name(builder, source, info_value.name,
                                             &node.payload.construct.name);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            node.payload.construct.core_form = info_value.core_form;
            break;
        }
        case LITRYN_AUTHORED_PAYLOAD_BINDING:
        case LITRYN_AUTHORED_PAYLOAD_NAMED:
        {
            litryn_authored_name name;
            status = litryn_authored_result_name(source, source_handle, &name);
            if (status == LITRYN_OK)
            {
                status = builder_append_name(builder, source, name, &node.payload.named.name);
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

const reuse_import_run *litryn_reuse_import_runs(const reuse_import *import, size_t at,
                                                 size_t *count)
{
    const reuse_import_run *runs = import->runs.data;
    size_t low = 0;
    size_t high = import->runs.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = runs[middle].node < at ? middle + 1 : low;
        high = runs[middle].node < at ? high : middle;
    }
    *count = 0;
    while (low + *count < import->runs.length && runs[low + *count].node == at)
    {
        ++*count;
    }
    return *count == 0 ? NULL : runs + low;
}

/* Whether a made body is one of the last result's, going on. */
static bool goes_on(const reuse_import *import, const reuse_import_body *body)
{
    return import->last != NULL && body_get(import->last->reuse, body->id) != NULL;
}

/* `count` numbers of a counter that never gives one twice, from *out. */
litryn_result litryn_reuse_import_take_id(litryn_u32 *counter, size_t count, litryn_u32 *out)
{
    if (*counter == 0 || count >= UINT32_MAX - *counter)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = *counter;
    *counter += (litryn_u32)count;
    return LITRYN_OK;
}

litryn_result litryn_reuse_import_init(reuse_import *import, reuse_domain *domain,
                                       const litryn_authored_result *last)
{
    const litryn_allocator allocator = domain->allocator;
    *import = (reuse_import){.domain = domain, .last = last};
    litryn_result status = litryn_reuse_import_take_id(&domain->next_import, 1, &import->number);
#define INIT_IMPORT(field, type) \
    if (status == LITRYN_OK) \
    status = litryn_vector_init(&import->field, allocator, sizeof(type), alignof(type))
    INIT_IMPORT(sources, reuse_import_source);
    INIT_IMPORT(nodes, reuse_import_node);
    INIT_IMPORT(items, reuse_import_item);
    INIT_IMPORT(runs, reuse_import_run);
    INIT_IMPORT(taken, reuse_taken);
    INIT_IMPORT(bodies, reuse_import_body);
    INIT_IMPORT(pages, reuse_page *);
#undef INIT_IMPORT
    return status;
}

void litryn_reuse_import_destroy(reuse_import *import)
{
    for (size_t i = 0; i < import->pages.length; ++i)
    {
        litryn_reuse_store_page_release(((reuse_page **)import->pages.data)[i]);
    }
    for (size_t i = 0; i < import->bodies.length; ++i)
    {
        litryn_reuse_store_body_release(((reuse_import_body *)import->bodies.data)[i].body);
    }
    litryn_vector_destroy(&import->pages);
    litryn_vector_destroy(&import->bodies);
    litryn_vector_destroy(&import->taken);
    litryn_vector_destroy(&import->runs);
    litryn_vector_destroy(&import->items);
    litryn_vector_destroy(&import->nodes);
    litryn_vector_destroy(&import->sources);
    *import = (reuse_import){0};
}

litryn_result litryn_reuse_import_root_shape(const litryn_authored_result *source,
                                             reuse_root_shape *out)
{
    reuse_root_shape shape = {0};
    litryn_authored_node_info info;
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
    /* The document's own issues are its declarations' (litryn_reuse_import_create_header_page);
     * one the parser found at the file's root has no item to stand in. */
    for (size_t i = 0; i < info.issue_count; ++i)
    {
        litryn_authored_issue issue;
        status = litryn_authored_result_issue(source, shape.document, i, &issue);
        if (status != LITRYN_OK || issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING)
        {
            return status == LITRYN_OK ? LITRYN_ERROR_LIMIT : status;
        }
    }
    status = litryn_authored_result_root_content(source, &shape.content);
    *out = shape;
    return status;
}

/* A node still to be read: where it is, its parent's place (its own for an item's), and for a
 * kept one how far it moves, or that it may hold the edit. */
typedef struct pending_node
{
    litryn_authored_handle handle;
    litryn_u32 source;
    litryn_u32 parent;
    size_t moved;
    bool round;
    bool entry; /* Of its parent, and no child. */
} pending_node;

#define OWN_PARENT UINT32_MAX

static litryn_result push_children(litryn_vector *stack, const litryn_authored_result *result,
                                   pending_node child, size_t first, size_t end)
{
    litryn_authored_handle owner = child.handle;
    litryn_result status = LITRYN_OK;
    for (size_t i = end; status == LITRYN_OK && i-- > first;)
    {
        status = litryn_authored_result_child(result, owner, i, &child.handle);
        status = status == LITRYN_OK ? litryn_vector_append(stack, &child, 1) : status;
    }
    return status;
}

/* The children of the Content node the edit lies in, last first: the last result's outside the
 * spans, each moved by the spans before it, and the lowerings' in their place. */
static litryn_result push_opened(reuse_import *import, litryn_vector *stack, pending_node child,
                                 size_t count, size_t *children)
{
    const reuse_opening *o = import->opening;
    size_t end = count;
    child.moved = o->growth;
    child.round = false;
    litryn_result status = LITRYN_OK;
    *children = count;
    for (size_t k = o->span_count; status == LITRYN_OK && k-- > 0;)
    {
        const reuse_opened_span *span = &o->spans[k];
        status = push_children(stack, import->last, child, span->first + span->count, end);
        end = span->first;
        child.moved = span->before;
        const pending_node made = {
            .handle = span->content, .source = span->source, .parent = child.parent};
        if (status == LITRYN_OK)
        {
            status = push_children(stack, import_source(import, span->source), made,
                                   span->made_first, span->made_first + span->made);
        }
        *children += span->made - span->count;
    }
    return status == LITRYN_OK ? push_children(stack, import->last, child, 0, end) : status;
}

/* What a node says for itself, without what the nodes in it give it: of its own parts one is
 * missing where the parser says so in an issue of the node's own. */
static litryn_result own_flags(const litryn_authored_result *result, litryn_authored_handle node,
                               const litryn_authored_node_info *info, litryn_u32 *out)
{
    litryn_result status = LITRYN_OK;
    bool missing = false;
    for (size_t i = 0; status == LITRYN_OK && !missing && i < info->issue_count; ++i)
    {
        litryn_authored_issue issue;
        status = litryn_authored_result_issue(result, node, i, &issue);
        missing = status == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
                  (issue.code == LITRYN_SYNTAX_DIAG_MISSING ||
                   issue.code == LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL);
    }
    *out = info->flags & ~(LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                           (missing ? 0 : LITRYN_AUTHORED_NODE_INCOMPLETE));
    return status;
}

/* What lowered node `holder`, node `at` of the import, takes over from the last result, and in
 * *flags what that gives it. */
static litryn_result read_runs(reuse_import *import, const reuse_import_source *source,
                               litryn_authored_handle holder, size_t at, litryn_u32 *flags)
{
    size_t count;
    const litryn_authored_taken *taken =
        litryn_authored_reuse_taken(source->taken, source->taken_count, holder, &count);
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < count; ++k)
    {
        const litryn_authored_taken *t = &taken[k];
        reuse_import_run run = {
            .node = at, .at = t->at, .first = t->first, .count = t->count, .made = SIZE_MAX};
        litryn_authored_child_span first = {0};
        litryn_authored_child_span last = {0};
        const reuse_rope *items = NULL;
        status = litryn_reuse_query_body(import->last->reuse, t->was, &run.body);
        if (status == LITRYN_OK)
        {
            items = run.body == 0 ? NULL : body_items(import->last->reuse, run.body);
            status = items == NULL || t->count == 0 || t->first >= items->item_count ||
                             t->count > items->item_count - t->first
                         ? LITRYN_ERROR_INVALID_ARGUMENT
                         : litryn_authored_reuse_child_span(import->last, t->was, t->first, &first);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_authored_reuse_child_span(import->last, t->was, t->first + t->count - 1,
                                                      &last);
        }
        if (status == LITRYN_OK)
        {
            run.start = first.start + t->moved;
            run.end = last.end + t->moved;
            *flags |= litryn_reuse_sequence_above(items, t->first, t->first + t->count);
            status = litryn_vector_append(&import->runs, &run, 1);
        }
    }
    return status;
}

/* Item `item`'s nodes in document order from `first` down, those of the bodies the last result
 * holds inside it left where they are, and those a node takes over from it as well. */
static litryn_result read_item(reuse_import *import, pending_node first, litryn_u32 item)
{
    const reuse_opening *o = import->opening;
    litryn_vector stack = {0};
    litryn_result status = litryn_vector_init(&stack, import->domain->allocator,
                                              sizeof(pending_node), alignof(pending_node));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&stack, &first, 1);
    }
    while (status == LITRYN_OK && stack.length != 0)
    {
        pending_node p = ((const pending_node *)stack.data)[--stack.length];
        const litryn_authored_result *result = import_source(import, p.source);
        litryn_authored_node_info info;
        const size_t at = import->nodes.length;
        status = litryn_authored_result_node(result, p.handle, &info);
        if (status == LITRYN_OK && (info.kind == LITRYN_AUTHORED_DOCUMENT ||
                                    info.reference_count != 0 || at >= OWN_PARENT))
        {
            status = LITRYN_ERROR_LIMIT;
        }
        if (status == LITRYN_OK && o != NULL && p.round)
        {
            size_t start = 0;
            size_t end = 0;
            status = litryn_reuse_query_bytes(result, p.handle, &start, &end);
            p.round = start <= o->start && end >= o->end;
            p.moved = !p.round && start >= o->end ? o->growth : 0;
        }
        const bool kept = o != NULL && p.source == o->source;
        const bool opened = kept && litryn_authored_handle_equal(p.handle, o->content);
        const bool holds = may_hold_body(info.kind) && info.entry_count == 0;
        litryn_u32 body = 0;
        if (status == LITRYN_OK && kept && holds)
        {
            status = litryn_reuse_query_body(import->last->reuse, p.handle, &body);
            /* A body left with no item is none: its node holds what the spans leave of it. */
            body = opened && o->span_count != 0 ? 0 : body;
        }
        if (status == LITRYN_OK && p.round)
        {
            status = own_flags(result, p.handle, &info, &info.flags);
        }
        if (status == LITRYN_OK && !kept && holds)
        {
            status = read_runs(import, (const reuse_import_source *)import->sources.data + p.source,
                               p.handle, at, &info.flags);
        }
        reuse_import_node node = {.handle = p.handle,
                                  .source = p.source,
                                  .parent = p.parent == OWN_PARENT ? (litryn_u32)at : p.parent,
                                  .end = (litryn_u32)at + 1,
                                  .own = 1,
                                  .item = item,
                                  .body = body,
                                  .flags = info.flags,
                                  .moved = p.moved,
                                  .holds = holds,
                                  .entry = p.entry,
                                  .kept = kept,
                                  .round = p.round};
        const pending_node inner = {.source = p.source,
                                    .parent = (litryn_u32)at,
                                    .handle = p.handle,
                                    .moved = p.moved,
                                    .round = p.round};
        for (size_t i = info.entry_count; status == LITRYN_OK && i-- > 0;)
        {
            litryn_authored_entry entry;
            pending_node target = inner;
            status = litryn_authored_result_entry(result, p.handle, i, &entry);
            target.handle = entry.target;
            target.entry = true;
            status = status == LITRYN_OK ? litryn_vector_append(&stack, &target, 1) : status;
        }
        size_t children = body != 0 ? 0 : info.child_count;
        if (status == LITRYN_OK && body == 0)
        {
            status = opened ? push_opened(import, &stack, inner, info.child_count, &children)
                            : push_children(&stack, result, inner, 0, info.child_count);
        }
        node.children = (litryn_u32)children;
        status = status == LITRYN_OK ? litryn_vector_append(&import->nodes, &node, 1) : status;
    }
    litryn_vector_destroy(&stack);
    return status;
}

litryn_result litryn_reuse_import_source(reuse_import *import, reuse_import_source source,
                                         litryn_u32 *out)
{
    *out = (litryn_u32)import->sources.length;
    return import->sources.length >= UINT32_MAX
               ? LITRYN_ERROR_LIMIT
               : litryn_vector_append(&import->sources, &source, 1);
}

litryn_result litryn_reuse_import_lowered(reuse_import *import, litryn_u32 number,
                                          litryn_authored_handle content, size_t first,
                                          size_t count)
{
    const litryn_authored_result *source = import_source(import, number);
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        reuse_import_item item = {.node = import->nodes.length};
        pending_node root = {.source = number, .parent = OWN_PARENT};
        size_t end = 0;
        status = litryn_authored_result_child(source, content, first + i, &root.handle);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_bytes(source, root.handle, &item.base, &end);
            item.extent = end - item.base;
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&import->items, &item, 1);
        }
        const size_t runs = import->runs.length;
        if (status == LITRYN_OK)
        {
            status = read_item(import, root, (litryn_u32)import->items.length - 1);
        }
        if (status == LITRYN_OK && import->runs.length != runs)
        {
            (void)litryn_reuse_import_state(import, 0);
        }
    }
    return status;
}

litryn_result litryn_reuse_import_again(reuse_import *import, const reuse_opening *opening,
                                        litryn_authored_handle root, litryn_u32 group, size_t base,
                                        size_t extent)
{
    const pending_node first = {
        .handle = root, .source = opening->source, .parent = OWN_PARENT, .round = true};
    const reuse_import_item item = {.node = import->nodes.length,
                                    .group = group,
                                    .base = base,
                                    .extent = extent + opening->growth};
    import->opening = opening;
    litryn_result status = litryn_vector_append(&import->items, &item, 1);
    if (status == LITRYN_OK)
    {
        status = read_item(import, first, (litryn_u32)import->items.length - 1);
    }
    return status;
}

litryn_u32 litryn_reuse_import_state(reuse_import *import, litryn_u32 held)
{
    reuse_import_node *nodes = import->nodes.data;
    const size_t first = import_item(import, import->items.length - 1)->node;
    for (size_t at = import->nodes.length; at-- > first;)
    {
        /* The innermost of those round the edit is the last of them in document order. */
        if (nodes[at].round)
        {
            nodes[at].flags |= held;
            held = 0;
        }
        if (at != first)
        {
            nodes[nodes[at].parent].flags |=
                litryn_authored_flags_above(nodes[at].flags, nodes[at].entry);
        }
    }
    return litryn_authored_flags_above(nodes[first].flags, false);
}

/* The bytes of node `at` after the edit. */
static litryn_result bytes_after(const reuse_import *import, size_t at, size_t *start, size_t *end)
{
    const reuse_import_node *n = import_node(import, at);
    const litryn_result status =
        litryn_reuse_query_bytes(import_source(import, n->source), n->handle, start, end);
    *start += n->moved;
    *end += n->moved + (n->round ? import->opening->growth : 0);
    return status;
}

/* The children of node `at` made the items of a body of their own, with the import's runs
 * [run, run + runs), each as long as its bytes and after the one before. Children out of order stay
 * the node's, which then takes over none. */
static litryn_result make_body(reuse_import *import, size_t at, size_t run, size_t runs)
{
    reuse_import_node *nodes = import->nodes.data;
    const size_t mark = import->items.length;
    const reuse_import_run *next = (const reuse_import_run *)import->runs.data + run;
    const reuse_import_run *const last = next + runs;
    reuse_import_body body = {
        .node = at, .first = mark, .count = nodes[at].children, .run = run, .runs = runs};
    size_t from = 0;
    size_t end = 0;
    litryn_result status = bytes_after(import, at, &from, &end);
    size_t child = at + 1;
    bool ordered = true;
    for (size_t i = 0; status == LITRYN_OK && ordered && i <= body.count; ++i)
    {
        for (; next != last && next->at == i; ++next)
        {
            ordered = ordered && next->start >= from && next->end >= next->start;
            from = next->end;
        }
        if (i == body.count)
        {
            ordered = ordered && next == last && from <= end;
            break;
        }
        reuse_import_item item = {.node = child};
        size_t stop = 0;
        status = bytes_after(import, child, &item.base, &stop);
        ordered = ordered && item.base >= from && stop >= item.base && stop <= end;
        item.extent = stop - item.base;
        from = stop;
        child = nodes[child].end;
        status = status == LITRYN_OK ? litryn_vector_append(&import->items, &item, 1) : status;
    }
    if (status == LITRYN_OK && !ordered)
    {
        import->items.length = mark;
        return runs == 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && import->items.length >= UINT32_MAX)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&import->bodies, &body, 1);
    }
    child = at + 1;
    for (size_t i = 0; status == LITRYN_OK && i < body.count; ++i, child = nodes[child].end)
    {
        nodes[child].item = (litryn_u32)(mark + i);
    }
    if (status == LITRYN_OK)
    {
        nodes[at].own = 1;
    }
    return status;
}

/* Which nodes hold their children in a body: those that would leave their item more than
 * LITRYN_REUSE_ITEM_NODES nodes to make again with every edit in it, and those that take some over,
 * from the innermost out. */
static litryn_result make_bodies(reuse_import *import)
{
    reuse_import_node *nodes = import->nodes.data;
    litryn_result status = LITRYN_OK;
    for (size_t at = import->nodes.length; at-- > 0;)
    {
        reuse_import_node *n = &nodes[at];
        reuse_import_node *parent = &nodes[n->parent];
        if (status == LITRYN_OK && n->parent != at && parent->end < n->end)
        {
            parent->end = n->end;
        }
    }
    size_t run = import->runs.length;
    for (size_t at = import->nodes.length; status == LITRYN_OK && at-- > 0;)
    {
        reuse_import_node *n = &nodes[at];
        const size_t past = run;
        while (run != 0 && ((const reuse_import_run *)import->runs.data)[run - 1].node == at)
        {
            --run;
        }
        if (run != past ||
            (n->holds && n->body == 0 && n->children != 0 && n->own > LITRYN_REUSE_ITEM_NODES))
        {
            status = make_body(import, at, run, past - run);
        }
        if (n->parent != at)
        {
            nodes[n->parent].own += n->own;
        }
    }
    return status;
}

static int compare_taken(const void *left, const void *right)
{
    const reuse_taken *a = left;
    const reuse_taken *b = right;
    if (a->body != b->body)
    {
        return a->body < b->body ? -1 : 1;
    }
    return a->first < b->first ? -1 : a->first > b->first;
}

/* Every made body's number: one of the last result's where it goes on, for that keeps its other
 * items where they are, else a new one. */
static litryn_result number_bodies(reuse_import *import)
{
    reuse_import_run *runs = import->runs.data;
    reuse_import_body *bodies = import->bodies.data;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < import->bodies.length; ++i)
    {
        size_t largest = bodies[i].run;
        for (size_t k = largest; k < bodies[i].run + bodies[i].runs; ++k)
        {
            largest = runs[k].count > runs[largest].count ? k : largest;
        }
        if (bodies[i].runs != 0)
        {
            runs[largest].made = i;
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->runs.length; ++i)
    {
        const reuse_taken taken = {
            .body = runs[i].body, .first = runs[i].first, .count = runs[i].count, .run = i};
        status = litryn_vector_append(&import->taken, &taken, 1);
    }
    reuse_taken *taken = import->taken.data;
    if (status == LITRYN_OK && import->taken.length != 0)
    {
        qsort(taken, import->taken.length, sizeof(*taken), compare_taken);
    }
    for (size_t first = 0, end = 0; status == LITRYN_OK && first < import->taken.length;
         first = end)
    {
        size_t largest = SIZE_MAX;
        for (; end < import->taken.length && taken[end].body == taken[first].body; ++end)
        {
            if (end != first && taken[end].first - taken[end - 1].first < taken[end - 1].count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* One item at two places. */
            }
            largest = runs[taken[end].run].made != SIZE_MAX &&
                              (largest == SIZE_MAX || taken[end].count > taken[largest].count)
                          ? end
                          : largest;
        }
        if (largest != SIZE_MAX)
        {
            taken[largest].stays = true;
            bodies[runs[taken[largest].run].made].id = taken[largest].body;
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->bodies.length; ++i)
    {
        if (bodies[i].id == 0)
        {
            status = litryn_reuse_import_take_id(&import->domain->next_body_id, 1, &bodies[i].id);
        }
        ((reuse_import_node *)import->nodes.data)[bodies[i].node].body = bodies[i].id;
    }
    return status;
}

/* Items [child, child_end) made for a body and runs [run, run_end) round them, in order, for a
 * sequence whose last item before them ends at byte *from: *from is then where they end. */
static litryn_result append_items(const reuse_import *import, const reuse_import_body *body,
                                  size_t child, size_t child_end, size_t run, size_t run_end,
                                  size_t *from, litryn_vector *out)
{
    litryn_result status = LITRYN_OK;
    while (status == LITRYN_OK && (child < child_end || run < run_end))
    {
        const reuse_import_run *next =
            run < run_end ? (const reuse_import_run *)import->runs.data + run : NULL;
        reuse_rope_item item;
        if (next == NULL || next->at != child)
        {
            status = child < child_end
                         ? litryn_reuse_import_rope_item(import, body->first + child, *from, &item)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
            if (status == LITRYN_OK)
            {
                *from += item.gap_before + item.extent;
                status = litryn_vector_append(out, &item, 1);
            }
            ++child;
            continue;
        }
        reuse_rope_cursor cursor;
        status = litryn_reuse_sequence_cursor_init(body_items(import->last->reuse, next->body),
                                                   next->first, &cursor);
        for (size_t i = 0; status == LITRYN_OK && i < next->count; ++i)
        {
            status = litryn_reuse_sequence_cursor_next(&cursor, &item);
            item.gap_before = i == 0 ? next->start - *from : item.gap_before;
            status = status == LITRYN_OK ? litryn_vector_append(out, &item, 1) : status;
        }
        *from = next->end;
        ++run;
    }
    return status;
}

/* A new body's sequence, its items in order from the start of the node that holds it. */
static litryn_result build_body(reuse_import *import, reuse_import_body *body,
                                litryn_authored_reuse_measurement *measurement)
{
    reuse_domain *domain = import->domain;
    const reuse_import_item *held = import_item(import, import_node(import, body->node)->item);
    litryn_vector items = {0};
    reuse_rope *rope = NULL;
    size_t from = 0;
    size_t end = 0;
    litryn_result status = bytes_after(import, body->node, &from, &end);
    const size_t start = from - held->base;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&items, domain->allocator, sizeof(reuse_rope_item),
                                    alignof(reuse_rope_item));
    }
    if (status == LITRYN_OK)
    {
        status = append_items(import, body, 0, body->count, body->run, body->run + body->runs,
                              &from, &items);
    }
    if (status == LITRYN_OK && items.length >= UINT64_MAX / domain->order_stride)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; status == LITRYN_OK && i < items.length; ++i)
    {
        ((reuse_rope_item *)items.data)[i].order_key = (litryn_u64)(i + 1) * domain->order_stride;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_sequence_build(domain, items.data, items.length, &rope, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_body_create(domain, rope, import_ref(import, body->node),
                                                held->group, start, &body->body);
    }
    litryn_reuse_sequence_release(rope);
    litryn_vector_destroy(&items);
    return status;
}

litryn_result litryn_reuse_import_rope_item(const reuse_import *import, size_t index, size_t from,
                                            reuse_rope_item *out)
{
    const reuse_import_item *item = import_item(import, index);
    const reuse_import_node *node = import_node(import, item->node);
    if (item->base < from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (reuse_rope_item){.child = import_ref(import, item->node),
                             .gap_before = item->base - from,
                             .extent = item->extent,
                             .group = item->group,
                             .above = litryn_reuse_query_above(import_source(import, node->source),
                                                               node->handle, node->flags)};
    return LITRYN_OK;
}

/* The page of nodes [first, first + count), each node's name kept with it. */
static litryn_result import_page(reuse_import *import, size_t first, size_t count,
                                 litryn_authored_reuse_measurement *measurement)
{
    reuse_import_node *nodes = import->nodes.data;
    reuse_page_builder builder;
    reuse_page *page = NULL;
    litryn_result status = page_builder_init(&builder, import->domain->allocator);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = first; status == LITRYN_OK && i < first + count; ++i)
    {
        const size_t names = builder.names.length;
        status = convert_node(&builder, import, i);
        nodes[i].name =
            builder.names.length == names ? LITRYN_AUTHORED_INDEX_NONE : (litryn_u32)names;
    }
    if (status == LITRYN_OK)
    {
        status = page_builder_finish(import->domain, ref_page(import_ref(import, first)), &builder,
                                     &page, measurement);
    }
    page_builder_destroy(&builder);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&import->pages, &page, 1);
        if (status != LITRYN_OK)
        {
            litryn_reuse_store_page_release(page);
        }
    }
    if (status == LITRYN_OK && measurement != NULL)
    {
        ++measurement->semantic_pages_imported;
    }
    return status;
}

litryn_result litryn_reuse_import_finish(reuse_import *import,
                                         litryn_authored_reuse_measurement *measurement)
{
    const size_t count = import->nodes.length;
    const size_t pages = count / REUSE_PAGE_NODE_CAPACITY + (count % REUSE_PAGE_NODE_CAPACITY != 0);
    litryn_result status = make_bodies(import);
    status = status == LITRYN_OK ? number_bodies(import) : status;
    if (status == LITRYN_OK && pages != 0)
    {
        status =
            litryn_reuse_import_take_id(&import->domain->next_page_id, pages, &import->first_page);
    }
    /* Each node in its item, the one of its parent but for an item's own first; an item made
     * where none stood has a group of its own. */
    reuse_import_node *nodes = import->nodes.data;
    reuse_import_item *items = import->items.data;
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        reuse_import_node *n = &nodes[i];
        if (items[n->item].node != i)
        {
            n->item = nodes[n->parent].item;
        }
        else if (items[n->item].group == 0)
        {
            status = litryn_reuse_import_take_id(&import->domain->next_group_id, 1,
                                                 &items[n->item].group);
            if (measurement != NULL)
            {
                metric_add(&measurement->origin_groups_created, 1);
            }
        }
    }
    for (size_t first = 0; status == LITRYN_OK && first < count; first += REUSE_PAGE_NODE_CAPACITY)
    {
        const size_t left = count - first;
        status = import_page(import, first,
                             left < REUSE_PAGE_NODE_CAPACITY ? left : REUSE_PAGE_NODE_CAPACITY,
                             measurement);
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->bodies.length; ++i)
    {
        reuse_import_body *body = (reuse_import_body *)import->bodies.data + i;
        status = goes_on(import, body) ? LITRYN_OK : build_body(import, body, measurement);
    }
    return status;
}

/* The last result's body that made one `body` goes on from: what stands between the runs it has of
 * it, before the first and after the last is replaced, from the end on, so that each of them is
 * found where it was. */
static litryn_result store_on(const reuse_import *import, const reuse_import_body *body,
                              litryn_authored_reuse_result *reuse,
                              litryn_authored_reuse_measurement *measurement)
{
    const reuse_import_run *runs = import->runs.data;
    const reuse_import_item *held = import_item(import, import_node(import, body->node)->item);
    const reuse_rope *stood = body_items(reuse, body->id);
    const size_t total = stood == NULL ? 0 : stood->item_count;
    size_t start = 0;
    size_t end = 0;
    litryn_vector items;
    litryn_result status = litryn_vector_init(&items, import->domain->allocator,
                                              sizeof(reuse_rope_item), alignof(reuse_rope_item));
    if (status == LITRYN_OK)
    {
        status = bytes_after(import, body->node, &start, &end);
    }
    const reuse_import_run *next = NULL; /* The body's own run after what is replaced. */
    for (size_t past = body->run + body->runs; status == LITRYN_OK && past != SIZE_MAX;)
    {
        size_t first = past;
        while (first != body->run && runs[first - 1].body != body->id)
        {
            --first;
        }
        const reuse_import_run *before = first == body->run ? NULL : &runs[first - 1];
        const size_t index = before == NULL ? 0 : before->first + before->count;
        const size_t stop = next == NULL ? total : next->first;
        size_t from = before == NULL ? start : before->end;
        litryn_vector_clear(&items);
        status = index > stop ? LITRYN_ERROR_INVALID_ARGUMENT
                              : append_items(import, body, before == NULL ? 0 : before->at,
                                             next == NULL ? body->count : next->at, first, past,
                                             &from, &items);
        const size_t gap = next == NULL ? 0 : next->start - from;
        bool stands = index == stop && items.length == 0;
        if (status == LITRYN_OK && stands && next != NULL)
        {
            reuse_rope_item item;
            status = litryn_reuse_sequence_get(body_items(reuse, body->id), stop, &item, NULL);
            stands = status == LITRYN_OK && item.gap_before == gap;
        }
        if (status == LITRYN_OK && !stands)
        {
            status =
                litryn_reuse_store_splice(reuse, body->id, index, stop - index, items.data,
                                          items.length, next == NULL ? NULL : &gap, measurement);
        }
        next = before;
        past = before == NULL ? SIZE_MAX : first - 1;
    }
    litryn_vector_destroy(&items);
    return status == LITRYN_OK
               ? litryn_reuse_store_body_set(reuse, body->id, body_get(reuse, body->id)->items,
                                             import_ref(import, body->node), held->group,
                                             start - held->base)
               : status;
}

litryn_result litryn_reuse_import_store(const reuse_import *import,
                                        litryn_authored_reuse_result *reuse,
                                        litryn_authored_reuse_measurement *measurement)
{
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < import->pages.length; ++i)
    {
        status = litryn_reuse_store_catalog_add_page(reuse, ((reuse_page **)import->pages.data)[i],
                                                     measurement);
    }
    /* The new bodies, and then those that go on, which leave what a new one took where it is. */
    const reuse_import_body *bodies = import->bodies.data;
    for (size_t i = 0; status == LITRYN_OK && i < import->bodies.length; ++i)
    {
        status = bodies[i].body == NULL ? LITRYN_OK
                                        : litryn_reuse_store_body_add(reuse, bodies[i].id,
                                                                      bodies[i].body, measurement);
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->bodies.length; ++i)
    {
        status =
            bodies[i].body != NULL ? LITRYN_OK : store_on(import, &bodies[i], reuse, measurement);
    }
    /* The bodies the last result holds inside an item made again, where the nodes that hold them
     * stand now. */
    for (size_t i = 0; status == LITRYN_OK && import->opening != NULL && i < import->nodes.length;
         ++i)
    {
        const reuse_import_node *n = import_node(import, i);
        const reuse_body *held = n->kept && n->body != 0 ? body_get(reuse, n->body) : NULL;
        const reuse_import_item *item = import_item(import, n->item);
        size_t start = 0;
        size_t end = 0;
        if (held == NULL)
        {
            continue;
        }
        status = bytes_after(import, i, &start, &end);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_store_body_set(reuse, n->body, held->items, import_ref(import, i),
                                                 item->group, start - item->base);
        }
    }
    return status;
}

/* The page of a node the import made, or of one the staged result holds; NULL for no such node. */
static reuse_page *page_of(const reuse_import *import, const litryn_authored_reuse_result *reuse,
                           reuse_ref node)
{
    const litryn_u32 made = ref_page(node) - import->first_page;
    if (made < import->pages.length)
    {
        return ((reuse_page *const *)import->pages.data)[made];
    }
    const reuse_view *view = catalog_get(reuse, ref_page(node));
    return view ? view->page : NULL;
}

/* The \document declarations among the items of `run`, a run of the main file: one configures the
 * document, and of more each after the first is the conflict, at its own bytes. */
static litryn_result append_declarations(reuse_page_builder *builder, const reuse_import *import,
                                         const litryn_authored_reuse_result *reuse,
                                         const reuse_run *run, reuse_node *document)
{
    litryn_authored_configuration_info *configuration = &document->payload.configuration;
    const reuse_rope *items = body_items(reuse, run->body);
    litryn_result status = LITRYN_OK;
    size_t at = run->first;
    while (status == LITRYN_OK &&
           (at = litryn_reuse_sequence_document(items, at)) < run->first + run->count)
    {
        reuse_rope_item item;
        status = litryn_reuse_sequence_get(items, at++, &item, NULL);
        if (status != LITRYN_OK)
        {
            break;
        }
        reuse_page *page = page_of(import, reuse, item.child);
        if (!page)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const reuse_node *node = &page_nodes(page)[ref_slot(item.child)];
        const reuse_reference reference = {.kind = LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION,
                                           .target = item.child};
        status = append_u32_length(&builder->references, &reference);
        configuration->structurally_valid =
            ++configuration->declaration_count == 1 && node->flags == 0;
        if (status == LITRYN_OK && configuration->declaration_count > 1)
        {
            const reuse_origin *own = &page_origins(page)[node->origins.start];
            const reuse_origin place = {.group = own->group,
                                        .relative_start = own->relative_start,
                                        .length = own->length,
                                        .role = LITRYN_AUTHORED_ORIGIN_WHOLE};
            const reuse_issue conflict = {.domain = LITRYN_AUTHORED_ISSUE_LOWERING,
                                          .code = LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT,
                                          .origin = (litryn_u32)builder->origins.length};
            status = append_u32_length(&builder->issues, &conflict);
            status = status == LITRYN_OK ? append_u32_length(&builder->origins, &place) : status;
        }
    }
    return status;
}

litryn_result litryn_reuse_import_create_header_page(const reuse_import *import,
                                                     const litryn_authored_reuse_result *reuse,
                                                     reuse_page **out_page, reuse_ref *out_content,
                                                     reuse_ref *out_document,
                                                     litryn_authored_reuse_measurement *measurement)
{
    reuse_domain *domain = import->domain;
    const reuse_book *book = viewed_book(reuse);
    const reuse_run all = {.count =
                               reuse->root_children == NULL ? 0 : reuse->root_children->item_count};
    const reuse_run *runs = book == NULL ? &all : book->runs;
    const size_t run_count = book == NULL ? 1 : book->run_count;
    const litryn_u32 main_entry = book == NULL ? 0 : book->main_entry;
    const litryn_authored_source_entry *main_file = source_entry(reuse, main_entry);
    if (main_file == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reuse_page_builder builder;
    reuse_node content = {0};
    reuse_node document = {0};
    reuse_origin whole = {
        .group = 0,
        .relative_start = 0,
        .length = main_file->length,
        .role = LITRYN_AUTHORED_ORIGIN_WHOLE,
        .occurrence = 0,
    };
    reuse_ref content_ref;
    reuse_reference body;
    litryn_u32 page_id = 0;
    litryn_result status = litryn_reuse_import_take_id(&domain->next_page_id, 1, &page_id);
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
    for (size_t i = 0; i < run_count; ++i)
    {
        content.flags |= litryn_reuse_sequence_above(body_items(reuse, runs[i].body), runs[i].first,
                                                     runs[i].first + runs[i].count);
    }
    content.payload_family = LITRYN_AUTHORED_PAYLOAD_NONE;
    content.children = (litryn_authored_range){.start = REUSE_BODY_CHILDREN, .count = 0};
    content.origins = (litryn_authored_range){.start = 0, .count = 1};
    document.kind = LITRYN_AUTHORED_DOCUMENT;
    document.flags = litryn_authored_flags_above(content.flags, false);
    document.payload_family = LITRYN_AUTHORED_PAYLOAD_DOCUMENT;
    document.children = (litryn_authored_range){.start = 0, .count = 1};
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
    for (size_t i = 0; status == LITRYN_OK && i < run_count; ++i)
    {
        const reuse_body *of = runs[i].body == 0 ? NULL : body_get(reuse, runs[i].body);
        /* An included file's \document configures nothing (LANGUAGE §7, Includes). */
        status = (of == NULL ? 0 : of->entry) == main_entry
                     ? append_declarations(&builder, import, reuse, &runs[i], &document)
                     : LITRYN_OK;
    }
    document.references = (litryn_authored_range){
        .start = 0, .count = document.payload.configuration.declaration_count + 1};
    document.issues = (litryn_authored_range){.start = 0, .count = builder.issues.length};
    document.flags |= document.issues.count == 0
                          ? 0
                          : LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_HAS_ISSUES;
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

bool litryn_authored_reuse_eligible(const litryn_authored_result *result)
{
    reuse_root_shape shape;
    return result != NULL && result->backend == LITRYN_AUTHORED_BACKEND_FLAT &&
           litryn_reuse_import_root_shape(result, &shape) == LITRYN_OK;
}
