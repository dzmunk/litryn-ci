#ifndef LITRYN_FORWARD_TARGETS_H
#define LITRYN_FORWARD_TARGETS_H
#include "authored_edit.h"
#include "driver_rows.h"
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
     * construct's two ends; a deletion over it is the general edit's. */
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
    size_t authority, logical_start, logical_length;
    litryn_authored_handle owner; /* Text, marker, or supplied Content, according to kind. */
    litryn_forward_target_kind kind;
    size_t paragraph; /* The one it stands in; a gap's is that of the words that place it. */
    /* Source evidence stays native; never serialized. The position is a gap's or an empty story's;
     * SIZE_MAX for a blank line, whose place its marker origin tells. */
    size_t gap_position;
    litryn_authored_origin marker_origin;
    /* The planner's Content when it is not the authority's (`scoped`): the body of the note
     * whose collected text this is, set at a column's foot or where \\endnotes stands and planned
     * on its own, never as part of the paragraph around its mark. */
    litryn_authored_handle scope;
    bool scoped;
    bool forwarded; /* Its authority is a forwarded input. */
    bool noted;     /* It stands in a note written among its authority's words. */
    bool parted;    /* A part of its text is another's: its mappings leave it out. */
} litryn_forward_target;

/* A capture's targets, numbered in reading order. Each chunk of the view (text_sequence.h) has a
 * row of them (forward_rows.h): those its mappings hold, among them the gaps of the forwarded
 * inputs with nothing in them, then the one its paragraph is itself, a blank line's or an empty
 * body's; none in a text shown read-only. A chunk the view took from the last one, as far from the
 * next as it was, keeps its row, which says nothing of where it stands. Read them through
 * litryn_forward_target_at and the functions after it. */
typedef struct litryn_forward_targets
{
    litryn_evaluated_identity identity;
    const litryn_evaluated_view *view; /* Association token; never dereferenced. */
    litryn_rows rows;
    const litryn_text_sequence *text; /* The view's, held: where the rows stand. */
    size_t target_count, mapping_count;
    litryn_allocator records; /* What the rows were made with (litryn_visual_admission). */
    /* What gives the words edited (litryn_forward_authority_at): the forwarded inputs, so many, and
     * where the text itself is edited directly, its own. */
    size_t inputs;
    bool direct, read_only;
    litryn_visual_authority own;
    size_t notes;                      /* The notes the text holds, none of one shown read-only. */
    const litryn_source *story_source; /* Comparison-only token. */
    const litryn_authored_result *story_authored; /* Exact live association, not ownership. */
    litryn_authored_handle story_content;
    size_t visits, planner_records, planner_bytes;
    size_t blank_targets;    /* The blank lines' and empty bodies' targets. */
    size_t taken;            /* Rows taken from the story's last capture (litryn_visual_local). */
    litryn_stage_count work; /* Of the rows. */
} litryn_forward_targets;

/* How many targets a capture has: they are numbered from zero. */
size_t litryn_forward_target_count(const litryn_forward_targets *);

/* How many authorities it has, and authority `i` of them: the forwarded inputs in order, then the
 * text's own words. */
static inline size_t litryn_forward_authority_count(const litryn_forward_targets *t)
{
    return t->inputs + (t->direct ? 1 : 0);
}

static inline litryn_visual_authority litryn_forward_authority_at(const litryn_forward_targets *t,
                                                                  size_t i)
{
    return i < t->inputs
               ? (litryn_visual_authority){.kind = LITRYN_VISUAL_FORWARD_INPUT, .scope.forward = i}
               : t->own;
}

/* Where a reader stands among a capture's targets, zero before its first read: another of the row
 * it is at, or of one a few away, costs a constant, any other the index's depth. It borrows the
 * capture. The functions that take one take NULL for a single read. */
typedef struct litryn_forward_cursor
{
    const litryn_forward_targets *of;
    size_t row, first, count; /* Row `row` has targets [first, first + count), */
    const litryn_forward_target *targets;
    /* whose places, positions and inputs count from these, and whose text is of this paragraph. */
    size_t logical, source, inputs, paragraph;
    litryn_driver_place place;
    litryn_text_cursor text;
} litryn_forward_cursor;

/* A capture's row: where its text and its source positions begin, how far past these the next
 * row's are (modular), the calls' placements held with it and its targets, each kind the first and
 * how many. */
typedef struct litryn_forward_row_view
{
    size_t logical, length, source, next, component, components, first, count;
} litryn_forward_row_view;

bool litryn_forward_read_row(const litryn_forward_targets *, litryn_forward_cursor *, size_t row,
                             litryn_forward_row_view *);

/* Target `id`, less than the count. */
litryn_forward_target litryn_forward_target_at(const litryn_forward_targets *,
                                               litryn_forward_cursor *, size_t id);
/* The first row from row `row` on that holds a gap, SIZE_MAX for none. */
size_t litryn_forward_gap_row(const litryn_forward_targets *, size_t row);
/* The first target of row `row` that stands at byte `at` of the text or after it, the next row's
 * first for none. */
size_t litryn_forward_row_from(const litryn_forward_targets *, litryn_forward_cursor *, size_t row,
                               size_t at);
/* The first gap from target `id` on, if it stands at byte `end` of the text or before it, else
 * SIZE_MAX: past its row, only those that hold one are read. */
size_t litryn_forward_gap_from(const litryn_forward_targets *, litryn_forward_cursor *, size_t id,
                               size_t end);

/* Only a binding's interval and authority are published. */
typedef struct litryn_forward_interval
{
    size_t authority, logical_start, logical_length;
} litryn_forward_interval;

litryn_forward_interval litryn_forward_interval_at(const litryn_forward_targets *,
                                                   litryn_forward_cursor *, size_t id);

/* The group target `id` is in, below the count of them: a caret moves and a selection stands in
 * one group. The words one authority gives are one, numbered as it is, and each note written among
 * them is another, after the authorities in the order of the notes, as are a note's words that go
 * on after those of one set among them. */
size_t litryn_forward_target_group(const litryn_forward_targets *, litryn_forward_cursor *,
                                   size_t id);
/* The note target `id` stands in, a footnote or an endnote, numbered from one in the order their
 * text comes in, zero for none. */
size_t litryn_forward_target_note(const litryn_forward_targets *, size_t id);
size_t litryn_forward_group_count(const litryn_forward_targets *);

/* The target mapping `mapping` of the view holds, SIZE_MAX for none: one of its chunk's row. */
size_t litryn_forward_mapping_target(const litryn_forward_targets *, litryn_forward_cursor *,
                                     size_t mapping);
/* The first mapping that holds target `id`, SIZE_MAX for a gap, a blank line and an empty body. It
 * reads the mappings of the target's chunk. */
size_t litryn_forward_target_mapping(const litryn_forward_targets *, size_t id);
/* The one paragraph `paragraph` is itself, a blank line's or an empty body's: SIZE_MAX for none. */
size_t litryn_forward_paragraph_target(const litryn_forward_targets *, litryn_forward_cursor *,
                                       size_t paragraph);
/* The first target of the view's chunk `chunk`, a paragraph's or the one past the last, and so
 * where those of the chunks before it end; at their count, how many the chunks have. */
size_t litryn_forward_chunk_first(const litryn_forward_targets *, size_t chunk);

/* How far apart two captures number the targets of a chunk both have one row of: every target's
 * number, and its group's (modular). */
typedef struct litryn_forward_moved
{
    size_t target, group;
} litryn_forward_moved;

/* Whether chunk `i` of `t` and chunk `j` of `was` have one row, and its targets' groups moved by
 * one amount. [*first, *end) are chunks about i, each of which has the row of the chunk as far from
 * j, as the caller proves: narrowed to those whose targets moved as chunk i's did. */
bool litryn_forward_rows_moved(const litryn_forward_targets *t, size_t i,
                               const litryn_forward_targets *was, size_t j, size_t *first,
                               size_t *end, litryn_forward_moved *out);

typedef struct litryn_forward_limits
{
    size_t targets, mappings, visits, storage_bytes, planner_records, planner_bytes, blank_targets;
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

/* The story's last capture, its view, and what this one took of that view: the rows of the chunks
 * it took are taken with them. */
typedef struct litryn_visual_local
{
    const litryn_forward_targets *previous;
    const litryn_evaluated_snapshot *view;
    const litryn_evaluated_taken *taken;
    /* Optional out. When this capture takes the previous sequence, its
     * litryn_edit_range replacements from litryn_rows_build, empty if none.
     * Otherwise left zero. The caller destroys it, including on failure. */
    litryn_vector *remade;
} litryn_visual_local;

typedef struct litryn_visual_admission
{
    litryn_visual_admission_kind kind;
    const litryn_publishing *publishing; /* STORY only; borrowed during capture. */
    size_t story;
    /* Optional: an edit the view states (PUBLISHING "Proportionate updates"). */
    const litryn_visual_local *local;
    /* What the rows are made with, which a later capture may take: it must outlive every capture
     * that may. Zero: they are the capture's, and none may. */
    litryn_allocator records;
    bool verify; /* Every row taken is made again and compared; one that differs refuses. */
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
/* Recheck the text or object a caret stands at, and give the interior of the body that supplies
 * it: all that typing there may change. */
litryn_result litryn_forward_typed_interior(const litryn_forward_targets *,
                                            const litryn_evaluated_view *, const litryn_source *,
                                            const litryn_syntax_tree *,
                                            const litryn_authored_result *, size_t id,
                                            litryn_forward_limits, size_t *start, size_t *end);
/* The same check for the final edits. Typing may also rewrite a space, comment separator or
 * wrapper beside it, inside that interior. Where the body is a literal group, the edits may also
 * take both its delimiters and write braces for them. */
litryn_result litryn_forward_typed_edits(const litryn_forward_targets *,
                                         const litryn_evaluated_view *, const litryn_source *,
                                         const litryn_syntax_tree *, const litryn_authored_result *,
                                         size_t id, litryn_forward_limits,
                                         const litryn_source_edit *, size_t count);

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
