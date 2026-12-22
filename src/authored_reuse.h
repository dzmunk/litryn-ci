#ifndef LITRYN_AUTHORED_REUSE_H
#define LITRYN_AUTHORED_REUSE_H

#include "authored_children.h"
#include "authored_measure.h"
#include "litryn/change.h"

typedef struct litryn_authored_reuse_result litryn_authored_reuse_result;

/* Private reusable-storage types. These deliberately remain outside the public ABI:
 * callers supply exact, already-validated replacement evidence; arbitrary
 * cross-revision semantic identity is not inferred here. */
#define LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY 128u

typedef struct litryn_authored_reuse_edit
{
    const litryn_text_transition *transition;
    litryn_source_id source_id;
    const litryn_source *new_source;
    size_t old_child_index;
    size_t old_child_count;
    const litryn_authored_result *replacement;
} litryn_authored_reuse_edit;

typedef struct litryn_authored_reuse_storage_state
{
    size_t root_children;
    size_t sequence_height;
    size_t sequence_nodes;
    size_t shared_sequence_nodes;
    size_t catalog_entries;
    size_t semantic_pages;
    size_t shared_semantic_pages;
    size_t live_node_slots;
    size_t node_holes; /* Handles below the node count that name no node. */
    size_t unused_node_slots;
    size_t live_name_slots;
    size_t unused_name_slots;
    size_t domain_live_bytes;
    size_t domain_peak_bytes;
    size_t domain_allocation_calls;
    size_t domain_release_calls;
    size_t domain_pages_reclaimed;
    size_t forward_node_map_nodes;
    size_t forward_name_map_nodes;
    size_t catalog_map_nodes;
    size_t locator_map_nodes;
    size_t forward_node_map_depth;
    size_t forward_name_map_depth;
    size_t catalog_map_depth;
    size_t locator_map_depth;
    litryn_u32 page_id_high_water;
    litryn_u32 origin_group_id_high_water;
} litryn_authored_reuse_storage_state;

/* The node handles left holes below which a store is never compacted: so few cost less than the
 * whole publication a renumbering asks for. */
#define LITRYN_REUSE_COMPACT_FLOOR 1024u

typedef struct litryn_authored_reuse_measurement
{
    size_t source_bytes;
    size_t live_nodes;
    size_t live_names;
    size_t semantic_pages_live;
    size_t semantic_pages_shared;
    size_t semantic_page_slots_live;
    size_t semantic_page_slots_unused;
    size_t semantic_pages_created;
    size_t semantic_pages_imported;
    size_t semantic_records_copied_or_created;
    size_t shell_records_created;
    size_t shell_targets_translated;
    size_t relationship_entries_created;
    size_t sequence_items_created;
    size_t sequence_nodes_created;
    size_t sequence_nodes_shared;
    size_t mapping_entries_changed;
    size_t mapping_path_nodes_created;
    size_t dense_holes_inspected;
    size_t dense_tail_candidates_inspected;
    size_t catalog_entries_added;
    size_t catalog_entries_removed;
    size_t origin_records_created;
    size_t origin_groups_created;
    size_t origin_locators_changed;
    size_t origin_placement_paths_created;
    size_t validation_records_visited;
    size_t validation_relations_visited;
    size_t validation_summaries_visited;
    size_t validation_boundaries_visited;
    size_t retains;
    size_t releases;
    size_t allocations;
    size_t allocated_bytes;
    size_t peak_temporary_bytes;
    size_t pages_reclaimed;
    size_t placement_rebases;
    size_t placement_rebase_items;
    size_t unsupported_events;
    /* Replaced and made nodes holding a Lua body: none, and every Lua body's bytes are the ones
     * the last result's named. */
    size_t lua_bodies_replaced;
    /* Every made node took the handle of the replaced node it stands for: the items were made
     * again in the shape they had, node for node of one kind with as many children. */
    bool body_paired;
    /* Every node handle was renumbered: the edit compacted the store (remap_nodes), so no
     * handle of the last result names the same node here. */
    bool renumbered;
} litryn_authored_reuse_measurement;

/* Private reusable locator. Opaque domain membership plus immutable page/slot
 * token; not a public ID, order key, or owned reference. The associated reusable
 * result/domain must stay alive. Zero initialization denotes no locator. */
typedef struct litryn_authored_locator
{
    const void *domain;
    litryn_u64 token;
} litryn_authored_locator;

bool litryn_authored_result_has_locators(const litryn_authored_result *result);
litryn_result litryn_authored_locator_from_handle(const litryn_authored_result *result,
                                                  litryn_authored_handle handle,
                                                  litryn_authored_locator *out_locator);

litryn_result litryn_authored_reuse_initialize(const litryn_authored_result *flat,
                                               litryn_authored_result **out_result,
                                               litryn_authored_reuse_measurement *measurement);
litryn_result litryn_authored_reuse_replace(const litryn_authored_result *old_result,
                                            const litryn_authored_reuse_edit *edit,
                                            litryn_authored_result **out_result,
                                            litryn_authored_reuse_measurement *measurement);

/* Body items [first, first + count) of a story and their replacement: a lowering of the new source
 * over the same paragraphs, whose Content children take their place. */
typedef struct litryn_authored_reuse_span
{
    size_t first, count;
    const litryn_authored_result *replacement;
    size_t change_first, change_count; /* The transition's changes inside its bytes. */
} litryn_authored_reuse_span;

/* Changes inside the body of the story at root child edit->old_child_index, each inside the one of
 * `spans` (in order and apart) that names it, every span one or more: each span's items are
 * replaced by its replacement's Content children (edit->replacement and old_child_count unused).
 * The story construct and its body Content are rebuilt; the rest of the story keeps its records.
 * LITRYN_ERROR_LIMIT: not admitted here (no paragraph left, issues, or no key left), and nothing
 * changed: lower in full. */
litryn_result litryn_authored_reuse_replace_body(const litryn_authored_result *old_result,
                                                 const litryn_authored_reuse_edit *edit,
                                                 const litryn_authored_reuse_span *spans,
                                                 size_t span_count,
                                                 litryn_authored_result **out_result,
                                                 litryn_authored_reuse_measurement *measurement);
litryn_result litryn_authored_reuse_result_check(const litryn_authored_result *result);
litryn_result litryn_authored_reuse_result_equal(const litryn_authored_result *left,
                                                 const litryn_authored_result *right,
                                                 bool *out_equal);
litryn_result
litryn_authored_reuse_get_storage_state(const litryn_authored_result *result,
                                        const litryn_authored_result *comparison,
                                        litryn_authored_reuse_storage_state *out_state);
litryn_authored_measurement litryn_authored_reuse_measure(const litryn_authored_result *result);
void litryn_authored_reuse_destroy(litryn_authored_reuse_result *reuse);

size_t litryn_authored_reuse_source_count(const litryn_authored_result *result);
size_t litryn_authored_reuse_node_count(const litryn_authored_result *result);
/* Whether `index`, below the node count, names a node rather than a hole. */
bool litryn_authored_reuse_node_live(const litryn_authored_result *result, size_t index);
litryn_authored_handle litryn_authored_reuse_root(const litryn_authored_result *result);
litryn_result litryn_authored_reuse_source(const litryn_authored_result *result, size_t index,
                                           litryn_authored_source_entry *out_entry);
litryn_result litryn_authored_reuse_node(const litryn_authored_result *result,
                                         litryn_authored_handle handle,
                                         litryn_authored_node_info *out_info);
litryn_result litryn_authored_reuse_child(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_child_reader *reader,
                                          litryn_authored_handle *out_child);
litryn_result litryn_authored_reuse_entry(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_entry *out_entry);
litryn_result litryn_authored_reuse_reference(const litryn_authored_result *result,
                                              litryn_authored_handle owner, size_t index,
                                              litryn_authored_reference *out_reference);
litryn_result litryn_authored_reuse_origin(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t index,
                                           litryn_authored_origin *out_origin);
litryn_result litryn_authored_reuse_issue(const litryn_authored_result *result,
                                          litryn_authored_handle owner, size_t index,
                                          litryn_authored_issue *out_issue);
litryn_result litryn_authored_reuse_text_fragment_count(const litryn_authored_result *result,
                                                        litryn_authored_handle text,
                                                        size_t *out_count);
litryn_result litryn_authored_reuse_text_fragment(const litryn_authored_result *result,
                                                  litryn_authored_handle text, size_t index,
                                                  litryn_authored_text_fragment *out_fragment);
litryn_result litryn_authored_reuse_string_fragment_count(const litryn_authored_result *result,
                                                          litryn_authored_handle string,
                                                          size_t *out_count);
litryn_result litryn_authored_reuse_string_fragment(const litryn_authored_result *result,
                                                    litryn_authored_handle string, size_t index,
                                                    litryn_authored_string_fragment *out_fragment);
litryn_result litryn_authored_reuse_configuration(const litryn_authored_result *result,
                                                  litryn_authored_handle document,
                                                  litryn_authored_configuration_info *out_info);
litryn_result litryn_authored_reuse_name(const litryn_authored_result *result,
                                         litryn_authored_handle handle,
                                         litryn_authored_name *out_name);
litryn_result litryn_authored_reuse_name_segment_count(const litryn_authored_result *result,
                                                       litryn_authored_name name,
                                                       size_t *out_count);
litryn_result litryn_authored_reuse_name_segment(const litryn_authored_result *result,
                                                 litryn_authored_name name, size_t index,
                                                 litryn_authored_origin *out_origin);
litryn_result litryn_authored_reuse_lua(const litryn_authored_result *result,
                                        litryn_authored_handle raw,
                                        litryn_authored_lua_info *out_info);
litryn_result litryn_authored_reuse_construct(const litryn_authored_result *result,
                                              litryn_authored_handle construct,
                                              litryn_authored_construct_info *out_info);
litryn_result litryn_authored_reuse_number(const litryn_authored_result *result,
                                           litryn_authored_handle number,
                                           litryn_authored_number_info *out_info);
litryn_result litryn_authored_reuse_scalar(const litryn_authored_result *result,
                                           litryn_authored_handle scalar, litryn_u32 *out_value);
litryn_result litryn_authored_reuse_operator(const litryn_authored_result *result,
                                             litryn_authored_handle expression,
                                             litryn_authored_operator *out_operator);
litryn_result litryn_authored_reuse_missing(const litryn_authored_result *result,
                                            litryn_authored_handle missing,
                                            litryn_authored_missing_kind *out_kind,
                                            bool *out_has_expected_byte,
                                            unsigned char *out_expected_byte);
litryn_result litryn_authored_reuse_invalid(const litryn_authored_result *result,
                                            litryn_authored_handle invalid,
                                            litryn_authored_invalid_kind *out_kind);

typedef struct litryn_authored_replacement_region
{
    size_t old_start, old_length, new_start, new_length;
} litryn_authored_replacement_region;

typedef struct litryn_authored_reuse_region_edit
{
    size_t old_child_index;
    size_t old_child_count;
    const litryn_authored_result *replacement;
    litryn_authored_replacement_region region;
    size_t change_first, change_count;
} litryn_authored_reuse_region_edit;

litryn_result litryn_authored_reuse_replace_regions(
    const litryn_authored_result *old_result, const litryn_text_transition *transition,
    litryn_source_id source_id, const litryn_source *new_source,
    const litryn_authored_reuse_region_edit *regions, size_t region_count,
    litryn_authored_result **out_result, litryn_authored_reuse_measurement *measurement);
/* The story whose body holds the old bytes [start, start + length): its root child, the body
 * items from the last starting at or before them to the first ending at or after them, and the
 * bytes those items span. Not found when the bytes are not inside one story's body items. */
litryn_result litryn_authored_reuse_body_span(const litryn_authored_result *result, size_t start,
                                              size_t length, size_t *out_root, size_t *out_first,
                                              size_t *out_count, size_t *out_start, size_t *out_end,
                                              bool *out_found);
litryn_result litryn_authored_reuse_select(const litryn_authored_result *result, size_t start,
                                           size_t length, size_t *first, size_t *count, bool *safe,
                                           size_t *visits);
bool litryn_authored_reuse_eligible(const litryn_authored_result *result, size_t *visited);

#endif
