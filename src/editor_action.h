#ifndef LITRYN_EDITOR_ACTION_H
#define LITRYN_EDITOR_ACTION_H

#include "editor_caret.h"
#include "editor_delete.h"

#define LITRYN_EDITOR_ACTION_VERSION UINT32_C(7)

typedef enum litryn_editor_action_kind
{
    LITRYN_EDITOR_ACTION_INSERT_LITERAL = 0,
    LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK,
    LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
    LITRYN_EDITOR_ACTION_DELETE_FORWARD,
    LITRYN_EDITOR_ACTION_LINE_BREAK
} litryn_editor_action_kind;

typedef enum litryn_editor_action_capability
{
    LITRYN_EDITOR_ACTION_CAPABLE = 0,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_NO_EXACT_CARET,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_EMPTY_PARAGRAPH_BREAK,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_UNDERLYING_EDIT,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_GRAPHEME_BOUNDARY,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION,
    LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_EDGE
} litryn_editor_action_capability;

typedef struct litryn_editor_action_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    const litryn_editor_view *view;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_editor_visual_target target;
    litryn_editor_action_kind kind;
    litryn_authored_edit_line_ending line_ending;

    union
    {
        struct
        {
            const void *bytes;
            size_t length;
        } insert_literal;

        litryn_authored_edit_line_ending paragraph_break;
    } as;
} litryn_editor_action_request;

typedef struct litryn_editor_action_resolution
{
    bool has_source_caret;
    litryn_authored_edit_caret source_caret;
    size_t block;
} litryn_editor_action_resolution;

typedef struct litryn_editor_action_measurement
{
    size_t block_records_queried;
    size_t run_records_queried;
    size_t caret_maps_built;
    litryn_editor_caret_query_measurement caret_query;
    litryn_authored_edit_measurement authored_edit;
    litryn_authored_edit_measurement deletion_ownership;
    litryn_editor_delete_measurement deletion;
    litryn_editor_delete_pass_measurement correction_boundaries[2];
    litryn_editor_delete_pass_measurement join_boundary;
} litryn_editor_action_measurement;

/* Directional correction of a checked source gap/blankline, optionally retaining
 * its initiating outward-EDGE Text. Structural staging and
 * complete outward Unicode validation finish before any output is published. */
litryn_result litryn_editor_paragraph_correction_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_correction_direction direction,
    const litryn_authored_correction_text *retained_text, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_editor_action_measurement *out_measurement);

/* Resolves one current visual target and delegates to the existing authored
 * planner. It publishes the same owned edit plan; no view, map, source span, CST,
 * or authored record is retained by that plan. Valid unsupported actions return
 * OK with no plan and a capability reason. Operational failure leaves every
 * output unchanged. */
litryn_result litryn_editor_action_plan_create(litryn_allocator allocator,
                                               const litryn_editor_action_request *request,
                                               litryn_authored_text_edit_plan **out_plan,
                                               litryn_authored_edit_disposition *out_disposition,
                                               litryn_editor_action_capability *out_capability,
                                               litryn_authored_edit_capability *out_edit_capability,
                                               litryn_editor_action_resolution *out_resolution,
                                               litryn_editor_action_measurement *out_measurement);

/* A separate range action; a range is never a collapsed action target.
 * Operational errors preserve all outputs. A visual miss publishes UNSUPPORTED
 * without changing out_range; a mapped but planner-refused range is returned as
 * mapping information only. Complete Paragraph clearing and text replacement each
 * prove their own structural/ownership refinement of the common document range.
 * The shared planner remains capability authority. */
typedef enum litryn_editor_range_action_kind
{
    LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER = 0,
    LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL,
    /* No union payload; authentic Unicode range validation precedes deletion.
     * Text-only ranges within one supported Paragraph may cross fixed scopes.
     * Complete clean Paragraphs use the separate structural clear proof. */
    LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION,
    LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK
} litryn_editor_range_action_kind;

typedef struct litryn_editor_range_action_measurement
{
    litryn_editor_selection_measurement selection;
    /* Complete-Paragraph refinement after a same-Text continuity miss. */
    litryn_editor_selection_measurement complete_selection;
    size_t ownership_records_queried;
    litryn_authored_edit_measurement deletion_ownership;
    litryn_editor_delete_measurement deletion;
    litryn_authored_edit_measurement authored_edit;
    litryn_authored_edit_measurement formatting_ownership;
    litryn_editor_delete_pass_measurement formatting_boundaries;
    litryn_authored_edit_measurement replacement_ownership;
    litryn_editor_delete_pass_measurement replacement_boundaries;
    litryn_editor_delete_pass_measurement replacement_result;
    litryn_authored_edit_measurement paragraph_break_ownership;
    litryn_editor_delete_pass_measurement paragraph_break_boundaries;
} litryn_editor_range_action_measurement;

typedef struct litryn_editor_range_action_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    const litryn_editor_view *view;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_editor_visual_range visual;
    litryn_editor_range_action_kind operation;

    union
    {
        struct
        {
            litryn_authored_wrapper_kind kind;
            litryn_authored_edit_wrapper_state state;
        } wrapper;

        struct
        {
            const void *bytes;
            size_t length;
        } replace_literal;

        litryn_authored_edit_line_ending paragraph_break;
    } as;
} litryn_editor_range_action_request;

litryn_result litryn_editor_range_action_plan_create(
    litryn_allocator allocator, const litryn_editor_range_action_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_editor_selection_range *out_range,
    litryn_editor_range_action_measurement *out_measurement);

#endif
