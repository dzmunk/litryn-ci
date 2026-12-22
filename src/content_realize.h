#ifndef LITRYN_CONTENT_REALIZE_H
#define LITRYN_CONTENT_REALIZE_H
#include "chunk_driver.h"
#include "content_value.h"
#include "edit_map.h"
#include "publishing.h"
#include "stage_work.h"
#include "text_itemize.h"

typedef struct litryn_content_realization litryn_content_realization;
typedef struct litryn_content_assembly litryn_content_assembly;

typedef struct litryn_content_realize_limits
{
    size_t visits, inspected_bytes, records, logical_bytes, depth, storage_bytes, persistent_empty;
} litryn_content_realize_limits;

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
    /* Optional, with no evaluated index: what readers read of the graph's index at revision
     * `semantic_revision` (litryn_semantic_index_reading), the `semantic_reading_length` bytes
     * `semantic_reading`, against which a realization driven from that revision states what
     * changed (litryn_semantic_changes_state). */
    const unsigned char *semantic_reading;
    size_t semantic_reading_length;
    litryn_u64 semantic_revision;
    /* Optional, entries of that index (else the graph's): where its headings were set, for the
     * running heads of repeated text. NULL where layout has not placed the text owners. */
    const litryn_semantic_placements *placements;
    /* Optional: the pages page references read, where the last settle pass set their targets,
     * and where what they read is recorded (LANGUAGE §12). NULL: every one is assumed. */
    const litryn_semantic_pages *pages;
    /* With `pages_stated`: the entries (`#e<entry>`, ascending, each once) whose page in `pages`
     * differs from where the publication the edit is stated since (litryn_document_change.since)
     * set them; every other entry's page is as it was. */
    const size_t *pages_changed;
    size_t pages_changed_count;
    bool pages_stated;
    /* Optional: what Lua in text made, which every graph composing this document draws
     * (litryn_document_semantics_pictures). Borrowed during operation. */
    const litryn_publishing_pictures *pictures;
    /* A control: typography shares no record between contexts (litryn_typography_request). */
    bool distinct_contexts;
    /* Optional, by authored node, what stands in for a problem evaluation found (LANGUAGE
     * "Problems and their stand-ins"): LITRYN_CONTENT_STAND_IN_CALL, a call in text with an option
     * or value in error, as its bytes; LITRYN_CONTENT_STAND_IN_EDGE, an `anchor: top` or `bottom`
     * value where no object at a column's edge stands (a footnote, a table's cell), the object at
     * its anchor line. */
    const unsigned char *stand_in;
    size_t stand_in_count;
} litryn_content_document_context;

#define LITRYN_CONTENT_STAND_IN_CALL 1u
#define LITRYN_CONTENT_STAND_IN_EDGE LITRYN_TYPOGRAPHY_STAND_IN_EDGE

typedef struct litryn_content_realize_request
{
    const litryn_content_value *value;
    const litryn_content_assembly *assembly; /* Exactly one of value or completed assembly. */
    litryn_content_handle root;
    litryn_u64
        identity; /* Caller identity for this immutable native value, not a global registry. */
    litryn_typography_baseline baseline;
    const litryn_content_document_context *document; /* Optional defaults, never inferred. */
    const litryn_content_binding *bindings;
    size_t binding_count;
    bool inline_only;
    litryn_content_realize_limits limits; /* Every limit is positive. */
    litryn_text_reuse text; /* Optional: keep the previous itemization's paragraphs. */
} litryn_content_realize_request;

typedef struct litryn_content_occurrence
{
    litryn_flow_owner owner;
    size_t parent, edge;
    bool invocation; /* Explicit authored call-placement boundary, including empty output. */
    bool forward;    /* Explicit permission declaration, never inferred from a reference. */
    size_t call;     /* Assembly-local call; SIZE_MAX outside a call or standalone realization. */
    litryn_u64 value_identity;
    litryn_content_generator generator;
    bool has_reference;
    size_t reference_call; /* Assembly-local supplier namespace; SIZE_MAX for standalone. */
    litryn_content_reference reference;
    litryn_authored_handle authored; /* AUTHORED only, no retained snapshot. */
    size_t context;
    /* A generated note's body, entered again after its text or under an \\endnotes: 1 + its
     * mark's occurrence, whose call it belongs to; zero otherwise. */
    size_t note_mark;
} litryn_content_occurrence;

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

typedef struct litryn_content_realize_report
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
} litryn_content_realize_report;

/* The call borrows immutable value/source/snapshot/bindings only while building.
 * Output owns all materialized bytes, property strings, occurrences and mappings;
 * no graph/source/VM pointer survives. Authored handles are metadata, not retained
 * snapshots or writable targets. Embedded typography retains copied association
 * metadata but no snapshot pointer; authored-only traversal APIs decline it.
 * Typesetting borrows the returned itemization and must die first.
 * Operational errors preserve *out. Semantic refusal publishes only the report.
 * Caller allocator remains live through destruction; no callbacks may mutate inputs. */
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

/* A realization's chunks as the incremental driver walks them (chunk_driver.h, ROADMAP "One
 * incremental design"): one per itemization chunk, in its order, each known by the authored node
 * it is made from (1 + the handle of the story's item, or of the note whose collected body it
 * holds), its counts in these spaces, and the semantic numbers its generated texts read (by 1 +
 * the node's handle: the node's entry's number). */
enum
{
    LITRYN_CONTENT_CHUNK_BYTES,
    LITRYN_CONTENT_CHUNK_ITEMS,
    LITRYN_CONTENT_CHUNK_MAPPINGS,
    LITRYN_CONTENT_CHUNK_SUPPLIERS,
    LITRYN_CONTENT_CHUNK_BOUNDARIES,
    LITRYN_CONTENT_CHUNK_CONTEXTS
};

/* Folded by the driver. A line in this paragraph needs its marker
 * and target signed even when all text items are held. */
enum
{
    LITRYN_CONTENT_CHUNK_MARKER = 1u
};

/* The story's last realization as the view made from it holds it (litryn_evaluated_snapshot), for
 * a realization the driver makes from it (PUBLISHING "Realization by chunk"). Borrowed during the
 * call. */
typedef struct litryn_content_realized
{
    /* Its itemization: bytes, paragraphs, boundaries, chunks and suppliers; no typography. */
    litryn_text_itemization_view records;
    const litryn_typography_store *store; /* Its contexts. */
    /* Its occurrences, each `stride` bytes after the one before. */
    const unsigned char *occurrences;
    size_t occurrence_count, stride;
    /* Its chunks as the driver walks them (litryn_content_realization_chunks); NULL when it
     * declares none. */
    const litryn_driver_sequence *chunks;
    bool collected; /* litryn_content_realization_collected. */
} litryn_content_realized;

/* How the driver made a realization from the last one (litryn_content_realize_driven), or the
 * first reason it did not. */
typedef enum litryn_content_drive_outcome
{
    LITRYN_CONTENT_DRIVE_NONE,  /* Not asked: no statement, or no last realization to take. */
    LITRYN_CONTENT_DRIVE_TAKEN, /* Every chunk but those made again taken from the last. */
    LITRYN_CONTENT_DRIVE_STORY, /* The last realization declares no chunks. */
    LITRYN_CONTENT_DRIVE_ITEM,  /* The edit is not inside a Text of the item's nodes. */
    LITRYN_CONTENT_DRIVE_CHUNK, /* A chunk the walk makes again is not one made alone. */
    LITRYN_CONTENT_DRIVE_OUTCOMES
} litryn_content_drive_outcome;

/* One splice inside a story's text that the authored update stated
 * (litryn_authored_update_measurement.body_spans and body_paired), in the
 * numbering before the edits: body items [first, first + was) of the text, holding every source
 * byte it changed in [start, end), became `made` items of `length` bytes, each at its place moved
 * by the growth of the splices before it. With `paired` the made items stand node for node for the
 * replaced ones, each with its handle (litryn_authored_update_measurement.body_paired). A list of
 * splices is in order and apart: each begins at or past the one before it ends, in items and in
 * bytes. */
typedef struct litryn_content_splice
{
    size_t first, was, made;
    size_t start, end, length;
    bool paired;
} litryn_content_splice;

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
    litryn_u64 revision, identity;
    size_t source_length, calls;
    /* The numbers the story's generated texts read now: its document's evaluated index, or its
     * graph's. */
    const litryn_semantic_index *semantics;
    /* Optional: what changed in it since the last realization's revision (litryn_semantic_changes,
     * stated since that revision): only the numbers it names are read again; NULL, every one. */
    const litryn_semantic_changes *changes;
    /* With `pages_stated` (and `changes`): the entries whose pages changed since then
     * (litryn_content_document_context.pages_changed); else every page a chunk reads is read. */
    const size_t *pages_changed;
    size_t pages_changed_count;
    bool pages_stated;
    /* The story's text, the node of the last realization's first occurrence, which `splices`
     * changed (in order and apart, `splice_count` of them): the
     * replaced items held the nodes `replaced` names (1 + each handle, in the last realization's
     * authored result), and every other node kept its handle, the story's text among them (an
     * edit never gives a live node another handle). Every source byte changed since is in a
     * splice's bytes. */
    litryn_authored_handle text;
    const litryn_content_splice *splices;
    size_t splice_count;
    const litryn_u64 *replaced;
    size_t replaced_count;
    litryn_text_reuse reuse; /* Its locate and chunks: how a chunk is made again. */
    litryn_content_realize_limits limits;
} litryn_content_drive_request;

/* A realization equal to a full one of the story when the request's statement holds, made by the
 * driver: the chunks of the replaced items' nodes and those a changed number reads made again, each
 * a paragraph made from its logged fragments with its Texts read now (litryn_text_flow_paragraph),
 * or taken where none of its bytes changed; every other chunk, the occurrences and the contexts
 * taken from the last. NULL in *out with the reason when the last one or the edit is not one it
 * takes. The result is detached as litryn_content_realize's is. */
litryn_result litryn_content_realize_driven(litryn_allocator allocator,
                                            const litryn_content_drive_request *request,
                                            litryn_content_drive_outcome *outcome,
                                            litryn_content_realization **out);
/* Its chunks as the driver walks them, held by the realization; NULL when it declares none: a call,
 * a table, an object or maths, a generated text reading what no declared number gives, or a chunk
 * of two items. */
const litryn_driver_sequence *
litryn_content_realization_chunks(const litryn_content_realization *result);
/* Whether its text's notes are collected after it (a footnote's body stands after the text). */
bool litryn_content_realization_collected(const litryn_content_realization *result);
/* For a realization the driver made (litryn_content_realize_driven): the chunks it made again,
 * ascending, every other chunk the last one's at its index; and the edit in every numbering
 * (litryn_edit_map, held by the realization: a run of its source for each splice, and one of its
 * text, items, mappings, suppliers and chunks for each chunk made in place or run of walks). False
 * for a realization made in full. */
bool litryn_content_realization_driven(const litryn_content_realization *result,
                                       const size_t **made, size_t *count,
                                       const litryn_edit_map **map);
/* Whether the driver made it and found every value its chunks read (a generated number, an
 * entry's page, a listing) as the last one's: what the text shows of others is as it was. */
bool litryn_content_realization_reads_kept(const litryn_content_realization *result);
/* What making it did, per chunk: chunks made, and records taken from the last realization's
 * (chunks, occurrences, contexts) copied into its own. */
litryn_stage_count litryn_content_realization_work(const litryn_content_realization *result);
/* The identities of an item's nodes (1 + each handle), its own and every node it holds, its
 * notes among them, appended to `out` (of litryn_u64): what a change replacing the item names
 * (litryn_driver_change). */
litryn_result litryn_content_item_nodes(const litryn_authored_result *authored,
                                        litryn_authored_handle item, litryn_vector *out);
void litryn_content_realization_destroy(litryn_content_realization *result);
const litryn_text_itemization *
litryn_content_realization_items(const litryn_content_realization *result);
size_t litryn_content_realization_occurrence_count(const litryn_content_realization *result);
litryn_result litryn_content_realization_occurrence(const litryn_content_realization *result,
                                                    size_t index, litryn_content_occurrence *out);
#endif
