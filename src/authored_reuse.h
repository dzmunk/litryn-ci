#ifndef LITRYN_AUTHORED_REUSE_H
#define LITRYN_AUTHORED_REUSE_H

#include "authored_children.h"
#include "authored_measure.h"
#include "edit_map.h"
#include "litryn/change.h"
#include "litryn/vector.h"

typedef struct litryn_authored_reuse_result litryn_authored_reuse_result;

/* Private reusable-storage types. These deliberately remain outside the public ABI:
 * callers supply exact, already-validated replacement evidence; arbitrary
 * cross-revision semantic identity is not inferred here. */
#define LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY 128u

/* Children [first, first + count) of node `was` of the last result, a Content or a Paragraph that
 * holds them as a sequence (litryn_authored_reuse_sequence), that stand in node `holds` of a
 * lowering, before child `at` of those the lowering gave it and `moved` bytes further on, modular:
 * they go on as they are, with every node in them, whatever is made or taken away round them. */
typedef struct litryn_authored_taken
{
    litryn_authored_handle holds;
    size_t at;
    litryn_authored_handle was;
    size_t first, count, moved;
} litryn_authored_taken;

/* Children [first, first + count) of a Content node and their replacement: children
 * [made_first, made_first + made) of the Content of a lowering of the new source, with what those
 * take over: `taken`, for one node after another by its number, in order. The transition's
 * changes [change_first, change_first + change_count), one or more, lie in them or beside them,
 * before the next child and after the last. */
typedef struct litryn_authored_reuse_span
{
    size_t first, count;
    const litryn_authored_result *replacement;
    size_t made_first, made;
    const litryn_authored_taken *taken;
    size_t taken_count;
    size_t change_first, change_count;
} litryn_authored_reuse_span;

/* An edit between the delimiters of a Content node (the document's own has none): `spans`, in
 * order and apart, hold every change. */
typedef struct litryn_authored_reuse_edit
{
    const litryn_text_transition *transition;
    litryn_source_id source_id;
    const litryn_source *new_source;
    litryn_authored_handle content;
    const litryn_authored_reuse_span *spans;
    size_t span_count;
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

/* The nodes one item may hold of its own before the Content and Paragraph nodes in it hold their
 * children in bodies: what an edit deep in an item makes again of it, so few that a whole edit of a
 * short text costs no less without its body. Tests compile authored_reuse_import.c with 1, so that
 * every body is a sequence. */
#ifndef LITRYN_REUSE_ITEM_NODES
#define LITRYN_REUSE_ITEM_NODES 64u
#endif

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
    /* Nodes holding a Lua body that were replaced, made or hold the edit: none, and every such
     * node's bytes, and how many there are, are what they were. */
    size_t lua_bodies_replaced;
    /* Every made node took the handle of the replaced node it stands for: the children were made
     * again in the shape they had, node for node of one kind with as many children. */
    bool paired;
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
/* The children of edit->content replaced, span by span. What the edit lies in is made again with
 * it: each node around it of the items it stands in (their own nodes, not those of the bodies in
 * them), out to the document, and every node made again keeps its handle, as does everything else.
 * A made child in the shape of the one it replaces takes its handles, node for node. Of the others
 * a made node takes the handle of a replaced one that said the same where the edit left it,
 * whatever holds it now; no other replaced handle names a node again. */
litryn_result litryn_authored_reuse_splice(const litryn_authored_result *old_result,
                                           const litryn_authored_reuse_edit *edit,
                                           litryn_authored_result **out_result,
                                           litryn_authored_reuse_measurement *measurement);
/* Whether the children of a node inside the document's own Content are held as a sequence, some of
 * which another one can take over (litryn_authored_taken): those of a Content or a Paragraph with
 * more in it than an edit makes again for nothing. */
bool litryn_authored_reuse_sequence(const litryn_authored_result *result,
                                    litryn_authored_handle node);
/* What `node` takes over, of `count` in order: *out_count of them, NULL for none. */
const litryn_authored_taken *litryn_authored_reuse_taken(const litryn_authored_taken *taken,
                                                         size_t count, litryn_authored_handle node,
                                                         size_t *out_count);
/* Whether two subtrees are one but for their place, the right one, of a lowering, `moved` bytes
 * (modular) further on: each node with its kind, flags, counts, payload, origins and issues. What
 * the right one takes over is one with the children it is, at their place. Costs what they hold
 * beside that. */
litryn_result litryn_authored_subtree_equal(const litryn_authored_result *left,
                                            litryn_authored_handle left_root,
                                            const litryn_authored_result *right,
                                            litryn_authored_handle right_root,
                                            const litryn_authored_taken *taken, size_t taken_count,
                                            size_t moved, bool *out_equal);
/* Whether two results are of one initialization, however many splices apart: a locator of the one
 * names in the other the same node, or none. */
bool litryn_authored_reuse_related(const litryn_authored_result *, const litryn_authored_result *);
/* An owned result that holds what `result` does, all of it shared, so that a reader can ask later
 * what changed since: it costs the same however long the document is. */
litryn_result litryn_authored_reuse_share(const litryn_authored_result *result,
                                          litryn_authored_result **out_result);

/* Children [first, first + was) of a Content node and the `made` in their place: all that differs
 * among them stands in bytes [start, end) of the source before, `length` bytes now. A change that
 * replaced no child, or made none, has one with it on both sides that stands as it stood: the
 * last with `after`, the first with `before`. */
typedef struct litryn_authored_child_change
{
    size_t first, was, made;
    size_t start, end, length;
    bool before, after;
} litryn_authored_child_change;

/* What litryn_authored_reuse_changes states: owned, and read anew into the same storage. */
typedef struct litryn_authored_changes
{
    bool stated;
    litryn_vector children; /* litryn_authored_child_change */
    litryn_vector touched;  /* litryn_edit_range, over the source before. */
    size_t visited;         /* The nodes, children and sequences looked at to tell. */
} litryn_authored_changes;

litryn_result litryn_authored_changes_init(litryn_authored_changes *changes,
                                           litryn_allocator allocator);
/* Also after a failed init, and of zeros. */
void litryn_authored_changes_destroy(litryn_authored_changes *changes);

/* What differs between Content node `was_content` of `was` and `now_content` of `now`, two results
 * of one initialization however many splices apart, and either may be the older: `children` and
 * `touched`, each in order and apart.
 * `touched` holds every byte of each node that only one of the two has or that does not say in the
 * one what it says in the other: the smallest such, and the outermost construct with one in what
 * it is called with. A body is no part of that where the language gives the construct one
 * (litryn_authored_core_form), or an element of the document that holds text, which this storage
 * does not know from another call: `text` names the Content node of one such text, null for none,
 * and no body round it is what its element is called with. Of a paragraph, a mark or a construct
 * with such a body that only one of the two has it holds where that begins, up to a byte of the
 * first child, and what differs of its children: those that others in its place have, however deep
 * and whatever those are called, stand, as where one is parted in two or two are joined. The line
 * end after a construct is not its own. Where children stand further apart than they did it holds
 * the bytes between them; as many other bytes there, a comment's, are no difference. Every other
 * node inside the two is the same but for what it holds of them and for such children, which it
 * may have where another node had them, with the handle it had, and stands where the bytes before
 * it moved it. `children` are the node's own that hold any of it: those both have one for one,
 * others as many as there were for as many as there are. One that replaced no child, or made none,
 * is stated with the child after it, the one before at the end, though that stands as it stood; so
 * each replaces a child and makes one, but where the node had none or has none. Where the two
 * Content nodes are not one, all of both differs. `stated` is false, and both are empty, on a
 * failure and where the two are not of one initialization, or their handles do not name the same
 * nodes: a compaction lies between them (litryn_authored_reuse_measurement.renumbered). It costs
 * what differs and how deep that lies. */
litryn_result
litryn_authored_reuse_changes(const litryn_authored_result *was, litryn_authored_handle was_content,
                              const litryn_authored_result *now, litryn_authored_handle now_content,
                              litryn_authored_handle text, litryn_authored_changes *out);
/* One file of a book (LANGUAGE §7, Includes): its own result, the entry of the file whose
 * \\include, or `\\use`, names it (`parent`, or LITRYN_AUTHORED_BOOK_MAIN for the book's main file)
 * and where that starts in the parent's bytes (`at`). LITRYN_AUTHORED_BOOK_DETACHED, entry 0's
 * only, is an edited file that no file includes: a library the book uses, read through the bank. */
#define LITRYN_AUTHORED_BOOK_MAIN UINT32_MAX
#define LITRYN_AUTHORED_BOOK_DETACHED (UINT32_MAX - 1u)

typedef struct litryn_authored_book_file
{
    const litryn_authored_result *authored;
    const litryn_source *source;
    litryn_u32 parent;
    size_t at;
    /* The root children that stand in the book, in order, of a file only some do; NULL: all. */
    const size_t *children;
    size_t child_count;
} litryn_authored_book_file;

/* A book as one result, *out_view: source entry k is files[k], every origin in its own file's
 * coordinates, and every file but the main one's root children follow its parent's root child
 * starting at `at`, so nested files stand in reading order. Entry 0 is the edited file: the main
 * one, an included one or detached, of which then only the source entry stands. The view shares
 * everything with that file's own result, which carries the others: *out_own is one that does,
 * where files[0].authored is none, and else NULL; what is edited next is made from it. So a view
 * costs what the edited file's splice and the number of files do, not what they hold. A detached
 * file's view shares with `last`, the book's view before, NULL for none. Each other file's
 * `authored` is only read here, its Source is borrowed by the view; an equal id names equal bytes.
 * One file alone has no view, *out_own then a result that carries none where it carried some.
 * Neither is written on a failure. */
litryn_result litryn_authored_reuse_book(const litryn_authored_book_file *files, size_t count,
                                         const litryn_authored_result *last,
                                         litryn_authored_result **out_own,
                                         litryn_authored_result **out_view);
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
size_t litryn_authored_reuse_main_entry(const litryn_authored_result *result);
size_t litryn_authored_reuse_file_count(const litryn_authored_result *result);
/* The Source a view's origins of `entry` stand in; NULL for entry 0's, the caller's own. */
const litryn_source *litryn_authored_reuse_text(const litryn_authored_result *result, size_t entry);
size_t litryn_authored_reuse_node_count(const litryn_authored_result *result);
size_t litryn_authored_reuse_issue_total(const litryn_authored_result *result);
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

/* A Content node, its bytes, delimiters and all, and the node it is the body or a value of; the
 * document's own: every byte, and none. */
typedef struct litryn_authored_body
{
    litryn_authored_handle content;
    size_t start, end;
    litryn_authored_handle holder;
} litryn_authored_body;

/* A child and the bytes it stands over. */
typedef struct litryn_authored_child_span
{
    litryn_authored_handle child;
    size_t start, end;
    bool issues; /* Of its own, or of a node in it. */
} litryn_authored_child_span;

/* The node among whose children the text of bytes [start, start + length) is written in Content
 * node `body`: that, a paragraph of it, or the innermost mark there. Its handle and bytes. A
 * search, not a walk. */
litryn_result litryn_authored_reuse_text_holder(const litryn_authored_result *result,
                                                litryn_authored_handle body, size_t start,
                                                size_t length, litryn_authored_child_span *out);
/* What an edit of bytes [start, start + length) may lie in: the Content nodes that hold them
 * between their delimiters, the document's own first and then inwards, appended to `out`
 * (litryn_authored_body). */
litryn_result litryn_authored_reuse_content_path(const litryn_authored_result *result, size_t start,
                                                 size_t length, litryn_vector *out);
/* How many of a node's children start before `position`: a search, not a walk. */
litryn_result litryn_authored_reuse_children_before(const litryn_authored_result *result,
                                                    litryn_authored_handle owner, size_t position,
                                                    size_t *out);
litryn_result litryn_authored_reuse_child_span(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t index,
                                               litryn_authored_child_span *out);
/* How many of a node's children have their own bytes begin before `position`: the span of one on
 * lines of its own begins before them. A search, not a walk. */
litryn_result litryn_authored_reuse_own_before(const litryn_authored_result *result,
                                               litryn_authored_handle owner, size_t position,
                                               size_t *out);
/* The child of `owner` whose own bytes begin at `position`, and which of its children it is; null
 * and their count for none. A search, not a walk. */
litryn_result litryn_authored_reuse_child_at(const litryn_authored_result *result,
                                             litryn_authored_handle owner, size_t position,
                                             size_t *index, litryn_authored_handle *child);
/* Whether the store holds a lowering: one file's. */
bool litryn_authored_reuse_eligible(const litryn_authored_result *result);

#endif
