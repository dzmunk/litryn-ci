#ifndef LITRYN_EVALUATED_VIEW_H
#define LITRYN_EVALUATED_VIEW_H
#include "content_realize.h"
#include "stage_work.h"

/* Detached inspection only. These IDs are not editable carets/source positions. */
typedef struct litryn_evaluated_view litryn_evaluated_view;

typedef struct litryn_evaluated_identity
{
    litryn_u64 publication, evaluation, revision;
    litryn_source_id source_id;
    size_t source_length;
} litryn_evaluated_identity;

typedef struct litryn_evaluated_limits
{
    size_t bytes, records, visits, depth, storage_bytes;
} litryn_evaluated_limits;

typedef struct litryn_evaluated_request
{
    const litryn_content_realization *realization;
    litryn_evaluated_identity identity;
    litryn_evaluated_limits limits; /* All positive. */
    /* Optional selected-story producer association. All three present or absent.
     * Content is copied; original Source/authored tokens are comparison-only.
     * Editing requires those original owners still alive and current. */
    const litryn_source *story_source;
    const litryn_authored_result *story_authored;
    const litryn_authored_handle *story_content;
    litryn_publishing_outside outside; /* The story's graph's (litryn_document_identity). */
    /* Optional, borrowed during creation: the view whose realization the driver made the
     * realization from (litryn_content_realization_driven). The view then takes that view's
     * records but for the chunks made again and checks theirs alone (PUBLISHING "Realization by
     * chunk"); when they are not the records it took, it makes them all. */
    const litryn_evaluated_view *last;
} litryn_evaluated_request;

/* A mapping and where its occurrence stands among the calls. */
typedef struct litryn_evaluated_mapping
{
    litryn_text_mapping source;
    litryn_content_placement placed;
} litryn_evaluated_mapping;

typedef struct litryn_evaluated_work
{
    size_t bytes, records, visits, allocations, live_bytes, peak_bytes;
} litryn_evaluated_work;

/* The least of each value a chunk's records carry (UINT64_MAX or SIZE_MAX: none), which
 * snapshot units are written relative to. Origins with a length are kept apart from empty
 * ones, as only the former move with the story. */
typedef struct litryn_evaluated_chunk_bases
{
    litryn_u64 source, empty_source;
    size_t occurrence, construction, context;
} litryn_evaluated_chunk_bases;

static inline litryn_evaluated_chunk_bases
litryn_evaluated_chunk_bases_of(const litryn_text_place *c)
{
    const litryn_text_part *p = c->part;
    return (litryn_evaluated_chunk_bases){
        .source = p->start == SIZE_MAX ? UINT64_MAX : c->base.source + p->start,
        .empty_source = p->empty_start == SIZE_MAX ? UINT64_MAX : c->base.source + p->empty_start,
        .occurrence = litryn_text_place_occurrence_of(c, p->occurrence),
        .construction = p->construction,
        .context = litryn_text_place_context_of(c, p->context)};
}

typedef struct litryn_evaluated_snapshot
{
    litryn_evaluated_identity identity;
    const litryn_source *story_source; /* Comparison-only, never dereferenced by this snapshot. */
    const litryn_authored_result *story_authored;
    litryn_authored_handle story_content; /* Null with no selected story. */
    litryn_publishing_outside outside;    /* What its graph was made from; zero with none. */
    size_t text_length;                   /* Read through litryn_text_bytes_at with `records`. */
    size_t paragraph_count;
    /* Items and mappings are the itemization's chunks, held by the view, not copies: read them
     * through litryn_evaluated_item_at and litryn_evaluated_mapping_at. Unit i of the snapshot is
     * chunk i (paragraph i and the records before it that no paragraph holds), and two views
     * holding the same chunk hold the same records; only their suppliers can differ. */
    litryn_text_itemization_view records; /* No typography: the view's contexts are its own. */
    size_t item_count, mapping_count;
    /* The typography's contexts, which the view holds (litryn_typography_store): their text
     * values (font family, language, maths font) are read by litryn_evaluated_text. */
    const litryn_typography_store *contexts;
    size_t context_count;
    /* Occurrences are the text's as well (litryn_evaluated_occurrence_at), and so are the calls,
     * their placements, declarations and inputs, read of the `records`' chunks
     * (content_calls.h). */
    size_t occurrence_count;
    size_t call_count, component_count, forward_count, field_count;
    litryn_evaluated_work work;
} litryn_evaluated_snapshot;

typedef enum litryn_evaluated_outcome
{
    LITRYN_EVALUATED_PROJECTED,
    LITRYN_EVALUATED_LIMIT
} litryn_evaluated_outcome;

typedef struct litryn_evaluated_report
{
    litryn_evaluated_outcome outcome;
    litryn_evaluated_view *view;
    litryn_evaluated_work work;
    /* Its records taken from the request's last view but for the chunks its realization made
     * again. */
    bool taken;
    litryn_stage_count stage; /* The chunks made. */
} litryn_evaluated_report;

/* Borrow everything only during creation. Own all exported records/bytes afterward. Hold the
 * sealed text and its chunks (the chunk allocator must outlive the view).
 * Publication must be a nonreused host token, not an address/revision. Source
 * handles/origins are metadata only. Caller allocator remains alive. Invalid
 * descriptors and operational failures preserve *out; limits publish no view. */
litryn_result litryn_evaluated_create(litryn_allocator allocator,
                                      const litryn_evaluated_request *request,
                                      litryn_evaluated_report *out);
void litryn_evaluated_destroy(litryn_evaluated_view *view);
litryn_result litryn_evaluated_get(const litryn_evaluated_view *view,
                                   litryn_evaluated_snapshot *out);

/* Context `at` of a snapshot in place, and the context of its paragraph scope (zero for none):
 * NULL and zero past the last. Each read costs the index's depth. */
static inline const litryn_typography_context *
litryn_evaluated_context(const litryn_evaluated_snapshot *v, size_t at)
{
    litryn_typography_cursor cursor = {0};
    return litryn_typography_context_in(v->contexts, &cursor, at);
}

static inline size_t litryn_evaluated_scope(const litryn_evaluated_snapshot *v, size_t at)
{
    const litryn_typography_context *c = litryn_evaluated_context(v, at);
    return c ? litryn_typography_scope(v->contexts, c, at) : 0;
}

/* The bytes a text value of a snapshot's contexts names, as litryn_typography_text_in. */
static inline const unsigned char *litryn_evaluated_text(const litryn_evaluated_snapshot *v,
                                                         litryn_typography_text text)
{
    return litryn_typography_text_in(v->contexts, text);
}

/* The realization a view was made from, as the view holds it: what the driver makes a later
 * realization of the same story from (litryn_content_realize_driven). Borrowed from the view. */
litryn_result litryn_evaluated_realized(const litryn_evaluated_view *view,
                                        litryn_content_realized *out);

/* A run of paragraphs a view made again in place of the last one's: the last view's paragraphs
 * [was_first, was_first + was_count) became the view's [first, first + count), and the occurrences
 * of every paragraph past it, up to the next run, moved by `occurrences` (modular). */
typedef struct litryn_evaluated_run
{
    size_t first, count, was_first, was_count;
    size_t occurrences;
} litryn_evaluated_run;

/* What a view took of the last one (litryn_evaluated_taken_from): the runs of paragraphs the
 * realization made again in place of more or fewer, or of other occurrences' count (`runs`,
 * ascending and apart, the chunk past the last paragraph, made with a run reaching it, among those
 * made), every paragraph between them the last one's moved by the growth of the runs before it;
 * `made` (ascending, borrowed from the view) every chunk made again, those of the runs among them
 * and any other in place of the one at its index. Every other chunk is the one `last` held where
 * it moved, at the bases the realization derived. `edges` (ascending, borrowed likewise) the chunks
 * past which the source moved otherwise than up to them. `moved` when a chunk, occurrence or
 * context past one made again is numbered other than in `last`; without it there are no runs. */
typedef struct litryn_evaluated_taken
{
    const size_t *made;
    size_t made_count;
    const size_t *edges;
    size_t edge_count;
    const litryn_evaluated_run *runs;
    size_t run_count;
    bool moved;
    const litryn_driver_sequence *before;
    const litryn_driver_sequence *after;
} litryn_evaluated_taken;

/* Unaltered chunks between the runs, the individually rebuilt chunks and the
 * edges: every number they give is the last view's, each kind moved by one
 * amount. A cursor borrows one change and can read in any order, including the
 * chunk after the final paragraph. After seek, [first,end) is either
 * held or rebuilt. was_first names its previous position, SIZE_MAX for
 * a resized replacement. On rebuilt intervals a position is only a
 * candidate for comparison. Movement never grants edit authority. */
typedef struct litryn_evaluated_cursor
{
    const litryn_evaluated_taken *taken;
    size_t first, end, was_first, occurrences;
    bool kept;
} litryn_evaluated_cursor;

bool litryn_evaluated_ranges_fit(const litryn_evaluated_taken *taken, size_t was, size_t now);
void litryn_evaluated_seek(litryn_evaluated_cursor *cursor, size_t i);

/* SIZE_MAX for a rebuilt chunk. On a hit cursor->occurrences gives the
 * modular movement of that chunk's occurrences. */
static inline size_t litryn_evaluated_kept(litryn_evaluated_cursor *cursor, size_t i)
{
    if (i < cursor->first || i >= cursor->end)
    {
        litryn_evaluated_seek(cursor, i);
    }
    return cursor->kept ? cursor->was_first + (i - cursor->first) : SIZE_MAX;
}

/* A previous paragraph nominated by the authored owner of this chunk,
 * including its offset when the owner spans several paragraphs. */
size_t litryn_evaluated_previous_paragraph(const void *taken, size_t now);

/* Whether `view` took `last`'s records but for the chunks it made again
 * (litryn_evaluated_request.last), and what it made. */
bool litryn_evaluated_taken_from(const litryn_evaluated_view *view,
                                 const litryn_evaluated_view *last, litryn_evaluated_taken *out);
/* The paragraphs of `paragraphs` a view made again of the last view's, as `taken` states them,
 * in `runs` (litryn_evaluated_run, emptied first, ascending and apart): its runs, each other chunk
 * it made again a run of one, runs that touch joined, and a run that made none of the last view's
 * paragraphs again joined with the paragraph before it (else after it), which leaves a place to
 * derive from. False in *ranged when there is none or a run does not fit. */
litryn_result litryn_evaluated_paragraph_runs(const litryn_evaluated_taken *taken,
                                              size_t paragraphs, litryn_vector *runs, bool *ranged);
/* Whether two views hold the same records, contexts, occurrences, bases and charged work: the
 * oracle for a view that took the last one's (litryn_evaluated_request.last). */
bool litryn_evaluated_equal(const litryn_evaluated_view *a, const litryn_evaluated_view *b);
/* Frame construction only: the original materialized input must still be alive.
 * Detached read-only queries never consult this transient association token. */
litryn_result litryn_evaluated_validate_input(const litryn_evaluated_view *,
                                              const litryn_text_itemization *);

static inline litryn_text_item litryn_evaluated_item_at(const litryn_evaluated_snapshot *s,
                                                        litryn_text_cursor *at, size_t i)
{
    return litryn_text_item_at(&s->records, at, i);
}

/* Occurrence i, less than the count. */
static inline litryn_content_occurrence
litryn_evaluated_occurrence_at(const litryn_evaluated_snapshot *s, litryn_content_cursor *at,
                               size_t i)
{
    return litryn_content_occurrence_at(s->records.chunks, at, i);
}

static inline litryn_content_placement
litryn_evaluated_placement_at(const litryn_evaluated_snapshot *s, litryn_content_cursor *at,
                              size_t occurrence)
{
    return s->call_count ? litryn_content_placement_at(s->records.chunks, at, occurrence)
                         : litryn_content_unplaced();
}

/* Where placement `component` is written: the whole of its call. */
static inline litryn_authored_origin
litryn_evaluated_component_origin(const litryn_evaluated_snapshot *s, size_t component)
{
    litryn_content_cursor at = {0};
    const size_t call = litryn_content_component_at(s->records.chunks, &at, component).call;
    return litryn_content_call_at(s->records.chunks, &at, call).whole;
}

/* A reader's place among the mappings, zero before its first read. */
typedef struct litryn_evaluated_mapping_cursor
{
    litryn_text_cursor chunk;
    litryn_content_cursor occurrence;
} litryn_evaluated_mapping_cursor;

static inline litryn_evaluated_mapping
litryn_evaluated_mapping_at(const litryn_evaluated_snapshot *s, litryn_evaluated_mapping_cursor *at,
                            size_t i)
{
    const litryn_text_mapping m = litryn_text_mapping_at(&s->records, &at->chunk, i);
    return (litryn_evaluated_mapping){
        .source = m,
        .placed = litryn_evaluated_placement_at(s, &at->occurrence, m.owner.occurrence)};
}

/* Where mapping `i` is written: its own bytes, else the call whose component made it; where it is
 * neither, the nearest text after it that is written, else before it: a list marker's is its
 * item's. */
litryn_authored_origin litryn_evaluated_written(const litryn_evaluated_snapshot *, size_t i);

/* A walk of the runs that are no text, each a mapping standing as one U+FFFD (LANGUAGE "Problems
 * and their stand-ins", 3380). Zero but for its view before the first; reads only the paragraphs
 * that hold one. */
typedef struct litryn_evaluated_no_text
{
    const litryn_evaluated_snapshot *view;
    litryn_text_cursor chunk;
    size_t paragraph, mapping, end; /* The paragraph to look on from, and what is left of one. */
} litryn_evaluated_no_text;

/* The next one and which mapping it is; false after the last. */
bool litryn_evaluated_no_text_next(litryn_evaluated_no_text *, litryn_text_mapping *out, size_t *i);
#endif
