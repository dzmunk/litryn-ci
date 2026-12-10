#include "test_profile_check.h"

/* Canonical construction remains cold and independent of regional publication. */
static bool paragraph_publication_case(size_t op, bool body, bool failures)
{
    const struct
    {
        const char *source, *after;
        size_t first, start, last, end, post, old_count, new_count;
    } cases[] = {
        {"a\\strong{bc}\\emph{de}f", "a\\strong{b}\\emph{e}f", 1, 1, 2, 1, 10, 1, 1},
        {"\\strong{abXXcd}", "\\strong{ab}\n\n\\strong{cd}", 0, 2, 0, 4, 21, 1, 2},
        {"\\strong{ab}\n\n\\emph{cd}", "\\strong{ab}\\emph{cd}", 1, 0, 1, 0, 10, 2, 1},
        {"test \\strong{test}", "x", 0, 0, 1, 4, 1, 1, 1},
        {"1\n\n. item", "1. item", 1, 0, 1, 0, 1, 2, 1},
        {"ab XX cd", "ab\\space{}\n\n\\space{}cd", 0, 3, 0, 5, 12, 1, 2},
        {"\\strong{ab }\n\n\\emph{ cd}", "\\strong{ab}\\emph{cd}", 1, 0, 1, 0, 10, 2, 1},
    };

    const bool join = cases[op].old_count == 2;
    char before[512];
    char after[512];
    const char *prefix = body ? "\\document\n\n" : "";
    const char *suffix = body ? "\n " : "";
    snprintf(before, sizeof(before), "%s%s\n\nTail\n\n\\blankline{}%s", prefix, cases[op].source,
             suffix);
    snprintf(after, sizeof(after), "%s%s\n\nTail\n\n\\blankline{}%s", prefix, cases[op].after,
             suffix);
    fixture f;
    CHECK(build(&f, before, strlen(before), true, failures));
    test_allocator_state authored_failure = {0};
    test_allocator_state failure = {0};
    test_allocator_state planning = {0};
    litryn_editor_view_destroy(f.full);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    CHECK(litryn_authored_update_initialize(test_allocator_make(&authored_failure), f.source,
                                            f.syntax, (litryn_source_id){SOURCE_ID}, &f.authored,
                                            &f.sidecar, NULL) == LITRYN_OK);
    litryn_editor_view_request initial = request(&f);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &initial, &f.full) == LITRYN_OK);
    const litryn_allocator va = test_allocator_make(&failure);
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, va, &old, &prep));
    const litryn_u64 revision = litryn_source_revision(f.source);
    litryn_editor_range_action_request r = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .view = old,
        .source_id = {SOURCE_ID},
        .expected_revision = revision,
        .expected_length = strlen(before),
        .visual = {{LITRYN_EDITOR_VISUAL_RUN, cases[op].first, cases[op].start},
                   {LITRYN_EDITOR_VISUAL_RUN, cases[op].last, cases[op].end}},
        .operation = cases[op].new_count == 2 ? LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK
                     : op == 3                ? LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL
                                              : LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION};
    if (op == 3)
    {
        r.as.replace_literal.bytes = "x";
        r.as.replace_literal.length = 1;
    }
    else if (cases[op].new_count == 2)
        r.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
    const litryn_editor_action_request action = {.source = f.source,
                                                 .syntax = f.syntax,
                                                 .result = f.authored,
                                                 .view = old,
                                                 .source_id = {SOURCE_ID},
                                                 .expected_revision = revision,
                                                 .expected_length = strlen(before),
                                                 .target = {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
                                                 .kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD};
    litryn_authored_text_edit_plan *edit = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_action_capability action_capability;
    litryn_editor_action_resolution resolution;
    litryn_editor_selection_range selected;
    /* Every planning allocation is retried before any source commit. */
    for (size_t attempt = 1;; ++attempt)
    {
        planning.fail_on_attempt = failures ? planning.attempts + attempt : 0;
        litryn_result status =
            join ? litryn_editor_action_plan_create(test_allocator_make(&planning), &action, &edit,
                                                    &disposition, &action_capability, &capability,
                                                    &resolution, NULL)
                 : litryn_editor_range_action_plan_create(test_allocator_make(&planning), &r, &edit,
                                                          &disposition, &capability, &selected,
                                                          NULL);
        if (status == LITRYN_OK)
            break;
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && edit == NULL && planning.live_count == 0 &&
              litryn_source_revision(f.source) == revision);
    }
    planning.fail_on_attempt = 0;
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && edit != NULL);
    litryn_authored_edit_caret post;
    CHECK(litryn_authored_text_edit_plan_caret(edit, &post) == LITRYN_OK &&
          post.position == strlen(prefix) + cases[op].post);
    litryn_text_transition t;
    CHECK(litryn_authored_text_edit_plan_transition(edit, &t) == LITRYN_OK);
    CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(edit, f.source, &changed) == LITRYN_OK && changed);
    char bytes[512];
    CHECK(litryn_source_length(f.source) == strlen(after) &&
          litryn_source_copy(f.source, revision + 1, 0, strlen(after), bytes) == LITRYN_OK &&
          memcmp(bytes, after, strlen(after)) == 0);
    bool present;
    litryn_authored_paragraph_region proof;
    size_t inspected;
    size_t spans;
    CHECK(litryn_authored_text_edit_plan_region_proof(edit, f.authored, f.source, &t, &present,
                                                      &proof, &inspected, &spans) == LITRYN_OK &&
          present);
    for (size_t fault = 0; fault < 3; ++fault)
    {
        litryn_text_transition wrong = t;
        litryn_text_change changes[16];
        CHECK(t.count <= 16);
        memcpy(changes, t.changes, t.count * sizeof(*changes));
        wrong.changes = changes;
        if (fault == 0)
            ++changes[0].old_start;
        CHECK(litryn_authored_text_edit_plan_region_proof(
                  edit, fault == 1 ? NULL : f.authored, fault == 2 ? NULL : f.source, &wrong,
                  &present, &proof, &inspected, &spans) == LITRYN_OK &&
              !present);
    }
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &evidence) ==
          LITRYN_OK);
    publication p = {0};
    litryn_authored_update_measurement am;
    for (size_t attempt = 1;; ++attempt)
    {
        const size_t live = authored_failure.live_count;
        authored_failure.fail_on_attempt = failures ? authored_failure.attempts + attempt : 0;
        litryn_result status = litryn_authored_update_with_presentation(
            f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &t, evidence,
            edit, &p.result, &p.sidecar, &p.certificate, &am, &p.certificate_work);
        if (status == LITRYN_OK)
            break;
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && p.result == NULL && p.sidecar == NULL &&
              p.certificate == NULL && authored_failure.live_count == live);
    }
    authored_failure.fail_on_attempt = 0;
    CHECK(am.reason == LITRYN_AUTHORED_UPDATE_LOCAL && am.old_children == cases[op].old_count &&
          am.new_children == cases[op].new_count && p.certificate != NULL);
    for (size_t fault = 0; fault < (join ? 5u : 4u); ++fault)
    {
        CHECK(litryn_authored_text_edit_plan_test_region(edit, fault) == LITRYN_OK);
        publication rejected = {0};
        CHECK(litryn_authored_update_with_presentation(
                  f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &t,
                  evidence, edit, &rejected.result, &rejected.sidecar, &rejected.certificate, &am,
                  &rejected.certificate_work) == LITRYN_OK &&
              rejected.certificate == NULL);
        fixture current = {.source = f.source,
                           .syntax = f.syntax,
                           .tokens = f.tokens,
                           .authored = rejected.result};
        const litryn_editor_view_request cr = request(&current);
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &cr, &current.full) ==
              LITRYN_OK);
        CHECK(independent_publication_oracle(&current, current.full, post, SIZE_MAX));
        litryn_editor_view_destroy(current.full);
        destroy_publication(&rejected);
        CHECK(litryn_authored_text_edit_plan_test_region(edit, fault) == LITRYN_OK);
    }
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_text_edit_plan_destroy(edit);
    CHECK(planning.live_count == 0);
    fixture current = {
        .source = f.source, .syntax = f.syntax, .tokens = f.tokens, .authored = p.result};
    const litryn_editor_view_request cr = request(&current);
    litryn_editor_view_update_measurement vm;
    for (size_t fault = 0; fault < 11; ++fault)
    {
        if ((fault == 3 && !join) || (fault == 9 && cases[op].new_count != 2))
            continue;
        CHECK(litryn_authored_presentation_test_region(p.certificate, fault) == LITRYN_OK);
        CHECK(litryn_editor_view_update_persistent(va, old, &cr, p.certificate, &next, &vm) ==
                  LITRYN_OK &&
              next == NULL && vm.mode == LITRYN_EDITOR_VIEW_NOT_APPLICABLE);
        CHECK(litryn_authored_presentation_test_region(p.certificate, fault) == LITRYN_OK);
    }
    CHECK(litryn_editor_view_update_persistent(va, old, &cr, p.certificate, &next, &vm) ==
              LITRYN_OK &&
          vm.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && vm.owners_replaced == cases[op].old_count &&
          vm.owners_rebuilt == cases[op].new_count && vm.owners_shared == 2 + (body ? 1u : 0u) &&
          vm.payload_pages_allocated == 1);
    if (failures)
        for (size_t attempt = 1; attempt <= vm.allocation_calls + vm.retained_calls; ++attempt)
        {
            const size_t live = failure.live_count;
            const bool allocation = attempt <= vm.allocation_calls;
            if (allocation)
                failure.fail_on_attempt = failure.attempts + attempt;
            else
                litryn_editor_view_test_fail_retain(old, attempt - vm.allocation_calls);
            litryn_editor_view *candidate = NULL;
            litryn_editor_view_update_measurement untouched = {.allocated_bytes = 12345};
            CHECK(litryn_editor_view_update_persistent(va, old, &cr, p.certificate, &candidate,
                                                       &untouched) ==
                  (allocation ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT));
            CHECK(candidate == NULL && untouched.allocated_bytes == 12345 &&
                  failure.live_count == live);
            failure.fail_on_attempt = 0;
            litryn_editor_view_test_fail_retain(old, 0);
        }
    CHECK(litryn_source_compact(f.source, revision + 1) == LITRYN_OK);
    CHECK(independent_publication_oracle(&current, next, post, SIZE_MAX));
    fixture cold;
    CHECK(build(&cold, after, strlen(after), false, false));
    for (size_t i = 0; i < cases[op].new_count; ++i)
    {
        litryn_editor_view_block blocks[2];
        CHECK(litryn_editor_view_block_at(next, i, &blocks[0]) == LITRYN_OK &&
              litryn_editor_view_block_at(cold.full, i, &blocks[1]) == LITRYN_OK);
        const fixture *states[] = {&current, &cold};
        litryn_authored_profile_projection *profiles[2] = {0};
        for (size_t side = 0; side < 2; ++side)
        {
            const fixture *state = states[side];
            const litryn_authored_profile_request projection = {
                .source = state->source,
                .syntax = state->syntax,
                .result = state->authored,
                .source_id = {SOURCE_ID},
                .expected_revision = litryn_source_revision(state->source),
                .expected_length = strlen(after),
                .root = blocks[side].paragraph};
            CHECK(litryn_authored_profile_project(litryn_allocator_system(), &projection,
                                                  &profiles[side]) == LITRYN_OK);
        }
        CHECK(test_profile_projections_equal(profiles[0], profiles[1]));
        for (size_t side = 0; side < 2; ++side)
            litryn_authored_profile_projection_destroy(profiles[side]);
    }
    destroy(&cold);
    CHECK(audit_equal(&f, old));
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(old, next, &sharing) == LITRYN_OK &&
          sharing.shared_owners == 2 + (body ? 1u : 0u));
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&f);
    CHECK(failure.live_count == 0 && authored_failure.live_count == 0 && planning.live_count == 0 &&
          !failure.metadata_error && !authored_failure.metadata_error && !planning.metadata_error);
    return true;
}

static bool paragraph_publication(void)
{
    for (size_t op = 0; op < 7; ++op)
        for (size_t body = 0; body < 2; ++body)
            CHECK(paragraph_publication_case(op, body != 0, body == 0));
    return true;
}
