#ifndef LITRYN_FORWARD_TARGETS_H
#define LITRYN_FORWARD_TARGETS_H
#include "authored_edit.h"
#include "edit_map.h"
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
    /* An inline object (LANGUAGE §5): one cell, owned by its construct, whose stops are the
     * construct's two ends; a deletion over it is the anchored planner's. */
    LITRYN_FORWARD_TARGET_OBJECT
} litryn_forward_target_kind;

typedef enum litryn_visual_authority_kind
{
    LITRYN_VISUAL_FORWARD_INPUT,
    LITRYN_VISUAL_DIRECT_STORY,
    /* A header's or footer's text on one page (LANGUAGE "Headers and footers"): the value's
     * Content in this session's own file, which every page showing that value repeats. */
    LITRYN_VISUAL_MARGIN_TEXT
} litryn_visual_authority_kind;

/* Current native permission association. A direct root is never a fake forward. */
typedef struct litryn_visual_authority
{
    litryn_visual_authority_kind kind;
    unsigned char footer; /* MARGIN_TEXT: a footer's text, else a header's. */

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
    /* The planner's Content when it is not the authority's (`scoped`): the body of the note
     * whose collected text this is, set at a column's foot or where \\endnotes stands and planned
     * on its own, never as part of the paragraph around its mark. */
    litryn_authored_handle scope;
    bool scoped;
    litryn_u64 token; /* A direct Text's locator token its answer is kept under, zero for none. */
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
    /* Per chunk of the view (paragraph_count + 2 entries): the first target made at a mapping of
     * that chunk; the last entry is the targets' count. Empty when the view has no chunks. */
    litryn_vector chunk_targets;
    /* Every target a direct Text's, planned in the story's own Content: such targets of
     * paragraphs a paragraph-local edit kept are their last targets moved. */
    bool texts_only;
    /* Not texts_only, but every target a direct Text, a footnote's mark before the first body
     * collected after the text, or a Text of such a body (scoped): kept paragraphs' targets are
     * their last ones moved too, a mark's origin by the edit's source. */
    bool notes_apart;
    size_t taken; /* Targets taken from the story's last targets by a paragraph-local edit. */
} litryn_forward_targets;

typedef struct litryn_forward_limits
{
    size_t targets, mappings, visits, storage_bytes, planner_records, planner_bytes, blank_targets,
        gap_targets;
} litryn_forward_limits;

void litryn_forward_targets_destroy(litryn_forward_targets *);

/* The piece of the displayed text from `at` (before `end`) that one Text target holds with no gap:
 * a grapheme across texts' part (a combining mark opening a span after its base,
 * EDITING "Unicode boundaries"). *target is that target and *piece_end where its piece ends;
 * *target SIZE_MAX where the scalar at `at` is no Text target's. Each mapping read is a visit
 * against `limit`. */
litryn_result litryn_forward_text_piece(const litryn_evaluated_snapshot *,
                                        const litryn_forward_targets *, size_t at, size_t end,
                                        size_t *visits, size_t limit, size_t *target,
                                        size_t *piece_end);

/* How many Text targets hold [start, end) of the displayed text (a shaped cluster), one piece
 * after another, each its own part with no gap and the targets' numbers increasing, when two or
 * more do: a grapheme across texts shaped as one cluster. *count 0 otherwise. */
litryn_result litryn_forward_text_pieces(const litryn_evaluated_snapshot *,
                                         const litryn_forward_targets *, size_t start, size_t end,
                                         size_t *visits, size_t limit, size_t *count);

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
 * authored domain and session lineage (PUBLISHING "Proportionate updates"). An answer is a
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

/* A paragraph-local edit: only `paragraph`'s records changed (its chunk of the view), every later
 * logical position moved by `logical`. The story's last targets, of the same admission, made from
 * `view`, are taken for every other paragraph when they are direct Texts' alone: each moved, its
 * Text the node the same occurrence now realizes. Under the admission's verify_answers they are
 * also made in full and compared field by field. */
typedef struct litryn_visual_local
{
    const litryn_forward_targets *previous;
    const litryn_evaluated_snapshot *view;
    /* Paragraphs [paragraph, paragraph + was_count) of `view` became [paragraph, paragraph +
     * count) of this one; every later position moved by `logical`. */
    size_t paragraph, count, was_count;
    litryn_i64 logical;
    /* The edit in the source (litryn_edit_map), or NULL: a footnote's mark moves its construct's
     * origin through it. Unknown, a story with marks is captured in full. */
    const litryn_edit_map *map;
} litryn_visual_local;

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
    /* Optional: a paragraph-local edit (PUBLISHING "The paragraph-local edit"). */
    const litryn_visual_local *local;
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
/* Refuses a plan that would change a comment (litryn_authored_plan_keeps_comments): every
 * forward plan passes it. */
litryn_result litryn_forward_comments_kept(const litryn_source *, const litryn_syntax_tree *,
                                           litryn_authored_text_edit_plan **,
                                           litryn_authored_edit_disposition *,
                                           litryn_authored_edit_capability *);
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
