#ifndef LITRYN_AUTHORED_INTERNAL_H
#define LITRYN_AUTHORED_INTERNAL_H

#include "authored_check.h"
#include "authored_lower.h"
#include "authored_reuse.h"
#include "authored_table.h"
#include "litryn/authored.h"

typedef enum litryn_authored_backend
{
    LITRYN_AUTHORED_BACKEND_FLAT = 0,
    LITRYN_AUTHORED_BACKEND_REUSE_PROOF
} litryn_authored_backend;

typedef struct litryn_authored_range
{
    size_t start;
    size_t count;
} litryn_authored_range;

typedef enum litryn_authored_payload_family
{
    LITRYN_AUTHORED_PAYLOAD_NONE = 0,
    LITRYN_AUTHORED_PAYLOAD_DOCUMENT,
    LITRYN_AUTHORED_PAYLOAD_TEXT,
    LITRYN_AUTHORED_PAYLOAD_STRING,
    LITRYN_AUTHORED_PAYLOAD_LUA,
    LITRYN_AUTHORED_PAYLOAD_CONSTRUCT,
    LITRYN_AUTHORED_PAYLOAD_BINDING,
    LITRYN_AUTHORED_PAYLOAD_NUMBER,
    LITRYN_AUTHORED_PAYLOAD_SCALAR,
    LITRYN_AUTHORED_PAYLOAD_NAMED,
    LITRYN_AUTHORED_PAYLOAD_EXPRESSION,
    LITRYN_AUTHORED_PAYLOAD_MISSING,
    LITRYN_AUTHORED_PAYLOAD_INVALID
} litryn_authored_payload_family;

typedef struct litryn_authored_node_record
{
    litryn_authored_kind kind;
    litryn_u32 flags;
    litryn_authored_payload_family payload_family;
    litryn_u32 payload_index;
    litryn_authored_range children;
    litryn_authored_range entries;
    litryn_authored_range references;
    litryn_authored_range origins;
    litryn_authored_range issues;
} litryn_authored_node_record;

typedef struct litryn_authored_origin_group_record
{
    litryn_u32 source_entry;
    size_t base;
    size_t length;
} litryn_authored_origin_group_record;

typedef struct litryn_authored_origin_record
{
    litryn_u32 group;
    size_t relative_start;
    size_t length;
    litryn_authored_origin_role role;
    litryn_u32 occurrence;
} litryn_authored_origin_record;

typedef struct litryn_authored_issue_record
{
    litryn_authored_issue_domain domain;
    litryn_u32 code;
    litryn_u32 origin;
} litryn_authored_issue_record;

typedef struct litryn_authored_name_record
{
    litryn_authored_range segments;
} litryn_authored_name_record;

typedef struct litryn_authored_name_segment_record
{
    litryn_u32 origin;
} litryn_authored_name_segment_record;

typedef struct litryn_authored_fragment_record
{
    litryn_u32 primary_origin;
    litryn_u32 secondary_origin;
    litryn_u32 value;
    litryn_u32 kind;
} litryn_authored_fragment_record;

typedef struct litryn_authored_document_payload
{
    litryn_authored_configuration_info configuration;
} litryn_authored_document_payload;

typedef struct litryn_authored_fragment_payload
{
    litryn_authored_range fragments;
} litryn_authored_fragment_payload;

typedef struct litryn_authored_lua_payload
{
    bool complete;
} litryn_authored_lua_payload;

typedef struct litryn_authored_construct_payload
{
    litryn_u32 name;
    litryn_authored_core_form core_form;
} litryn_authored_construct_payload;

typedef struct litryn_authored_binding_payload
{
    litryn_u32 name;
} litryn_authored_binding_payload;

#define LITRYN_AUTHORED_NUMBER_HAS_SIGN UINT32_C(1)
#define LITRYN_AUTHORED_NUMBER_HAS_FRACTION UINT32_C(2)
#define LITRYN_AUTHORED_NUMBER_HAS_UNIT UINT32_C(16)
#define LITRYN_AUTHORED_NUMBER_HAS_PERCENT UINT32_C(32)

typedef struct litryn_authored_number_payload
{
    litryn_authored_number_kind category;
    litryn_u32 spelling_flags;
} litryn_authored_number_payload;

typedef struct litryn_authored_scalar_payload
{
    litryn_u32 value;
} litryn_authored_scalar_payload;

typedef struct litryn_authored_named_payload
{
    litryn_u32 name;
} litryn_authored_named_payload;

typedef struct litryn_authored_expression_payload
{
    litryn_authored_operator operator_kind;
} litryn_authored_expression_payload;

typedef struct litryn_authored_missing_payload
{
    litryn_authored_missing_kind kind;
    bool has_expected_byte;
    unsigned char expected_byte;
} litryn_authored_missing_payload;

typedef struct litryn_authored_invalid_payload
{
    litryn_authored_invalid_kind kind;
} litryn_authored_invalid_payload;

struct litryn_authored_result
{
    litryn_allocator allocator;
    litryn_u32 contract_version;
    litryn_authored_handle root;
    litryn_authored_backend backend;
    litryn_authored_reuse_result *reuse;
    struct litryn_authored_reads *reads; /* What is asked of it, of a share that keeps note. */
    /* A composed result (\\include): entry k's Source, borrowed, for k >= 1; NULL otherwise. */
    const litryn_source **bound;
    size_t bound_count;
    litryn_u32 main_entry; /* The book's main file: 0 unless entry 0 is an included file. */
    bool detached;         /* Entry 0 is no file of the book (LITRYN_AUTHORED_SPLICE_DETACHED). */
    litryn_authored_table sources;
    litryn_authored_table origin_groups;
    litryn_authored_table origin_records;
    litryn_authored_table origin_refs;
    litryn_authored_table children;
    litryn_authored_table entries;
    litryn_authored_table references;
    litryn_authored_table issues;
    litryn_authored_table names;
    litryn_authored_table name_segments;
    litryn_authored_table text_fragments;
    litryn_authored_table string_fragments;
    litryn_authored_table nodes;
    litryn_authored_table documents;
    litryn_authored_table texts;
    litryn_authored_table strings;
    litryn_authored_table lua_payloads;
    litryn_authored_table constructs;
    litryn_authored_table bindings;
    litryn_authored_table numbers;
    litryn_authored_table scalars;
    litryn_authored_table named;
    litryn_authored_table expressions;
    litryn_authored_table missings;
    litryn_authored_table invalids;
};

typedef struct litryn_authored_builder_measurement
{
    size_t validation_records_visited;
    size_t validation_relations_visited;
} litryn_authored_builder_measurement;

typedef struct litryn_authored_builder
{
    litryn_allocator allocator;
    litryn_result status;
    litryn_authored_handle root;
    litryn_authored_table sources;
    litryn_authored_table origin_groups;
    litryn_authored_table origin_records;
    litryn_authored_table origin_refs;
    litryn_authored_table children;
    litryn_authored_table entries;
    litryn_authored_table references;
    litryn_authored_table issues;
    litryn_authored_table names;
    litryn_authored_table name_segments;
    litryn_authored_table text_fragments;
    litryn_authored_table string_fragments;
    litryn_authored_table nodes;
    litryn_authored_table documents;
    litryn_authored_table texts;
    litryn_authored_table strings;
    litryn_authored_table lua_payloads;
    litryn_authored_table constructs;
    litryn_authored_table bindings;
    litryn_authored_table numbers;
    litryn_authored_table scalars;
    litryn_authored_table named;
    litryn_authored_table expressions;
    litryn_authored_table missings;
    litryn_authored_table invalids;
    litryn_authored_builder_measurement measurement;
} litryn_authored_builder;

typedef struct litryn_authored_builder_issue
{
    litryn_authored_issue_domain domain;
    litryn_u32 code;
    litryn_u32 origin;
} litryn_authored_builder_issue;

typedef struct litryn_authored_builder_links
{
    const litryn_authored_handle *children;
    size_t child_count;
    const litryn_authored_entry *entries;
    size_t entry_count;
    const litryn_authored_reference *references;
    size_t reference_count;
    const litryn_u32 *origins;
    size_t origin_count;
    const litryn_authored_builder_issue *issues;
    size_t issue_count;
    litryn_u32 flags;
} litryn_authored_builder_links;

litryn_result litryn_authored_builder_init(litryn_authored_builder *builder,
                                           litryn_allocator allocator);
void litryn_authored_builder_destroy(litryn_authored_builder *builder);
litryn_result litryn_authored_builder_add_source(litryn_authored_builder *builder,
                                                 litryn_authored_source_entry entry,
                                                 litryn_u32 *out_index);
litryn_result litryn_authored_builder_add_origin_group(litryn_authored_builder *builder,
                                                       litryn_u32 source_entry, size_t base,
                                                       size_t length, litryn_u32 *out_group);
litryn_result litryn_authored_builder_add_origin(litryn_authored_builder *builder, litryn_u32 group,
                                                 size_t relative_start, size_t length,
                                                 litryn_authored_origin_role role,
                                                 litryn_u32 occurrence, litryn_u32 *out_origin);
litryn_result litryn_authored_builder_add_name(litryn_authored_builder *builder,
                                               const litryn_u32 *segment_origins,
                                               size_t segment_count,
                                               litryn_authored_name *out_name);

litryn_result litryn_authored_builder_add_plain(litryn_authored_builder *builder,
                                                litryn_authored_kind kind,
                                                const litryn_authored_builder_links *links,
                                                litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_document(litryn_authored_builder *builder,
                                                   litryn_authored_document_payload payload,
                                                   const litryn_authored_builder_links *links,
                                                   litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_text(litryn_authored_builder *builder,
                                               const litryn_authored_fragment_record *fragments,
                                               size_t fragment_count,
                                               const litryn_authored_builder_links *links,
                                               litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_string(litryn_authored_builder *builder,
                                                 const litryn_authored_fragment_record *fragments,
                                                 size_t fragment_count,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_lua(litryn_authored_builder *builder,
                                              litryn_authored_lua_payload payload,
                                              const litryn_authored_builder_links *links,
                                              litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_construct(litryn_authored_builder *builder,
                                                    litryn_authored_kind kind,
                                                    litryn_authored_construct_payload payload,
                                                    const litryn_authored_builder_links *links,
                                                    litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_binding(litryn_authored_builder *builder,
                                                  litryn_authored_kind kind,
                                                  litryn_authored_binding_payload payload,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_number(litryn_authored_builder *builder,
                                                 litryn_authored_number_payload payload,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_scalar(litryn_authored_builder *builder,
                                                 litryn_authored_kind kind, litryn_u32 value,
                                                 const litryn_authored_builder_links *links,
                                                 litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_named(litryn_authored_builder *builder,
                                                litryn_authored_kind kind,
                                                litryn_authored_name name,
                                                const litryn_authored_builder_links *links,
                                                litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_expression(litryn_authored_builder *builder,
                                                     litryn_authored_kind kind,
                                                     litryn_authored_operator operator_kind,
                                                     const litryn_authored_builder_links *links,
                                                     litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_missing(litryn_authored_builder *builder,
                                                  litryn_authored_missing_payload payload,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_add_invalid(litryn_authored_builder *builder,
                                                  litryn_authored_kind kind,
                                                  litryn_authored_invalid_kind invalid_kind,
                                                  const litryn_authored_builder_links *links,
                                                  litryn_authored_handle *out_node);
litryn_result litryn_authored_builder_set_root(litryn_authored_builder *builder,
                                               litryn_authored_handle root);
litryn_result litryn_authored_builder_finish(litryn_authored_builder *builder,
                                             litryn_authored_result **out_result);

litryn_authored_payload_family litryn_authored_payload_family_for_kind(litryn_authored_kind kind);

/* What a node of `flags` gives the one that holds it: an issue in it is one below that node, and
 * what an `entry` is short of, an argument or a body, that node is written without. A child stands
 * in the node, whole or not for itself. */
static inline litryn_u32 litryn_authored_flags_above(litryn_u32 flags, bool entry)
{
    const litryn_u32 issues =
        LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
    return (entry ? flags & LITRYN_AUTHORED_NODE_INCOMPLETE : 0) |
           ((flags & issues) != 0 ? LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES : 0);
}

/* Whether a node's flags say what the nodes in it give it together, and nothing is missing in it
 * that neither one of those nor an issue of its own tells of. */
static inline bool litryn_authored_flags_stand(litryn_u32 flags, litryn_u32 given, size_t issues)
{
    const litryn_u32 says = flags & (LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                                     (issues == 0 ? LITRYN_AUTHORED_NODE_INCOMPLETE : 0));
    return (given & ~flags) == 0 && (says & ~given) == 0;
}

#endif
