#ifndef LITRYN_FORWARD_TARGETS_H
#define LITRYN_FORWARD_TARGETS_H
#include "authored_edit.h"
#include "evaluated_view.h"
#include "litryn/vector.h"
#include "publishing.h"

/* Private Text and persistent-marker capabilities. View and current frontend are checked
 * during capture; owned records contain no source/VM pointers. The view identity
 * is an operation association, not a transferable editing permission. */
typedef enum litryn_forward_target_kind
{
    LITRYN_FORWARD_TARGET_TEXT,
    LITRYN_FORWARD_TARGET_BLANKLINE,
    LITRYN_FORWARD_TARGET_GAP,
    LITRYN_FORWARD_TARGET_EMPTY_STORY, /* The transient caret line of a story with no Content. */
    /* An inline object (LANGUAGE_12 §5): one cell, owned by its construct, whose stops are the
     * construct's two ends; a deletion over it is the anchored planner's. */
    LITRYN_FORWARD_TARGET_OBJECT
} litryn_forward_target_kind;

typedef enum litryn_visual_authority_kind
{
    LITRYN_VISUAL_FORWARD_INPUT,
    LITRYN_VISUAL_DIRECT_STORY
} litryn_visual_authority_kind;

/* Current native permission association. A direct root is never a fake forward. */
typedef struct litryn_visual_authority
{
    litryn_visual_authority_kind kind;

    union
    {
        size_t forward;
        litryn_authored_handle content;
    } scope;
} litryn_visual_authority;

typedef struct litryn_forward_target
{
    size_t authority, occurrence, logical_start, logical_length;
    litryn_authored_handle owner; /* Text, marker, or supplied Content, according to kind. */
    litryn_forward_target_kind kind;
    size_t paragraph, gap_position; /* Source evidence stays native; never serialized. */
    litryn_authored_origin marker_origin;
    /* The planner's Content when it is not the authority's (`scoped`): the body of the \\endnote
     * whose collected text this is, set where \\endnotes stands and planned on its own, never as
     * part of the paragraph around its mark. */
    litryn_authored_handle scope;
    bool scoped;
} litryn_forward_target;

typedef struct litryn_forward_targets
{
    litryn_evaluated_identity identity;
    const litryn_evaluated_view *view;           /* Association token; never dereferenced. */
    litryn_vector targets, mappings, paragraphs; /* mapping -> target ID, SIZE_MAX means none */
    litryn_vector authorities;
    const litryn_source *story_source;            /* Comparison-only token. */
    const litryn_authored_result *story_authored; /* Exact live association, not ownership. */
    litryn_authored_handle story_content;
    size_t visits, planner_records, planner_bytes, gap_targets, placement_visits, placement_bytes;
    size_t answers_kept; /* Text admissions taken from the story's last answers. */
} litryn_forward_targets;

typedef struct litryn_forward_limits
{
    size_t targets, mappings, visits, storage_bytes, planner_records, planner_bytes, blank_targets,
        gap_targets;
} litryn_forward_limits;

litryn_result litryn_forward_targets_create(litryn_allocator, const litryn_evaluated_view *,
                                            const litryn_source *, const litryn_syntax_tree *,
                                            const litryn_authored_result *, litryn_forward_limits,
                                            litryn_forward_targets *);
void litryn_forward_targets_destroy(litryn_forward_targets *);

/* The objects the publication realized (inline object targets), searched outward from target
 * `at`: an object in the paragraphs of a range at `at` lies near it in target order. The
 * planners ask only of constructs that source alone reads as calls. */
typedef struct litryn_forward_nearby
{
    const litryn_forward_targets *targets;
    size_t at;
} litryn_forward_nearby;

litryn_authored_realized litryn_forward_realized(const litryn_forward_nearby *);

typedef enum litryn_visual_admission_kind
{
    LITRYN_VISUAL_ADMIT_FORWARDED,
    LITRYN_VISUAL_ADMIT_STORY,
    LITRYN_VISUAL_ADMIT_READ_ONLY /* Paint/inspection only, including uniquely forwarded text. */
} litryn_visual_admission_kind;

/* The admission answers of a story's direct Text occurrences, by the Text's locator token, in one
 * authored domain and session lineage (LIVE_PUBLISHING, visual targets by locator). An answer is a
 * gate, not authority: planning an edit queries again. Open addressing, token 0 empty. */
typedef struct litryn_visual_answers
{
    litryn_allocator allocator;
    litryn_u64 lineage;
    const void *domain;
    litryn_u64 *tokens;
    unsigned char *capable;
    size_t slots, count;
} litryn_visual_answers;

void litryn_visual_answers_destroy(litryn_visual_answers *);

/* A Text node's locator in its authored result (its domain and a nonzero token), when the result
 * has locators: given by the host, which knows the authored storage. */
typedef bool (*litryn_visual_locate_fn)(const void *user, litryn_authored_handle text,
                                        const void **domain, litryn_u64 *token);

typedef struct litryn_visual_admission
{
    litryn_visual_admission_kind kind;
    const litryn_publishing *publishing; /* STORY only; borrowed during capture. */
    size_t story;
    /* Optional: the story's last answers, consulted when their lineage is `lineage` (nonzero)
     * and their domain this result's; and where this capture's answers go (whole). With
     * verify_answers every Text is queried and a kept answer that differs refuses the capture. */
    const litryn_visual_answers *previous;
    litryn_visual_answers *answers;
    litryn_u64 lineage;
    litryn_visual_locate_fn locate;
    const void *locate_user;
    bool verify_answers;
} litryn_visual_admission;

/* Explicit application admission; FORWARDED is precisely the reference profile.
 * STORY binds the original graph/source/authored snapshot and scopes ordinary
 * source targets to that body. Generated/repeated mappings remain read-only.
 * The host must separately associate the evaluated document with this story. */
litryn_result litryn_visual_targets_create(litryn_allocator, const litryn_evaluated_view *,
                                           const litryn_source *, const litryn_syntax_tree *,
                                           const litryn_authored_result *, litryn_forward_limits,
                                           litryn_visual_admission, litryn_forward_targets *);
litryn_result litryn_visual_authority_content(const litryn_forward_targets *,
                                              const litryn_evaluated_snapshot *,
                                              const litryn_authored_result *, size_t index,
                                              litryn_authored_handle *);
/* Resolve only against the same current source/frontend. Rechecks the supplied
 * body structurally through the scoped planner; no source mutation or evaluation. */
litryn_result litryn_forward_target_plan(litryn_allocator, const litryn_forward_targets *,
                                         const litryn_evaluated_view *, const litryn_source *,
                                         const litryn_syntax_tree *, const litryn_authored_result *,
                                         size_t id, litryn_authored_edit_selection, unsigned action,
                                         litryn_authored_edit_line_ending, const void *, size_t,
                                         litryn_forward_limits, litryn_authored_text_edit_plan **,
                                         litryn_authored_edit_disposition *,
                                         litryn_authored_edit_capability *,
                                         litryn_authored_edit_measurement *);

typedef struct litryn_forward_range_authority
{
    size_t authority;
    litryn_authored_handle content, text[2];
} litryn_forward_range_authority;

/* Read-only current association; grants no plan or Unicode certification. */
litryn_result litryn_forward_range_authority_get(const litryn_forward_targets *,
                                                 const litryn_evaluated_view *,
                                                 const litryn_source *,
                                                 const litryn_authored_result *, size_t first,
                                                 size_t last, litryn_forward_range_authority *);
#endif
