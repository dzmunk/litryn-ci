#ifndef LITRYN_AUTHORED_UPDATE_H
#define LITRYN_AUTHORED_UPDATE_H
#include "authored_lower.h"
#include "authored_reuse.h"

typedef struct litryn_syntax_evidence litryn_syntax_evidence;

/* Private authored-update editor metadata. Querying a result never needs this object.
 * The sidecar is paired with one immutable result, one syntax publication, and
 * one supported active Content owner. It owns no result/source/CST/history.
 * Destroy it with the matching allocator. */
typedef struct litryn_authored_sidecar litryn_authored_sidecar;

typedef enum litryn_authored_update_reason
{
    LITRYN_AUTHORED_UPDATE_LOCAL,
    LITRYN_AUTHORED_UPDATE_INITIAL,
    LITRYN_AUTHORED_UPDATE_NO_EVIDENCE,
    LITRYN_AUTHORED_UPDATE_PARSER_FULL,
    LITRYN_AUTHORED_UPDATE_NO_REUSABLE_STATE,
    LITRYN_AUTHORED_UPDATE_UNSUPPORTED,
    LITRYN_AUTHORED_UPDATE_BOUNDARY,
    LITRYN_AUTHORED_UPDATE_CONTRACT
} litryn_authored_update_reason;

/* One splice of a story's text: body items [first, first + count) became `made` items made from
 * the new bytes, holding the transition's changes [change_first, change_first + change_count). */
typedef struct litryn_authored_body_span
{
    size_t first, count, made, change_first, change_count;
} litryn_authored_body_span;

typedef struct litryn_authored_update_measurement
{
    litryn_authored_update_reason reason;
    size_t full_lower_calls, reusable_initializations;
    size_t sidecar_entries, owner_queries;
    size_t evidence_regions, normalized_regions, merged_regions;
    size_t old_children, new_children;
    /* Splices inside one story's text (body_spliced): in root child body_story's body, each of
     * body_spans (in order and apart, numbered before the transition) was replaced; the document
     * root, its content, the story and its text are made again with their handles, and every
     * other node keeps its handle (PUBLISHING "The paragraph-local edit"). A splice in a body
     * inside one of the text's items is stated as that item, one for one: it and what holds the
     * splice in it are made again with their handles too. A splice that replaces no item, or
     * makes none, is stated with the item after it, the one before at the text's end, though
     * that item stands as it stood: each stated span replaces an item and makes one. A text that
     * had no item, or is left without, is no splice, nor is one whose holes compacted the store
     * (storage.renumbered). body_spans is the new sidecar's, as long as it lives. */
    bool body_spliced;
    size_t body_story, body_span_count;
    const litryn_authored_body_span *body_spans;
    litryn_authored_lower_measurement lowering, full_lowering;
    litryn_authored_reuse_measurement storage;
} litryn_authored_update_measurement;

/* Both outputs change together only on success, including full fallback.
 * The caller owns both outputs. Full rebuild never needs old syntax evidence. */
litryn_result litryn_authored_update_initialize(
    litryn_allocator allocator, const litryn_source *source, const litryn_syntax_tree *syntax,
    litryn_source_id source_id, litryn_authored_result **out_result,
    litryn_authored_sidecar **out_sidecar, litryn_authored_update_measurement *measurement);
litryn_result litryn_authored_update(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    litryn_authored_result **out_result, litryn_authored_sidecar **out_sidecar,
    litryn_authored_update_measurement *measurement);
void litryn_authored_sidecar_destroy(litryn_authored_sidecar *sidecar);
/* The sidecar of a result from now on that of `result`, one that says the same of its file
 * (litryn_authored_reuse_book). */
void litryn_authored_sidecar_follow(litryn_authored_sidecar *sidecar,
                                    const litryn_authored_result *result);

/* Optional private phase boundary for measurement and staging. Inputs stay alive
 * and immutable until plan destruction. Every phase rechecks associations.
 * No plan or borrowed input is retained by the published result/sidecar. */
typedef struct litryn_authored_update_plan litryn_authored_update_plan;
litryn_result litryn_authored_update_plan_create(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    litryn_authored_update_plan **out_plan);
litryn_result litryn_authored_update_plan_lower(litryn_authored_update_plan *plan);
litryn_result litryn_authored_update_plan_publish(litryn_authored_update_plan *plan,
                                                  litryn_authored_result **out_result,
                                                  litryn_authored_sidecar **out_sidecar);
litryn_authored_update_measurement
litryn_authored_update_plan_measure(const litryn_authored_update_plan *plan);
void litryn_authored_update_plan_destroy(litryn_authored_update_plan *plan);
#endif
