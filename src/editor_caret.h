#ifndef LITRYN_EDITOR_CARET_H
#define LITRYN_EDITOR_CARET_H

#include "authored_selection.h"
#include "editor_view.h"

#define LITRYN_EDITOR_CARET_VERSION UINT32_C(2)

typedef enum litryn_editor_caret_disposition
{
    LITRYN_EDITOR_CARET_INTERACTIVE = 0,
    LITRYN_EDITOR_CARET_UNSUPPORTED
} litryn_editor_caret_disposition;

typedef enum litryn_editor_caret_reason
{
    LITRYN_EDITOR_CARET_REASON_NONE = 0,
    LITRYN_EDITOR_CARET_REASON_INVALID_UTF8,
    LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_FRAGMENT,
    LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_BLOCK,
    LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY,
    LITRYN_EDITOR_CARET_REASON_NO_EMPTY_INSERTION
} litryn_editor_caret_reason;

typedef struct litryn_editor_caret_stop
{
    size_t run;
    size_t block;
    size_t display_byte_offset;
    size_t scalar_ordinal;
    litryn_authored_edit_caret source;
} litryn_editor_caret_stop;

typedef struct litryn_editor_caret_measurement
{
    size_t source_bytes_inspected;
    size_t display_bytes;
    size_t scalar_stops_emitted;
    size_t allocation_calls;
    size_t allocated_bytes;
    size_t live_bytes;
} litryn_editor_caret_measurement;

/* One-result queries do not promise scalar rank or stop count. */
typedef enum litryn_editor_caret_query_disposition
{
    LITRYN_EDITOR_CARET_QUERY_FOUND = 0,
    LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY,
    LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE
} litryn_editor_caret_query_disposition;

typedef struct litryn_editor_caret_candidate
{
    size_t run;
    size_t block;
    size_t display_byte_offset;
    litryn_authored_edit_caret source;
} litryn_editor_caret_candidate;

typedef struct litryn_editor_caret_query_measurement
{
    size_t queries;
    /* Actual repeated persistent record-lookup work, separate from the source
     * directory search in location_measurement. No traversal cursor is implied. */
    size_t record_directory_nodes, record_page_owners;
    size_t ordinary_fragments_inspected;
    size_t literal_passes;
    size_t literal_bytes_inspected;
    size_t source_spans_visited;
    size_t candidates_produced;
    size_t allocation_calls;
    size_t allocated_bytes;
    size_t scan_state_bytes; /* sizeof decoder/query state, NOT total stack usage. */
} litryn_editor_caret_query_measurement;

/* No allocation or retained state. Inputs are borrowed only during the call.
 * The candidate is revision-local metadata, not an anchor. Whole-run LiteralBytes
 * validity precedes display-boundary lookup, including out-of-range requests.
 * Source queries validate identity/revision/affinity and whole-source bounds;
 * a coordinate outside this run returns NO_EXACT_BOUNDARY without decoding it.
 * Inside the run, invalid UTF-8 precedes boundary/affinity mismatch.
 * Required outputs are disposition/reason/candidate; measurement is optional.
 * Operational errors leave ALL outputs unchanged. Successful misses publish
 * disposition/reason/measurement only. NONE is the reason for an exact miss.
 * Association has the existing view/SourceSet contract, not stronger identity. */
litryn_result litryn_editor_caret_query_display(
    const litryn_editor_view *view, size_t run, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    size_t display_byte_offset, litryn_editor_caret_query_disposition *out_disposition,
    litryn_editor_caret_reason *out_reason, litryn_editor_caret_candidate *out_candidate,
    litryn_editor_caret_query_measurement *out_measurement);
litryn_result litryn_editor_caret_query_source(
    const litryn_editor_view *view, size_t run, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    litryn_authored_edit_caret caret, litryn_editor_caret_query_disposition *out_disposition,
    litryn_editor_caret_reason *out_reason, litryn_editor_caret_candidate *out_candidate,
    litryn_editor_caret_query_measurement *out_measurement);

typedef enum litryn_editor_visual_target_kind
{
    LITRYN_EDITOR_VISUAL_RUN = 0,
    LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
    /* index is an engine-issued current source boundary, not a Text/run index. */
    LITRYN_EDITOR_VISUAL_PARAGRAPH_START,
    /* Selection-only: index is a current block; offset 0/1 means before/after. */
    LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY
} litryn_editor_visual_target_kind;

typedef struct litryn_editor_visual_target
{
    litryn_editor_visual_target_kind kind;
    size_t index;
    size_t display_byte_offset;
} litryn_editor_visual_target;

typedef enum litryn_editor_caret_location_disposition
{
    LITRYN_EDITOR_CARET_LOCATION_FOUND = 0,
    LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND
} litryn_editor_caret_location_disposition;

typedef enum litryn_editor_caret_location_reason
{
    LITRYN_EDITOR_CARET_LOCATION_REASON_NONE = 0,
    LITRYN_EDITOR_CARET_LOCATION_REASON_NO_BLOCK,
    LITRYN_EDITOR_CARET_LOCATION_REASON_UNSUPPORTED_BLOCK,
    LITRYN_EDITOR_CARET_LOCATION_REASON_NONINTERACTIVE_RUN,
    LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP
} litryn_editor_caret_location_reason;

typedef struct litryn_editor_caret_location_measurement
{
    size_t block_records_probed;
    size_t directory_nodes_probed;
    size_t page_owners_probed;
    size_t run_records_probed;
    size_t caret_maps_built;
    litryn_editor_caret_query_measurement query;
} litryn_editor_caret_location_measurement;

typedef struct litryn_editor_caret_map litryn_editor_caret_map;

/* Builds stops for exactly one presentation run. Construction borrows view and
 * source only for the call. The map owns its stops and borrows only its allocator
 * through destruction. It is tied to one SourceId/revision, not an anchor. A
 * valid non-interactive run publishes an UNSUPPORTED map and reason; operational
 * failure leaves out_map unchanged. */
litryn_result litryn_editor_caret_map_create(litryn_allocator allocator,
                                             const litryn_editor_view *view, size_t run,
                                             const litryn_source *source,
                                             litryn_source_id source_id, litryn_u64 revision,
                                             size_t source_length,
                                             litryn_editor_caret_map **out_map);
void litryn_editor_caret_map_destroy(litryn_editor_caret_map *map);

litryn_u32 litryn_editor_caret_map_version(const litryn_editor_caret_map *map);
litryn_editor_caret_disposition
litryn_editor_caret_map_disposition(const litryn_editor_caret_map *map);
litryn_editor_caret_reason litryn_editor_caret_map_reason(const litryn_editor_caret_map *map);
size_t litryn_editor_caret_map_stop_count(const litryn_editor_caret_map *map);
litryn_result litryn_editor_caret_map_stop(const litryn_editor_caret_map *map, size_t index,
                                           litryn_editor_caret_stop *out_stop);
bool litryn_editor_caret_map_find_display(const litryn_editor_caret_map *map,
                                          size_t display_byte_offset,
                                          litryn_editor_caret_stop *out_stop);
litryn_editor_caret_measurement
litryn_editor_caret_map_measurement(const litryn_editor_caret_map *map);

/* Confirms that a source still has the map's SourceId/revision/length metadata.
 * Equal metadata cannot establish persistent identity between unrelated source
 * objects; hosts retain the same association discipline as authored/profile use. */
litryn_result litryn_editor_caret_map_validate_source(const litryn_editor_caret_map *map,
                                                      const litryn_source *source,
                                                      litryn_source_id source_id,
                                                      litryn_u64 revision, size_t source_length);

/* Returns the one source-linked presentation caret for an empty block. A
 * nonempty, unsupported, or insertion-less block returns OK with UNSUPPORTED and
 * leaves out_caret unchanged. This does not promise that an editing command will
 * accept the same source interior. A BLANKLINE block instead anchors its one
 * replacement target at the real command start; it has no body interior. */
litryn_result litryn_editor_caret_empty_block(const litryn_editor_view *view, size_t block,
                                              const litryn_source *source,
                                              litryn_source_id source_id, litryn_u64 revision,
                                              size_t source_length,
                                              litryn_editor_caret_disposition *out_disposition,
                                              litryn_editor_caret_reason *out_reason,
                                              litryn_authored_edit_caret *out_caret);

/* Locates one exact current source caret in a rebuilt view. The search probes
 * ordered block/run origins and streams exact queries only for likely runs. It does
 * not return geometry, snap to a neighbor, or create a persistent anchor. A
 * valid unrepresentable caret publishes NOT_FOUND and leaves out_target unchanged. */
litryn_result litryn_editor_caret_locate_source(
    litryn_allocator allocator, const litryn_editor_view *view, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    litryn_authored_edit_caret caret, litryn_editor_caret_location_disposition *out_disposition,
    litryn_editor_caret_location_reason *out_reason, litryn_editor_visual_target *out_target,
    litryn_editor_caret_location_measurement *out_measurement);

/* Selection mapping is distinct from canonical collapsed stops. At a validated
 * strictly interior LiteralBytes scalar boundary either requested affinity has a
 * source side. At run/atomic-fragment edges only BEFORE_NEXT at the start and
 * AFTER_PREVIOUS at the end are supported. No alternate-affinity query is used.
 * Text endpoints require current projected runs. Structural before/after-block
 * and real empty-marker endpoints carry distinct selection-only roles; opaque
 * interiors never become Text. Whole relied-on literal runs are validated.
 * Identity pointers are comparison tokens; these values own nothing. The exact
 * view/result/source must remain alive when validating/reusing a mapping. They are
 * revision-local and must never be passed as canonical collapsed action targets
 * without re-resolving that action's own source/affinity contract. */
typedef struct litryn_editor_selection_endpoint
{
    const litryn_editor_view *view;
    const litryn_authored_result *result;
    const litryn_source *source_identity;
    size_t source_length;
    litryn_authored_edit_caret source;
    litryn_editor_visual_target target;
} litryn_editor_selection_endpoint;

typedef struct litryn_editor_selection_range
{
    litryn_authored_edit_post_selection selection;
    litryn_editor_selection_endpoint endpoints[2];
} litryn_editor_selection_range;

typedef enum litryn_editor_selection_disposition
{
    LITRYN_EDITOR_SELECTION_MAPPED,
    LITRYN_EDITOR_SELECTION_UNSUPPORTED
} litryn_editor_selection_disposition;

typedef enum litryn_editor_selection_reason
{
    LITRYN_EDITOR_SELECTION_NONE,
    LITRYN_EDITOR_SELECTION_START,
    LITRYN_EDITOR_SELECTION_END,
    LITRYN_EDITOR_SELECTION_SHAPE
} litryn_editor_selection_reason;

typedef struct litryn_editor_selection_measurement
{
    litryn_editor_caret_location_measurement endpoints[2];
    litryn_editor_caret_location_measurement extent;
} litryn_editor_selection_measurement;

/* Normalized displayed endpoints, never source offsets. Direction belongs to
 * transient host state. Interior mutation permissions are command refinements. */
typedef struct litryn_editor_visual_range
{
    litryn_editor_visual_target start;
    litryn_editor_visual_target end;
} litryn_editor_visual_range;

/* Operation-specific complete visible Paragraph endpoints, not a same-Text
 * source range or an editable source envelope. Borrows the exact current
 * view/result/source through use. Structural eligibility and Unicode validation
 * remain the clear action's responsibility. Misses preserve this output. */
typedef struct litryn_editor_paragraph_clear_selection
{
    litryn_authored_handle paragraph;
    litryn_editor_selection_endpoint endpoints[2];
} litryn_editor_paragraph_clear_selection;

litryn_result litryn_editor_paragraph_clear_resolve_display(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_editor_visual_range visual,
    litryn_editor_selection_disposition *out_disposition,
    litryn_editor_paragraph_clear_selection *out_selection,
    litryn_editor_selection_measurement *out_measurement);

litryn_result litryn_editor_selection_resolve_display(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_editor_visual_range visual,
    litryn_editor_selection_disposition *out_disposition, litryn_editor_selection_range *out_range,
    litryn_editor_selection_measurement *out_measurement);

/* No allocation. Exact source object/result/view association, including when
 * unrelated sources have equal bytes and revision metadata. Successful misses
 * leave endpoint/range outputs unchanged. Errors leave ALL outputs unchanged. */
litryn_result litryn_editor_selection_locate_endpoint(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_authored_edit_caret caret,
    litryn_editor_caret_location_disposition *out_disposition,
    litryn_editor_caret_location_reason *out_reason, litryn_editor_selection_endpoint *out_endpoint,
    litryn_editor_caret_location_measurement *out_measurement);

/* All-or-nothing pair of current document endpoints in source/display order.
 * Interior ownership is deliberately not an endpoint-mapping predicate. The
 * enclosing source interval is not an editable envelope or grapheme permission.
 * Unsupported mapping never alters the authoritative input selection. */
/* Refines a range returned by either mapper on the same live association. No
 * allocation; validates participating fragments and source continuity. Callers
 * must not pass an unvalidated/modified range or use it after publication. */
litryn_result
litryn_editor_selection_same_text(const litryn_editor_selection_range *range, bool *out_supported,
                                  litryn_editor_caret_location_measurement *out_measurement);

litryn_result litryn_editor_selection_map_range(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, size_t source_length,
    litryn_authored_edit_post_selection selection,
    litryn_editor_selection_disposition *out_disposition,
    litryn_editor_selection_reason *out_reason, litryn_editor_selection_range *out_range,
    litryn_editor_selection_measurement *out_measurement);

#endif
