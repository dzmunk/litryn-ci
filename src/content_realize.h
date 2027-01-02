#ifndef LITRYN_CONTENT_REALIZE_H
#define LITRYN_CONTENT_REALIZE_H
#include "chunk_driver.h"
#include "content_occurrences.h"
#include "content_value.h"
#include "edit_map.h"
#include "label_digits.h"
#include "publishing.h"
#include "stage_work.h"
#include "text_itemize.h"

typedef struct litryn_content_realization litryn_content_realization;
typedef struct litryn_content_assembly litryn_content_assembly;
typedef struct litryn_content_realize_report litryn_content_realize_report;

typedef struct litryn_content_realize_limits
{
    size_t visits, inspected_bytes, records, logical_bytes, depth, storage_bytes, persistent_empty;
} litryn_content_realize_limits;

/* A call in text with an option or value in error, or where nothing of its kind may stand, whose
 * bytes stand in for it (LANGUAGE "Problems and their stand-ins"): the problem, unless its graph
 * lists that one. */
typedef struct litryn_content_stand_in
{
    litryn_authored_handle call;
    bool listed, blank; /* `blank`: as one U+FFFD, not as its bytes. */
    litryn_content_issue issue;
} litryn_content_stand_in;

/* Those of a document, by node, ascending: the list of what evaluates it, in which every reader
 * finds one as soon as it is there (litryn_content_refused_fn). Of two lists of `since` alike, zero
 * for none, every call no edit between them touched stands in both or in neither. */
typedef struct litryn_content_stand_ins
{
    const litryn_content_stand_in *items;
    size_t count;
    litryn_u64 since;
} litryn_content_stand_ins;

/* Text that layout failed at, which stands in for it to be laid out (LANGUAGE "Problems and their
 * stand-ins", 3443): `calls`, by node, ascending, beside those of the document's `stand_ins`, and
 * the text written in the places `blank`, each run of it one U+FFFD. Where layout fails next, the
 * places of `reach` paragraphs are told. */
typedef struct litryn_content_unset
{
    const litryn_content_stand_in *calls;
    size_t call_count;
    const litryn_text_blank *blank;
    size_t blank_count, reach;
    bool no_maths; /* Each formula too: no face sets maths (3153). */
} litryn_content_unset;

typedef struct litryn_content_document_context
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    const litryn_publishing *publishing; /* Optional validated graph; borrowed during operation. */
    size_t story; /* Graph-local selected story, only with publishing; never edit authority. */
    /* Optional evaluated index replacing the graph's source-derived one: what reached calls
     * produced, with its numbers. Borrowed during operation; never edit authority. */
    const litryn_semantic_index *semantics;
    /* Optional, with no evaluated index: the numbers of the graph's index at revision
     * `semantic_revision`, against which a realization driven from that revision states what
     * changed (litryn_semantic_changes_state). Borrowed during operation. */
    const litryn_semantic_numbers *semantic_last;
    litryn_u64 semantic_revision;
    const litryn_content_unset *unset; /* Optional, borrowed during operation. */
    /* Optional: what the pages answer to the text an artwork repeats on them (page_answers.h),
     * where what it asks is recorded. NULL where layout has not placed the text owners, whose
     * headings its running heads read. */
    struct litryn_page_answers *answers;
    /* Optional: the pages page references read, where the last settle pass set their targets,
     * and where what they read is recorded (LANGUAGE §12). NULL: every one is assumed. */
    const litryn_semantic_pages *pages;
    /* Optional: what Lua in text made, which every graph composing this document draws
     * (litryn_document_semantics_pictures). Borrowed during operation. */
    const litryn_publishing_pictures *pictures;
    /* Optional: what Lua gave the calls in the document's options so far, which every graph built
     * for it reads and adds to, so that none of them runs twice (litryn_preview_graph). */
    litryn_publishing_lua_values *lua_values;
    /* Optional: the book that `authored` is of, which says which \\includes took no file in, for
     * every graph built for it. Borrowed during operation. */
    const litryn_library_book *book;
    /* Optional: says which digits of a paragraph's labels its text holds itself. The others are
     * read where the text is shown (litryn_text_digits), so a number that changes in those alone,
     * to one of as many digits, leaves its paragraph as it was. One answer for the same paragraph
     * as long as a realization is driven from another. Without it every digit is text like any
     * other. */
    litryn_label_digits_fn digits;
    void *digits_user;
    /* A control: typography shares no record between contexts (litryn_typography_request). */
    bool distinct_contexts;
    /* Optional: the calls evaluation found in error, those its semantics hold as not run to their
     * end first (litryn_document_semantics_stopped). */
    const litryn_content_stand_ins *stand_ins;
} litryn_content_document_context;

/* Told what a walk of a text is refused for, as its realization reports it, with no result and no
 * work, its subject's call numbered as `walk`, its assembly, numbers its own. *mended where
 * something stands in for that now, or the option it is of is left out, as the document's context
 * says from then on (its `stand_ins`, its `publishing`). The realization is refused all the same,
 * but what follows in the text is then read for what else it is refused for, nothing of it set:
 * each is told as the first is, in the text's order. */
typedef litryn_result (*litryn_content_refused_fn)(void *user, const litryn_content_assembly *walk,
                                                   const litryn_content_realize_report *,
                                                   bool *mended);

typedef struct litryn_content_realize_request
{
    const litryn_content_value *value;
    const litryn_content_assembly *assembly; /* Exactly one of value or completed assembly. */
    litryn_content_handle root;
    litryn_u64
        identity; /* Caller identity for this immutable native value, not a global registry. */
    litryn_typography_baseline baseline;
    const litryn_content_document_context *document; /* Optional defaults, never inferred. */
    /* Optional, for the document's `digits`: the composition of its paragraphs with none of their
     * own, and the table its amounts are in. */
    const litryn_composition_spec *composition;
    const litryn_protrusion_tables *amounts;
    const litryn_content_binding *bindings;
    size_t binding_count;
    bool inline_only;
    litryn_content_realize_limits limits; /* Every limit is positive. */
    litryn_text_reuse text;            /* Optional: keep the previous itemization's paragraphs. */
    litryn_content_refused_fn refused; /* Optional, of an assembly. */
    void *user;
} litryn_content_realize_request;

typedef enum litryn_content_realize_outcome
{
    LITRYN_CONTENT_REALIZED,
    LITRYN_CONTENT_REALIZE_UNAVAILABLE_REFERENCE,
    LITRYN_CONTENT_REALIZE_DOCUMENT_REQUIRED,
    LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT,
    LITRYN_CONTENT_REALIZE_INVALID_PRESENTATION,
    LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT,
    LITRYN_CONTENT_REALIZE_INLINE_ONLY,
    LITRYN_CONTENT_REALIZE_LIMIT
} litryn_content_realize_outcome;

typedef struct litryn_content_realize_work
{
    size_t bindings, native_visits, authored_visits, fragments, references;
    size_t generated_bytes; /* Admitted generated Text bytes, including suppressed text. */
    size_t source_bytes; /* Materialized authored fragment reads; property/quantity reads below. */
    size_t depth;
    size_t allocations, peak_bytes;
    litryn_flow_budget flow;
    litryn_typography_work typography;
} litryn_content_realize_work;

struct litryn_content_realize_report
{
    litryn_content_realize_outcome outcome;
    litryn_content_realization *result;
    bool has_occurrence;
    litryn_content_occurrence subject;       /* Copied diagnostic, valid without a partial graph. */
    litryn_authored_handle authored_subject; /* Property/structure supplier on authored refusal. */
    litryn_typography_outcome typography_outcome;
    litryn_typography_property property;
    litryn_quantity_outcome quantity_outcome;
    litryn_flow_limit limit;
    litryn_content_realize_work work;
};

/* The call borrows immutable value/source/snapshot/bindings only while building.
 * Output owns all materialized bytes, property strings, occurrences and mappings;
 * no graph/source/VM pointer survives. Authored handles are metadata, not retained
 * snapshots or writable targets. Embedded typography retains copied association
 * metadata but no snapshot pointer; authored-only traversal APIs decline it.
 * Typesetting borrows the returned itemization and must die first.
 * Operational errors preserve *out. Semantic refusal publishes only the report.
 * Caller allocator remains live through destruction; no callback but `refused` may mutate inputs.
 */
litryn_result litryn_content_realize(litryn_allocator allocator,
                                     const litryn_content_realize_request *request,
                                     litryn_content_realize_report *out);
/* Validate baseline/root defaults without traversing source content. Successful
 * report has no result; all temporary contexts are destroyed. */
litryn_result litryn_content_context_validate(litryn_allocator allocator,
                                              const litryn_content_document_context *document,
                                              litryn_typography_baseline baseline,
                                              litryn_content_realize_limits limits,
                                              litryn_content_realize_report *out);

/* A realization's chunks as the incremental driver walks them (chunk_driver.h): one per
 * itemization chunk, in its order, each known by the authored node it is made from (1 + the handle
 * of the paragraph or other child of the innermost \\block, quote, list, item or text it stands in;
 * a note's body where it is collected is known apart from its mark's node; zero for none), with the
 * numbers and values its generated texts read (an entry's by its element's number, written or made
 * by a call: litryn_semantic_element). A walk stops and goes on only at the text's cuts
 * (LITRYN_CONTENT_CHUNK_CUT): the chunks from one to the next, a run, are made together. What a run
 * holds of the text is counted on its first chunk in these spaces, so where a byte or a note stands
 * is found as a prefix sum: the bytes of the text's own body, a call's its own once whatever it
 * shows, and its notes by the marks met and the bodies collected, the k-th body of a kind the k-th
 * mark's; and the bytes of the notes whose bodies were gone through where those are collected, each
 * as long as it is written. */
enum
{
    LITRYN_CONTENT_CHUNK_SOURCE,
    LITRYN_CONTENT_CHUNK_FOOTNOTE_MARKS,
    LITRYN_CONTENT_CHUNK_FOOTNOTE_BODIES,
    LITRYN_CONTENT_CHUNK_ENDNOTE_MARKS,
    LITRYN_CONTENT_CHUNK_ENDNOTE_BODIES,
    LITRYN_CONTENT_CHUNK_NOTE_SOURCE
};

/* Folded by the driver. */
enum
{
    /* The first chunk after a cut. */
    LITRYN_CONTENT_CHUNK_CUT = 1u,
    /* The first of a run an \\endnotes is entered in: it or the runs after it, until the next such
     * one, hold the bodies of the endnotes met since the one before it. */
    LITRYN_CONTENT_CHUNK_COLLECTS = 2u
};

/* The story's last realization as the view made from it holds it (litryn_evaluated_snapshot), for
 * a realization the driver makes from it (PUBLISHING "Realization by chunk"). Borrowed during the
 * call. */
typedef struct litryn_content_realized
{
    /* Its itemization: bytes, chunks with their paragraphs, suppliers and occurrences; no
     * typography. */
    litryn_text_itemization_view records;
    const litryn_typography_store *store; /* Its contexts. */
    /* Its chunks as the driver walks them (litryn_content_realization_chunks); NULL when it
     * declares none. */
    const litryn_driver_sequence *chunks;
    size_t text_start; /* litryn_content_realization_text_start. */
} litryn_content_realized;

/* The length its story's text had, which its chunks hold; zero with no chunks. */
size_t litryn_content_realized_length(const litryn_content_realized *);

/* How the driver made a realization from the last one (litryn_content_realize_driven), or the
 * first reason it did not. */
typedef enum litryn_content_drive_outcome
{
    LITRYN_CONTENT_DRIVE_NONE,  /* Not asked: no statement, or no last realization to take. */
    LITRYN_CONTENT_DRIVE_TAKEN, /* Every chunk but those made again taken from the last. */
    LITRYN_CONTENT_DRIVE_STORY, /* The last realization declares no chunks. */
    LITRYN_CONTENT_DRIVE_TEXT,  /* A change is not inside the story's text, or that is another. */
    LITRYN_CONTENT_DRIVE_CHUNK, /* A walk met what no chunk may declare. */
    /* A walk refused what stands there (litryn_content_drive_request.refused). */
    LITRYN_CONTENT_DRIVE_REFUSED,
    LITRYN_CONTENT_DRIVE_OUTCOMES
} litryn_content_drive_outcome;

typedef struct litryn_content_drive_request
{
    const litryn_content_realized *last;
    const litryn_source *source;
    const litryn_authored_result *authored;
    /* The story's document context, baseline and assembly as a full realization reads them: what
     * a walk of the text resumed where a chunk begins reads (its source, revision and length, the
     * caller's identity and its calls' limit). */
    const litryn_content_document_context *document;
    litryn_typography_baseline baseline;
    const litryn_composition_spec *composition; /* As a full one's. */
    const litryn_protrusion_tables *amounts;
    litryn_u64 revision, identity;
    size_t source_length, calls;
    /* The numbers the story's generated texts read now: its document's evaluated index, or its
     * graph's. */
    const litryn_semantic_index *semantics;
    /* Optional: what changed in it since the last realization's revision (litryn_semantic_changes,
     * stated since that revision): only the numbers it names are read again, and every page; NULL,
     * every number too. */
    const litryn_semantic_changes *changes;
    /* The story's text, the node of the last realization's first occurrence. Every byte of it
     * changed since then, and every node in it replaced or made, one that holds others with where
     * it begins (litryn_authored_reuse_changes), lies in one of the `touched` ranges, in order and
     * apart in the last realization's source. Every other node in it with a byte outside them, and
     * every node round one, kept its handle, the text among them (an edit never gives a live node
     * another). What stands outside the text may have changed: of it only the numbers, titles, ids
     * and pages its chunks read by name are read again, and what is named below, so everything
     * else it reads, a `\\let` value among them, is the last realization's. */
    litryn_authored_handle text;
    const litryn_edit_range *touched;
    size_t touched_count;
    /* The declared styles whose own values may have changed (litryn_content_style_name) and the
     * pictures whose natural sizes did (litryn_content_drawn_name), by name, ascending: every chunk
     * made from one is made again, and nothing is taken where all of the text stands in one. The
     * graph's styles are those they were, in the same order, and each applies to and builds on what
     * it did. */
    const litryn_u64 *renewed;
    size_t renewed_count;
    /* Its locate and chunks: how a chunk is made again. What one may be is `last`'s. */
    litryn_text_reuse reuse;
    litryn_content_realize_limits limits;
    /* Supplies the call a walk asks for (litryn_content_assembly_supply), what it supplies alive as
     * long as the drive; *answered false for one it does not, which a full realization then makes.
     * NULL answers none. */
    litryn_result (*answer)(void *user, litryn_content_assembly *walk, bool *answered);
    /* Optional: told what the walks refuse, the text's first refusal first, for what is not walked
     * was realized before. Where one is mended, what follows is read to where that walk would have
     * ended, and the text's changes past it are not. */
    litryn_content_refused_fn refused;
    void *user;
} litryn_content_drive_request;

/* What a story's text fills of its file: its body, or all of a Content with no braces. */
litryn_result litryn_content_text_extent(const litryn_authored_result *authored,
                                         litryn_authored_handle text, litryn_authored_origin *out);
/* A realization equal to a full one of the story when the request's statement holds, made by the
 * driver: the text walked again from the place before each touched range, and before each chunk
 * reading a number that changed, inside whatever is open there, to the first place after it where
 * the last realization stood alike (PUBLISHING "Realization by chunk"); every other chunk, with its
 * occurrences and contexts, taken from the last. NULL in *out with the reason when the last one or
 * the edit is not one it takes. The result is detached as litryn_content_realize's is. */
litryn_result litryn_content_realize_driven(litryn_allocator allocator,
                                            const litryn_content_drive_request *request,
                                            litryn_content_drive_outcome *outcome,
                                            litryn_content_realization **out);
/* Its chunks as the driver walks them, held by the realization; NULL when it declares none: a call
 * or a problem is written outside the text, a call makes a note or collects endnotes, or a
 * generated text reads what no declared name gives (a running head). */
const litryn_driver_sequence *
litryn_content_realization_chunks(const litryn_content_realization *result);
/* Of a realization's chunks (litryn_content_realization_chunks): the declared styles they were made
 * from, by their places among the graph's (size_t), ascending, appended to `out`; whether one may
 * follow any of them, as a call that stands in as its bytes for what it was refused for does;
 * whether one reads a picture's natural size; and whether one reads a number, title, id, page or
 * shared value of the document's by name. */
litryn_result litryn_content_styles_read(const litryn_driver_sequence *chunks, litryn_vector *out);
bool litryn_content_reads_every_style(const litryn_driver_sequence *chunks);
bool litryn_content_reads_drawn(const litryn_driver_sequence *chunks);
bool litryn_content_reads_index(const litryn_driver_sequence *chunks);
/* The names a chunk reads declared style `style` by, its place among the graph's, and the natural
 * size of the picture an object names (litryn_publishing_artwork_is): every style's before every
 * picture's. */
litryn_u64 litryn_content_style_name(size_t style);
litryn_u64 litryn_content_drawn_name(const char *picture);
/* The byte its story's text began at (litryn_content_text_extent), which every place in it is
 * after; zero for a realization of no story's. */
size_t litryn_content_realization_text_start(const litryn_content_realization *result);

/* What the driver made again of a text (litryn_content_realize_driven), held by the realization:
 * `made`, the chunks its walks made, ascending, every other chunk the last one's where the edit
 * moved it, by reference; `edges`, ascending, the chunks past which the source moved otherwise than
 * up to them (litryn_text_build_take); and the edit in every numbering (a run of its source for
 * each range touched, after one for all that stands before the text where that begins at another
 * byte now, and one of its text, items, mappings, occurrences, contexts and chunks for each run of
 * walks). */
typedef struct litryn_content_driven
{
    const size_t *made;
    size_t made_count;
    const size_t *edges;
    size_t edge_count;
    const litryn_edit_map *map;
} litryn_content_driven;

/* For a realization the driver made from the text whose chunks are `from`. False for one made in
 * full, or from another. */
bool litryn_content_realization_driven(const litryn_content_realization *result,
                                       const litryn_text_sequence *from,
                                       litryn_content_driven *out);
/* Whether the driver made it and found every value its chunks read (a generated number, an
 * entry's page, a listing) as the last one's: what the text shows of others is as it was. */
bool litryn_content_realization_reads_kept(const litryn_content_realization *result);

/* A \\page-number or doc.page_number of a story's own text (LANGUAGE §12) that is set as text. */
typedef struct litryn_content_page_field
{
    size_t paragraph, logical_start; /* Where in the text that begins. */
    const char *key;                 /* The page table's, of the page it is set on. */
} litryn_content_page_field;

/* All of them in the story of `document`, whose text this is, appended to `out`
 * (litryn_content_page_field), in the text's order, their keys held in `names`: found by the chunks
 * that read a page as one, and of a realization that declares none in every chunk. */
litryn_result
litryn_content_realization_page_fields(const litryn_content_realization *,
                                       const litryn_content_document_context *document,
                                       litryn_held_text *names, litryn_vector *out);
/* What making it did: chunks made, and, where it took a run of the last realization's chunks or
 * contexts by reference, the entries it wrote again (copied). */
litryn_stage_count litryn_content_realization_work(const litryn_content_realization *result);
/* Hold sealed text while a projection uses its records.
 * Only itemization data is retained. The source and typography are construction inputs.
 * The chunk allocator must outlive every holder. Returns NULL for unsealed text. */
typedef struct litryn_sealed_text litryn_sealed_text;
litryn_sealed_text *litryn_content_realization_hold_text(const litryn_content_realization *,
                                                         size_t *bytes);
void litryn_sealed_text_drop(litryn_sealed_text *);

void litryn_content_realization_destroy(litryn_content_realization *result);
const litryn_text_itemization *
litryn_content_realization_items(const litryn_content_realization *result);
size_t litryn_content_realization_occurrence_count(const litryn_content_realization *result);
/* Its occurrence `index`, less than so many (litryn_content_occurrence_at). */
litryn_result litryn_content_realization_occurrence(const litryn_content_realization *result,
                                                    litryn_content_cursor *cursor, size_t index,
                                                    litryn_content_occurrence *out);
#endif
