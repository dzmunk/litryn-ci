#ifndef LITRYN_FORWARD_TARGETS_H
#define LITRYN_FORWARD_TARGETS_H
#include "authored_edit.h"
#include "edit_map.h"
#include "evaluated_view.h"
#include "litryn/vector.h"
#include "publishing.h"
#include "stage_work.h"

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
    size_t note;          /* The note the supplied text stands in (litryn_forward_held.note). */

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
    /* Source evidence stays native; never serialized. The position is a gap's or an empty story's;
     * SIZE_MAX for a blank line, whose place its marker origin tells. */
    size_t paragraph, gap_position;
    litryn_authored_origin marker_origin;
    /* The planner's Content when it is not the authority's (`scoped`): the body of the note
     * whose collected text this is, set at a column's foot or where \\endnotes stands and planned
     * on its own, never as part of the paragraph around its mark. */
    litryn_authored_handle scope;
    bool scoped;
    litryn_u64 token; /* Direct Text or marker locator token, zero for none. */
} litryn_forward_target;

/* One chunk's targets and mappings, made once and shared by every capture holding it
 * (litryn_forward_held): each target's occurrence, logical start and own source origin (an
 * object's) relative to the chunk's, and each mapping's target relative to the chunk's first
 * target. */
typedef struct litryn_forward_chunk litryn_forward_chunk;

/* A chunk of a capture's view and the chunk of targets it holds there, with the numbers its
 * targets and mappings are relative to. */
typedef struct litryn_forward_held
{
    litryn_forward_chunk *chunk; /* NULL: no target and no mapping. */
    size_t target, mapping;      /* Its first target's number and its first mapping's. */
    size_t occurrence, logical;
    litryn_u64 source;
    /* The chunk's targets, relative, and how many: read in place by litryn_forward_target_at. */
    const litryn_forward_target *targets;
    size_t count;
    /* The note its paragraph stands in, a footnote or an endnote: the text's notes are numbered
     * from one in the order their text comes in. Zero for none. */
    size_t note;
} litryn_forward_held;

/* A capture's held chunks, one per chunk of its view (one for a view without chunks), in order:
 * shared by the answers taken from them (litryn_visual_answers). */
typedef struct litryn_forward_spine
{
    litryn_allocator allocator;
    size_t references, count;
    litryn_forward_held held[];
} litryn_forward_spine;

typedef struct litryn_forward_targets
{
    litryn_evaluated_identity identity;
    const litryn_evaluated_view *view; /* Association token; never dereferenced. */
    /* The targets made at mappings, by chunk; then those made at none (`extras`): a blank line's
     * and an empty story's in paragraph order, then a forwarded input's gap. Read them through
     * litryn_forward_target_at and the functions after it. */
    litryn_forward_spine *spine;
    litryn_vector extras;
    size_t held_targets, mapping_count;
    bool chunked; /* The view has chunks, each paragraph's and the one after them. */
    litryn_vector authorities;
    size_t notes;                                 /* The notes the text holds. */
    const litryn_source *story_source;            /* Comparison-only token. */
    const litryn_authored_result *story_authored; /* Exact live association, not ownership. */
    litryn_authored_handle story_content;
    size_t visits, planner_records, planner_bytes, gap_targets, placement_visits, placement_bytes;
    size_t blank_targets; /* The blank lines' and empty stories' targets. */
    size_t answers_kept;  /* Text and marker admissions taken from the story's last answers. */
    size_t
        taken; /* Targets taken from the story's last targets by an edit (litryn_visual_local). */
    /* Targets made; with an edit, each chunk's held targets moved into its place (copied). */
    litryn_stage_count work;
    size_t shared_object_chunks; /* A held chunk containing a source-relative object. */
} litryn_forward_targets;

/* How many targets a capture has: they are numbered from zero. */
size_t litryn_forward_target_count(const litryn_forward_targets *);

/* Only a binding's interval and authority are published. Project them
 * directly from the same immutable record as its private source evidence. */
typedef struct litryn_forward_interval
{
    size_t authority, logical_start, logical_length;
} litryn_forward_interval;

typedef struct litryn_forward_reference
{
    const litryn_forward_target *record;
    size_t occurrence, logical;
    litryn_u64 source;
} litryn_forward_reference;

litryn_forward_reference litryn_forward_target_find(const litryn_forward_targets *, size_t *hint,
                                                    size_t id);

static inline litryn_forward_reference litryn_forward_reference_at(const litryn_forward_targets *t,
                                                                   size_t *hint, size_t id)
{
    if (id >= t->held_targets)
    {
        const litryn_forward_target *extras = t->extras.data;
        return (litryn_forward_reference){.record = &extras[id - t->held_targets]};
    }
    for (size_t k = hint ? *hint : SIZE_MAX; k < t->spine->count && k - *hint < 4; ++k)
    {
        const litryn_forward_held *h = &t->spine->held[k];
        const size_t j = id - h->target;
        if (j < h->count)
        {
            *hint = k;
            return (litryn_forward_reference){.record = &h->targets[j],
                                              .occurrence = h->occurrence,
                                              .logical = h->logical,
                                              .source = h->source};
        }
    }
    return litryn_forward_target_find(t, hint, id);
}

static inline litryn_forward_interval litryn_forward_interval_at(const litryn_forward_targets *t,
                                                                 size_t *hint, size_t id)
{
    const litryn_forward_reference ref = litryn_forward_reference_at(t, hint, id);
    return (litryn_forward_interval){ref.record->authority, ref.record->logical_start + ref.logical,
                                     ref.record->logical_length};
}

static inline litryn_forward_target litryn_forward_target_absolute(litryn_forward_reference ref)
{
    litryn_forward_target x = *ref.record;
    x.occurrence += ref.occurrence;
    x.logical_start += ref.logical;
    if (x.kind == LITRYN_FORWARD_TARGET_OBJECT && !x.marker_origin.source_entry)
    {
        x.marker_origin.start += (size_t)ref.source;
    }
    return x;
}

static inline litryn_forward_target litryn_forward_target_at(const litryn_forward_targets *t,
                                                             size_t *hint, size_t id)
{
    return litryn_forward_target_absolute(litryn_forward_reference_at(t, hint, id));
}

/* The group target `id` is in, below the count of them, SIZE_MAX with no authority: a caret moves
 * and a selection stands in one group. The words one authority gives are one, numbered as it is,
 * and each note written among them is another, after the authorities in the order of the notes. */
size_t litryn_forward_target_group(const litryn_forward_targets *, size_t *hint, size_t id);
size_t litryn_forward_group_count(const litryn_forward_targets *);

/* The target mapping `mapping` of the view holds, SIZE_MAX for none; `hint` as above. */
size_t litryn_forward_mapping_target(const litryn_forward_targets *, size_t *hint, size_t mapping);
/* First paragraph target at or after paragraph, or the end of paragraph targets. */
size_t litryn_forward_paragraph_first(const litryn_forward_targets *, size_t paragraph);
/* The blank line's or empty story's target of paragraph `paragraph`, SIZE_MAX for none. */
size_t litryn_forward_paragraph_target(const litryn_forward_targets *, size_t paragraph);
size_t litryn_forward_chunk_count(const litryn_forward_targets *);
size_t litryn_forward_target_chunk(const litryn_forward_targets *, size_t id);
/* The first target made at chunk `chunk`'s mappings (the view's chunks, `chunk` up to their
 * count, which gives the targets made at mappings): when the capture is `chunked`. */
size_t litryn_forward_chunk_first(const litryn_forward_targets *, size_t chunk);

/* Two captures' chunks holding one record of targets (litryn_forward_chunk_shared). */
typedef struct litryn_forward_shared
{
    bool targets;              /* It holds a target: numbered from `target`, was `was_target`. */
    size_t target, was_target; /* Each target id moved by their difference. */
    size_t group, was_group;   /* The one its targets with an authority are in, SIZE_MAX none. */
    bool objects;              /* An object's origin moved by `source` less `was_source`. */
    size_t source, was_source;
} litryn_forward_shared;

/* Whether chunk `i` of `t` and chunk `j` of `was` hold the same record, which then gives both
 * the same targets but for where they are numbered from and where they begin in the source:
 * every mapping's target is the same target moved by one difference. False when either is not
 * chunked, one of its mappings holds a target before the chunk's, or the captures' authority is
 * not the one of a kind each. */
bool litryn_forward_chunk_shared(const litryn_forward_targets *t, size_t i,
                                 const litryn_forward_targets *was, size_t j,
                                 litryn_forward_shared *out);

typedef struct litryn_forward_limits
{
    size_t targets, mappings, visits, storage_bytes, planner_records, planner_bytes, blank_targets,
        gap_targets;
} litryn_forward_limits;

void litryn_forward_targets_destroy(litryn_forward_targets *);

/* The piece of the displayed text from `at` (before `end`) that one Text target holds with no gap:
 * its part of a shaped cluster (cluster_parts.h). *target is that target and *piece_end where its
 * piece ends;
 * *target SIZE_MAX where the scalar at `at` is no Text target's. Each mapping read is a visit
 * against `limit`. */
litryn_result litryn_forward_text_piece(const litryn_evaluated_snapshot *,
                                        const litryn_forward_targets *, size_t at, size_t end,
                                        size_t *visits, size_t limit, size_t *target,
                                        size_t *piece_end);

/* The objects the publication realized (inline object targets), searched outward from target
 * `at`: an object in the paragraphs of a range at `at` lies near it in target order. The
 * planners ask only of constructs that source alone reads as calls. */
typedef struct litryn_forward_nearby
{
    const litryn_forward_targets *targets;
    size_t at;
    const litryn_evaluated_snapshot *view; /* What tells a problem's stand-in, or NULL. */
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
    /* Every answer capable and each a target's token (a capture's that took its last one's). */
    bool exact;
    /* Held: the answers are a capable one for each token of these chunks' targets and none
     * else, made into a table only when a capture asks them. */
    litryn_forward_spine *spine;
} litryn_visual_answers;

void litryn_visual_answers_destroy(litryn_visual_answers *);

/* A Text node's locator in its authored result (its domain and a nonzero token), when the result
 * has locators: given by the host, which knows the authored storage. */
typedef bool (*litryn_visual_locate_fn)(const void *user, litryn_authored_handle text,
                                        const void **domain, litryn_u64 *token);

/* Mapping targets retained together by the evaluated cursor. Each target
 * has the same length and the same logical displacement as its neighbours
 * in this range. The authority is single in both captures. A consumer still
 * checks its kind and any value relative to the preceding range. */
typedef struct litryn_forward_run
{
    size_t first, previous, count;
    size_t logical, was_logical;
} litryn_forward_run;

/* The story's previous capture, its evaluated snapshot and the change
 * to this one. Targets follow only chunks retained by the evaluated view.
 * Capture rechecks owners and scope. Verify compares a fresh capture. */
typedef struct litryn_visual_local
{
    const litryn_forward_targets *previous;
    const litryn_evaluated_snapshot *view;
    const litryn_evaluated_taken *taken;
    /* The edit in the source (litryn_edit_map), or NULL: an object's construct origin moves
     * through it. Unknown, a story with objects is captured in full. */
    const litryn_edit_map *map;
    /* Optional empty output. The caller destroys the vector of litryn_forward_run
     * even after a failed capture. Applies only to this exact previous capture. */
    litryn_vector *runs;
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
    /* Optional: an edit the last capture's chunks state (PUBLISHING "Proportionate updates"). */
    const litryn_visual_local *local;
    /* The chunks of targets (litryn_forward_spine), which a later capture may hold instead of
     * making them again: it must outlive every capture that may hold them. Zero: they use the
     * capture's allocator, and no later capture holds them. */
    litryn_allocator records;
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
/* Refuses a plan for `selection` that would change a comment (litryn_authored_plan_keeps_comments):
 * every forward plan passes it. */
litryn_result litryn_forward_comments_kept(const litryn_source *, const litryn_syntax_tree *,
                                           litryn_authored_edit_selection selection,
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
