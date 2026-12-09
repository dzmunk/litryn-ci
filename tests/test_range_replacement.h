/* Private range routing witnesses. Expectations are independent source records. */
static litryn_editor_range_action_request replacement_request(const action_fixture *f, size_t run,
                                                              size_t start, size_t end,
                                                              const char *replacement)
{
    return (litryn_editor_range_action_request){
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .view = f->view,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .visual = {.start = {LITRYN_EDITOR_VISUAL_RUN, run, start},
                   .end = {LITRYN_EDITOR_VISUAL_RUN, run, end}},
        .operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL,
        .as.replace_literal = {replacement, strlen(replacement)}};
}

static bool replacement_rebuild(action_fixture *f)
{
    litryn_editor_view_destroy(f->view);
    f->view = NULL;
    litryn_authored_sidecar_destroy(f->sidecar);
    f->sidecar = NULL;
    litryn_authored_result_destroy(f->authored);
    f->authored = NULL;
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, revision) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f->source, f->syntax,
                                            (litryn_source_id){SOURCE_ID}, &f->authored,
                                            &f->sidecar, NULL) == LITRYN_OK);
    CHECK(fixture_make_view(f));
    return true;
}

static bool replacement_publication(action_fixture *f, litryn_authored_text_edit_plan *plan,
                                    const char *expected, size_t caret)
{
    litryn_editor_view *prepared = NULL;
    const litryn_editor_view_request old_request = {f->source,
                                                    f->syntax,
                                                    f->authored,
                                                    {SOURCE_ID},
                                                    litryn_source_revision(f->source),
                                                    litryn_source_length(f->source)};
    litryn_editor_view_preparation_measurement preparation;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f->view, &old_request,
                                                &prepared, &preparation) == LITRYN_OK &&
          preparation.disposition == LITRYN_EDITOR_VIEW_PREPARED);
    litryn_editor_view *old_flat = f->view;
    f->view = prepared;
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    litryn_editor_view_run old_run;
    litryn_editor_view_run retained;
    CHECK(litryn_editor_view_run_at(f->view, 0, &old_run) == LITRYN_OK);
    litryn_authored_edit_caret post;
    CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
    litryn_source_edit emitted;
    CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &emitted) == LITRYN_OK);
    const litryn_authored_edit_test_batch raw_request = {
        .source = f->source,
        .source_id = {SOURCE_ID},
        .expected_revision = transition.old_revision,
        .expected_length = transition.old_length,
        .edits = &emitted,
        .edit_count = 1,
        .footprint_start = emitted.start,
        .footprint_end = emitted.start + emitted.delete_length,
        .post = {post.position, 0, post.affinity, post.affinity}};
    litryn_authored_text_edit_plan *raw = NULL;
    litryn_authored_edit_disposition raw_disposition;
    litryn_authored_edit_capability raw_capability;
    CHECK(litryn_authored_text_edit_plan_test_batch(litryn_allocator_system(), &raw_request, &raw,
                                                    &raw_disposition, &raw_capability,
                                                    NULL) == LITRYN_OK);
    litryn_authored_result *other_result = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax,
                                     (litryn_source_id){SOURCE_ID}, &other_result) == LITRYN_OK);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f->source, &changed) == LITRYN_OK && changed);
    bool present = true;
    litryn_authored_replacement_proof proof;
    size_t bytes;
    size_t spans;
    CHECK(litryn_authored_text_edit_plan_replacement_proof(raw, f->authored, f->source, &transition,
                                                           &present, &proof, &bytes,
                                                           &spans) == LITRYN_OK &&
          !present);
    CHECK(litryn_authored_text_edit_plan_replacement_proof(plan, f->authored, f->source,
                                                           &transition, &present, &proof, &bytes,
                                                           &spans) == LITRYN_OK &&
          present && bytes == emitted.insert_length);
    litryn_source *other_source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), expected, strlen(expected),
                               &other_source) == LITRYN_OK);
    other_source->revision = transition.new_revision; /* Deliberate matching metadata control. */
    CHECK(litryn_authored_text_edit_plan_replacement_proof(
              plan, f->authored, other_source, &transition, &present, &proof, &bytes, &spans) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_text_edit_plan_replacement_proof(
              plan, other_result, f->source, &transition, &present, &proof, &bytes, &spans) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_authored_result_destroy(other_result);
    /* Equal-size committed payload substitution cannot acquire the real proof. */
    ((unsigned char *)emitted.insert)[0] ^= 1u;
    CHECK(litryn_authored_text_edit_plan_replacement_proof(
              plan, f->authored, f->source, &transition, &present, &proof, &bytes, &spans) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    ((unsigned char *)emitted.insert)[0] ^= 1u;
    for (size_t field = 0; field < 8; ++field)
    {
        litryn_text_transition wrong = transition;
        litryn_text_change change = transition.changes[0];
        wrong.changes = &change;
        if (field == 0)
            ++wrong.old_revision;
        if (field == 1)
            ++wrong.new_revision;
        if (field == 2)
            ++wrong.old_length;
        if (field == 3)
            ++wrong.new_length;
        if (field == 4)
            ++change.old_start;
        if (field == 5)
            ++change.old_length;
        CHECK(litryn_authored_text_edit_plan_replacement_proof(
                  plan, field == 6 ? NULL : f->authored, field == 7 ? NULL : f->source, &wrong,
                  &present, &proof, &bytes, &spans) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_presentation_certificate *certificate = NULL;
    litryn_authored_update_measurement update;
    litryn_authored_presentation_measurement presentation;
    litryn_authored_update_plan *publication = NULL;
    CHECK(litryn_authored_update_plan_create(f->authored, f->sidecar, f->source, f->syntax,
                                             (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                             &publication) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_lower(publication) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_publish(publication, &result, &sidecar) == LITRYN_OK);
    update = litryn_authored_update_plan_measure(publication);
    CHECK(litryn_authored_update_plan_certify_presentation(publication, raw, &certificate,
                                                           &presentation) == LITRYN_OK &&
          certificate == NULL);
    CHECK(litryn_authored_update_plan_certify_presentation(publication, NULL, &certificate,
                                                           &presentation) == LITRYN_OK &&
          certificate == NULL);
    CHECK(litryn_authored_update_plan_certify_presentation(publication, plan, &certificate,
                                                           &presentation) == LITRYN_OK);
    litryn_authored_update_plan_destroy(publication);
    litryn_authored_text_edit_plan_destroy(raw);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_syntax_evidence_destroy(evidence);
    evidence = NULL;
    if (certificate == NULL)
        fprintf(stderr, "replacement certificate miss: %s reason=%d authored=%d children=%zu/%zu\n",
                expected, (int)presentation.reason, (int)update.reason, update.old_children,
                update.new_children);
    CHECK(certificate != NULL &&
          presentation.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED);
    CHECK(update.reason == LITRYN_AUTHORED_UPDATE_LOCAL && update.full_lower_calls == 0 &&
          update.reusable_initializations == 0);
    litryn_authored_presentation_facts facts;
    CHECK(litryn_authored_presentation_certificate_read(certificate, result, f->authored,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_presentation_certificate_read(certificate, f->authored, result,
                                                        (litryn_source_id){SOURCE_ID + 1},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_presentation_certificate_read(certificate, f->authored, result,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_OK &&
          facts.operation == LITRYN_AUTHORED_PRESENTATION_REPLACE_LITERAL);
    litryn_editor_view *view = NULL;
    litryn_editor_view_update_measurement view_work;
    const litryn_editor_view_request request = {f->source,
                                                f->syntax,
                                                result,
                                                {SOURCE_ID},
                                                litryn_source_revision(f->source),
                                                litryn_source_length(f->source)};
    litryn_editor_view_request wrong_source = request;
    wrong_source.source = other_source;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), f->view, &wrong_source,
                                               certificate, &view,
                                               &view_work) == LITRYN_ERROR_INVALID_ARGUMENT &&
          view == NULL);
    litryn_source_destroy(other_source);
    for (size_t fault = 0; fault < 20; ++fault)
    {
        CHECK((fault < 18 ? litryn_authored_presentation_test_replacement(certificate, fault)
               : fault == 18
                   ? litryn_authored_presentation_test_gap(certificate, false)
                   : litryn_authored_presentation_test_body(certificate, false)) == LITRYN_OK);
        litryn_editor_view *sentinel = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_update_measurement untouched = {.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), f->view, &request,
                                                   certificate, &sentinel,
                                                   &untouched) == LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == (litryn_editor_view *)(uintptr_t)1 && untouched.allocated_bytes == 12345);
        CHECK((fault < 18 ? litryn_authored_presentation_test_replacement(certificate, fault)
               : fault == 18
                   ? litryn_authored_presentation_test_gap(certificate, true)
                   : litryn_authored_presentation_test_body(certificate, true)) == LITRYN_OK);
    }
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), f->view, &request,
                                               certificate, &view, &view_work) == LITRYN_OK);
    CHECK(view != NULL && view_work.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE &&
          view_work.owners_rebuilt == 1 && view_work.profile_projections_attempted == 1);
    for (size_t site = 1; site <= view_work.retained_calls; ++site)
    {
        litryn_editor_view_test_fail_retain(f->view, site);
        litryn_editor_view *failed = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_update_measurement unchanged = {.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), f->view, &request,
                                                   certificate, &failed,
                                                   &unchanged) == LITRYN_ERROR_LIMIT &&
              failed == (litryn_editor_view *)(uintptr_t)1 && unchanged.allocated_bytes == 12345);
        litryn_editor_view_test_fail_retain(f->view, 0);
        CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), f->view, &request,
                                                   certificate, &failed, &unchanged) == LITRYN_OK);
        litryn_editor_view_destroy(failed);
        CHECK(litryn_editor_view_persistent_check(f->view) == LITRYN_OK);
    }
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(f->view, view, &sharing) == LITRYN_OK &&
          sharing.shared_owners == preparation.owners_enumerated - 1);
    CHECK(litryn_editor_view_run_at(f->view, 0, &retained) == LITRYN_OK);
    CHECK(view_runs_equal(old_run, retained, f->authored, f->authored));
    CHECK(litryn_editor_view_block_count(old_flat) == litryn_editor_view_block_count(f->view));
    CHECK(litryn_editor_view_run_count(old_flat) == litryn_editor_view_run_count(f->view));
    for (size_t i = 0; i < litryn_editor_view_block_count(old_flat); ++i)
    {
        litryn_editor_view_block a;
        litryn_editor_view_block b;
        CHECK(litryn_editor_view_block_at(old_flat, i, &a) == LITRYN_OK &&
              litryn_editor_view_block_at(f->view, i, &b) == LITRYN_OK);
        CHECK(view_blocks_equal(a, b, f->authored, f->authored));
    }
    for (size_t i = 0; i < litryn_editor_view_run_count(old_flat); ++i)
    {
        litryn_editor_view_run a;
        litryn_editor_view_run b;
        CHECK(litryn_editor_view_run_at(old_flat, i, &a) == LITRYN_OK &&
              litryn_editor_view_run_at(f->view, i, &b) == LITRYN_OK);
        CHECK(view_runs_equal(a, b, f->authored, f->authored));
    }
    litryn_editor_view_destroy(old_flat);
    litryn_authored_presentation_certificate_destroy(certificate);
    litryn_syntax_evidence_destroy(evidence);
    litryn_editor_view_destroy(f->view);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    f->view = view;
    f->authored = result;
    f->sidecar = sidecar;
    CHECK(oracle_equal(f, expected, strlen(expected)));
    CHECK(post.position == caret && post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    litryn_editor_visual_target target;
    litryn_editor_caret_location_disposition found;
    litryn_editor_caret_location_reason reason;
    CHECK(litryn_editor_caret_locate_source(
              litryn_allocator_system(), f->view, f->source, (litryn_source_id){SOURCE_ID},
              post.revision, strlen(expected), post, &found, &reason, &target, NULL) == LITRYN_OK);
    CHECK(found == LITRYN_EDITOR_CARET_LOCATION_FOUND);
    return true;
}

static bool paragraph_replacement_cases(void)
{
    const struct
    {
        const char *before, *input, *after, *display;
        size_t first, start, last, end, post;
    } cases[] = {
        {"a\\strong{\xcc\x81}b", "x", "xb", "xb", 0, 0, 1, 2, 1},
        {"\\strong{d}", "x", "\\strong{x}", "x", 0, 0, 0, 1, 9},
        {"\\strong{d}", "d", "\\strong{d}", "d", 0, 0, 0, 1, 9},
        {"\\strong{d}", " ", "\\strong{\\space{}}", " ", 0, 0, 0, 1, 16},
        {"a\\strong{bc}d", "x", "a\\strong{x}d", "axd", 0, 1, 1, 2, 10},
        {"a\\strong{bc}d", "x", "a\\strong{x}d", "axd", 1, 0, 2, 0, 10},
        {"a\\strong{bcd}e", "X", "a\\strong{bXd}e", "abXde", 1, 1, 1, 2, 11},
        {"\\emph{\\strong{d}}", "xy", "\\emph{\\strong{xy}}", "xy", 0, 0, 0, 1, 16},
        {"test \\strong{test}", "x", "x", "x", 0, 0, 1, 4, 1},
        {"\\strong{test} test", "x", "\\strong{x}", "x", 0, 0, 1, 5, 9},
        {"\\emph{test \\strong{test}}", "x", "\\emph{x}", "x", 0, 0, 1, 4, 7},
        {"\\strong{ab}cd", "x", "\\strong{ax}d", "axd", 0, 1, 1, 1, 10},
        {"ab\\strong{cd}", "x", "ax\\strong{d}", "axd", 0, 1, 1, 1, 2},
        {"\\emph{ab}cd", "x", "\\emph{ax}d", "axd", 0, 1, 1, 1, 8},
        {"ab\\strike{cd}", "x", "ax\\strike{d}", "axd", 0, 1, 1, 1, 2},
        {"a\\strong{b}\\emph{c}d", "xy", "a\\strong{xy}d", "axyd", 1, 0, 2, 1, 11},
        {"\\strong{A\\emph{bc}D}ef", "x", "\\strong{A\\emph{x}}f", "Axf", 1, 0, 3, 1, 16},
        {"\\strong{a\\space{}b}", "x", "\\strong{axb}", "axb", 1, 0, 1, 1, 10},
        {"\\strong{a\\*b}", "x", "\\strong{axb}", "axb", 1, 0, 1, 1, 10},
        {"\\strong{d}", "\\space()", "\\strong{\\\\space()}", "\\space()", 0, 0, 0, 1, 17},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "word", "Hello \\strong{word} — café λ 😀 *.",
         "Hello word — café λ 😀 *.", 1, 0, 1, 6, 18},
    };

    for (size_t body = 0; body < 2; ++body)
        for (size_t storage = 0; storage < 3; ++storage)
            for (size_t i = 0; i < COUNT(cases); ++i)
            {
                char before[512];
                char after[512];
                const char *prefix = body ? "\\document\n\n" : "";
                const char *suffix = body ? "\n " : "";
                snprintf(before, sizeof(before), "%s%s\n\n\\blankline{}%s", prefix, cases[i].before,
                         suffix);
                snprintf(after, sizeof(after), "%s%s\n\n\\blankline{}%s", prefix, cases[i].after,
                         suffix);
                action_fixture f;
                action_fixture oracle;
                CHECK(fixture_build(&f, before, strlen(before)));
                CHECK(fixture_build(&oracle, after, strlen(after)));
                if (storage != 0)
                {
                    for (size_t j = 0; j < strlen(before); ++j)
                    {
                        const char altered = before[j] == 'q' ? 'r' : 'q';
                        const litryn_source_edit edit = {j, 1, &altered, 1};
                        const litryn_source_edit restore = {j, 1, before + j, 1};
                        CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit,
                                                  1) == LITRYN_OK);
                        CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source),
                                                  &restore, 1) == LITRYN_OK);
                    }
                    CHECK(replacement_rebuild(&f));
                }
                litryn_editor_range_action_request request = replacement_request(
                    &f, cases[i].first, cases[i].start, cases[i].end, cases[i].input);
                request.visual.end.index = cases[i].last;
                if (storage == 2)
                    CHECK(litryn_source_compact(f.source, request.expected_revision) == LITRYN_OK);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK);
                if (!plan)
                    fprintf(stderr,
                            "paragraph replacement case=%zu body=%zu storage=%zu capability=%d\n",
                            i, body, storage, (int)capability);
                CHECK(plan && capability == LITRYN_AUTHORED_EDIT_CAPABLE);
                litryn_authored_edit_caret post;
                CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
                CHECK(post.position == strlen(prefix) + cases[i].post &&
                      post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                CHECK(work.replacement_boundaries.bytes_decoded > 0 &&
                      work.replacement_ownership.profile_events_inspected > 0);
                const bool noop = strcmp(before, after) == 0;
                CHECK(disposition ==
                      (noop ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED));
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == (noop ? 0u : 1u));
                if (strcmp(cases[i].before, "\\strong{d}") == 0 && strcmp(cases[i].input, "x") == 0)
                {
                    const expected_edit edit = {strlen(prefix) + 8, 1, "x", 1};
                    CHECK(expect_edits(plan, &edit, 1));
                }
                if (noop)
                {
                    bool changed = true;
                    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
                              LITRYN_OK &&
                          !changed);
                }
                else
                {
                    litryn_editor_caret_location_disposition location;
                    litryn_editor_caret_location_reason reason;
                    litryn_editor_visual_target target;
                    post.revision = 1;
                    CHECK(litryn_editor_caret_locate_source(
                              litryn_allocator_system(), oracle.view, oracle.source,
                              (litryn_source_id){SOURCE_ID}, 1, strlen(after), post, &location,
                              &reason, &target, NULL) == LITRYN_OK &&
                          location == LITRYN_EDITOR_CARET_LOCATION_FOUND);
                    CHECK(
                        apply_roundtrip(&f, plan, after, strlen(after), target, NULL, NULL, NULL));
                }
                CHECK(block_text_equals(&f, 0, cases[i].display));
                CHECK(source_equals(&f, after, strlen(after)));
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&oracle);
                fixture_destroy(&f);
            }
    return true;
}

static bool paragraph_replacement_work(void)
{
    const size_t owners[] = {0, 100, 1000};
    for (size_t depth = 1; depth <= 8; depth *= 8)
        for (size_t width = 4; width <= 128; width *= 32)
        {
            litryn_editor_range_action_measurement baseline = {0};
            for (size_t n = 0; n < COUNT(owners); ++n)
            {
                const size_t length = depth * 9 + width + owners[n] * 6;
                char *input = malloc(length + 1);
                CHECK(input != NULL);
                size_t at = 0;
                for (size_t d = 0; d < depth; ++d)
                {
                    memcpy(input + at, "\\strong{", 8);
                    at += 8;
                }
                memset(input + at, 'a', width);
                at += width;
                for (size_t d = 0; d < depth; ++d)
                    input[at++] = '}';
                for (size_t k = 0; k < owners[n]; ++k)
                {
                    memcpy(input + at, "\n\nTail", 6);
                    at += 6;
                }
                input[at] = 0;
                CHECK(at == length);
                action_fixture f;
                CHECK(fixture_build(&f, input, length));
                const litryn_editor_range_action_request request =
                    replacement_request(&f, 0, 1, width - 1, "X");
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK &&
                      plan);
                CHECK(work.replacement_ownership.formatting_paragraphs == 1 &&
                      work.replacement_boundaries.bytes_decoded == width);
                if (n == 0)
                    baseline = work;
                else
                    CHECK(work.replacement_boundaries.bytes_decoded ==
                              baseline.replacement_boundaries.bytes_decoded &&
                          work.authored_edit.source_bytes_copied ==
                              baseline.authored_edit.source_bytes_copied &&
                          work.authored_edit.text_fragments_inspected ==
                              baseline.authored_edit.text_fragments_inspected &&
                          work.replacement_ownership.profile_events_inspected ==
                              baseline.replacement_ownership.profile_events_inspected &&
                          work.replacement_ownership.allocation_calls ==
                              baseline.replacement_ownership.allocation_calls);
                printf("Paragraph replacement owners=%zu width=%zu selected=%zu depth=%zu "
                       "paragraphs=%zu projection_events=%zu unicode=%zu source_copied=%zu "
                       "payload=%zu planner_allocations=%zu context_allocations=%zu\n",
                       owners[n], width, width - 2, depth,
                       work.replacement_ownership.formatting_paragraphs,
                       work.replacement_ownership.profile_events_inspected,
                       work.replacement_boundaries.bytes_decoded,
                       work.authored_edit.source_bytes_copied,
                       work.authored_edit.emitted_insert_bytes, work.authored_edit.allocation_calls,
                       work.replacement_ownership.allocation_calls);
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
                free(input);
            }
        }
    return true;
}

/* Independent old presentation semantics, never derived from the new source plan. */
static bool paragraph_replacement_semantics(void)
{
    const char *sources[] = {"a\\strong{bc}\\emph{de}f", "\\strong{A\\emph{bc}D}ef",
                             "a\\strong{b\\strike{cd}e}f", "\\strong{\\strong{ab}c}d",
                             "a \\strong{b c} d"};
    for (size_t which = 0; which < COUNT(sources); ++which)
    {
        action_fixture original;
        CHECK(fixture_build(&original, sources[which], strlen(sources[which])));
        unsigned char text[128];
        unsigned char marks[128];
        litryn_editor_visual_target starts[128];
        litryn_editor_visual_target ends[128];
        size_t length = 0;
        for (size_t n = 0; n < litryn_editor_view_run_count(original.view); ++n)
        {
            litryn_editor_view_run run;
            size_t copied;
            CHECK(litryn_editor_view_run_at(original.view, n, &run) == LITRYN_OK);
            CHECK(litryn_editor_view_copy_run_text(
                      original.view, n, original.source, (litryn_source_id){SOURCE_ID}, 1,
                      strlen(sources[which]), text + length, sizeof(text) - length, &copied,
                      NULL) == LITRYN_OK);
            const unsigned char mark =
                (unsigned char)((run.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 1 : 0) |
                                (run.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 2 : 0) |
                                (run.strike.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 4 : 0));
            for (size_t k = 0; k < copied; ++k)
            {
                marks[length + k] = mark;
                starts[length + k] = (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, n, k};
                ends[length + k] =
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, n, k + 1};
            }
            length += copied;
        }
        fixture_destroy(&original);
        for (size_t a = 0; a < length; ++a)
            for (size_t b = a + 1; b <= length; ++b)
            {
                action_fixture f;
                CHECK(fixture_build(&f, sources[which], strlen(sources[which])));
                litryn_editor_range_action_request request = replacement_request(&f, 0, 0, 1, "X");
                request.visual.start = starts[a];
                request.visual.end = ends[b - 1];
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, NULL) == LITRYN_OK);
                if (!plan)
                    fprintf(stderr, "replacement semantics which=%zu a=%zu b=%zu cap=%d\n", which,
                            a, b, (int)capability);
                CHECK(plan);
                bool changed;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed);
                CHECK(replacement_rebuild(&f));
                unsigned char actual[128];
                size_t at = 0;
                for (size_t n = 0; n < litryn_editor_view_run_count(f.view); ++n)
                {
                    litryn_editor_view_run run;
                    size_t copied;
                    CHECK(litryn_editor_view_run_at(f.view, n, &run) == LITRYN_OK);
                    CHECK(litryn_editor_view_copy_run_text(
                              f.view, n, f.source, (litryn_source_id){SOURCE_ID}, 2,
                              litryn_source_length(f.source), actual + at, sizeof(actual) - at,
                              &copied, NULL) == LITRYN_OK);
                    const unsigned char mark =
                        (unsigned char)((run.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                             ? 1
                                             : 0) |
                                        (run.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                             ? 2
                                             : 0) |
                                        (run.strike.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                             ? 4
                                             : 0));
                    for (size_t k = 0; k < copied; ++k)
                    {
                        size_t p = at + k;
                        size_t old = p < a ? p : p == a ? a : p + b - a - 1;
                        CHECK(actual[p] == (p == a ? 'X' : text[old]) && mark == marks[old]);
                    }
                    at += copied;
                }
                CHECK(at == length - (b - a) + 1);
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
    }
    return true;
}

static bool range_replacement_cases(void)
{
    const struct
    {
        const char *source, *payload, *after, *insert;
        size_t start, length, edit_start, deleted, caret;
    } cases[] = {
        {"Some important text.", "useful", "Some useful text.", "useful", 5, 9, 5, 9, 11},
        {"Some important text.", "different", "Some different text.", "different", 5, 9, 5, 9, 14},
        {"Some important text.", "extraordinary", "Some extraordinary text.", "extraordinary", 5, 9,
         5, 9, 18},
        {"Some important text.", "important", "Some important text.", "important", 5, 9, 5, 9, 14},
        {"Some important text.", "USE", "Some imUSEtant text.", "USE", 7, 3, 7, 3, 10},
        {"Some important text.", "useful prose", "Some useful prose.", "useful prose", 5, 14, 5, 14,
         17},
        {"Some important text.", "More", "More important text.", "More", 0, 4, 0, 4, 4},
        {"Some important text", "words", "Some important words", "words", 15, 4, 15, 4, 20},
        {"Some important text.", "Whole", "Whole", "Whole", 0, 20, 0, 20, 5},
        {"Some café text.", "cafe\xcc\x81", "Some cafe\xcc\x81 text.", "cafe\xcc\x81", 5, 5, 5, 5,
         11},
        {"Some cafe\xcc\x81 text.", "ø", "Some ø text.", "ø", 5, 6, 5, 6, 7},
        {"Some important text.", "\\format{x}", "Some \\\\format\\{x\\} text.", "\\\\format\\{x\\}",
         5, 9, 5, 9, 18},
        {"x1. next", " ", "\\space{}1. next", "\\space{}", 0, 1, 0, 1, 8},
    };

    for (size_t body = 0; body < 3; ++body)
        for (size_t storage = 0; storage < 3; ++storage)
            for (size_t i = 0; i < COUNT(cases); ++i)
            {
                char input[256];
                char expected[256];
                char payload[64];
                const char *prefix = body == 2 ? "-- outside\n\\document  \r\n"
                                     : body    ? "\\document\n\n"
                                               : "";
                const size_t base = strlen(prefix);
                snprintf(input, sizeof(input), "%s%s\n\n\\call{xx}\n\nTail \\emph{marked}.%s",
                         prefix, cases[i].source, body ? "\n " : "");
                snprintf(expected, sizeof(expected), "%s%s\n\n\\call{xx}\n\nTail \\emph{marked}.%s",
                         prefix, cases[i].after, body ? "\n " : "");
                snprintf(payload, sizeof(payload), "%s", cases[i].payload);
                action_fixture f;
                CHECK(fixture_build(&f, input, strlen(input)));
                if (storage != 0)
                {
                    for (size_t j = 0; j < strlen(input); ++j)
                    {
                        const char altered = input[j] == 'q' ? 'r' : 'q';
                        const litryn_source_edit edit = {j, 1, &altered, 1};
                        const litryn_source_edit restore = {j, 1, input + j, 1};
                        CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit,
                                                  1) == LITRYN_OK);
                        CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source),
                                                  &restore, 1) == LITRYN_OK);
                    }
                    if (storage == 2)
                        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                              LITRYN_OK);
                    CHECK(replacement_rebuild(&f));
                }
                litryn_editor_range_action_request request = replacement_request(
                    &f, 0, cases[i].start, cases[i].start + cases[i].length, payload);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK);
                const bool noop = i == 3;
                CHECK(plan != NULL && disposition == (noop ? LITRYN_AUTHORED_EDIT_NOOP
                                                           : LITRYN_AUTHORED_EDIT_PREPARED));
                CHECK(range.selection.start == base + cases[i].start &&
                      range.selection.length == cases[i].length);
                CHECK(work.selection.endpoints[0].caret_maps_built == 0 &&
                      work.selection.endpoints[1].caret_maps_built == 0 &&
                      work.ownership_records_queried == (i == 12 ? 9u : 6u));
                const expected_edit edit = {base + cases[i].edit_start, cases[i].deleted,
                                            cases[i].insert, strlen(cases[i].insert)};
                CHECK(expect_edits(plan, &edit, noop ? 0 : 1));
                size_t footprint;
                size_t length;
                CHECK(litryn_authored_text_edit_plan_footprint(plan, &footprint, &length) ==
                      LITRYN_OK);
                CHECK(footprint == edit.start && length == edit.removed);
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
                CHECK(post.start == base + cases[i].caret && post.length == 0 &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                      post.end_affinity == post.start_affinity &&
                      post.revision == request.expected_revision + (noop ? 0u : 1u));
                memset(payload, '?', strlen(payload));
                CHECK(litryn_source_compact(f.source, request.expected_revision) == LITRYN_OK);
                if (noop)
                {
                    bool present = true;
                    litryn_authored_replacement_proof proof;
                    size_t bytes;
                    size_t spans;
                    CHECK(litryn_authored_text_edit_plan_replacement_proof(
                              plan, f.authored, f.source, NULL, &present, &proof, &bytes, &spans) ==
                              LITRYN_OK &&
                          !present && bytes == 0);
                    bool changed = true;
                    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
                              LITRYN_OK &&
                          !changed);
                    CHECK(litryn_source_revision(f.source) == request.expected_revision);
                    CHECK(source_equals(&f, input, strlen(input)));
                }
                else
                {
                    CHECK(replacement_publication(&f, plan, expected, base + cases[i].caret));
                    plan = NULL;
                }
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
    const char *edge_sources[] = {"test", " test ", "   test   "};
    const char *edge_results[] = {"\\space{}X\\space{}", " \\space{}X\\space{} ",
                                  "   \\space{}X\\space{}   "};
    const size_t edge_starts[] = {0, 1, 3};
    for (size_t i = 0; i < COUNT(edge_sources); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, edge_sources[i], strlen(edge_sources[i])));
        const litryn_editor_range_action_request request = replacement_request(&f, 0, 0, 4, " X ");
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        CHECK(range.selection.start == edge_starts[i] && range.selection.length == 4);
        const expected_edit edit = {edge_starts[i], 4, "\\space{}X\\space{}", 17};
        CHECK(expect_edits(plan, &edit, 1));
        litryn_authored_edit_caret post;
        CHECK(apply_roundtrip(&f, plan, edge_results[i], strlen(edge_results[i]),
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 1}, &post,
                              NULL, NULL));
        CHECK(post.position == edge_starts[i] + 17 &&
              post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
        CHECK(block_text_equals(&f, 0, " X "));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool range_replacement_refusals(void)
{
    const struct
    {
        const char *source, *payload;
        size_t run, start, end;
    } cases[] = {
        {"\\strong{e\xcc\x81}", "X", 0, 1, 3},      {"a\\strong{\xcc\x81}b", "X", 0, 0, 1},
        {"\\strong{word}\xff", "X", 0, 0, 4},

        {"Hello\n\\strong{ world}", "X", 1, 0, 1},  {"Some important text.", "", 0, 5, 14},
        {"Some important text.", "\r", 0, 5, 14},   {"Some important text.", "\xff", 0, 5, 14},
        {"Some café text.", "useful", 0, 5, 9},     {"Some café text.", "useful", 0, 9, 10},
        {"Some word text.\xff", "useful", 0, 5, 9}, {"Some word text.\xc3", "useful", 0, 5, 9},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        const litryn_editor_range_action_request request =
            replacement_request(&f, cases[i].run, cases[i].start, cases[i].end, cases[i].payload);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        CHECK(source_equals(&f, cases[i].source, strlen(cases[i].source)) &&
              litryn_source_revision(f.source) == 1);
        fixture_destroy(&f);
    }
    action_fixture f;
    action_fixture other;
    const char input[] = "Some important text.\n\nTail.";
    CHECK(fixture_build(&f, input, sizeof(input) - 1));
    CHECK(fixture_build(&other, input, sizeof(input) - 1));
    for (size_t bad = 0; bad < 12; ++bad)
    {
        litryn_editor_range_action_request request = replacement_request(&f, 0, 5, 14, "useful");
        switch (bad)
        {
            case 0:
                request.source = other.source;
                break;
            case 1:
                request.result = other.authored;
                break;
            case 2:
                request.view = other.view;
                break;
            case 3:
                request.syntax = NULL;
                break;
            case 4:
                request.expected_revision++;
                break;
            case 5:
                request.expected_length++;
                break;
            case 6:
                request.source_id.value++;
                break;
            case 7:
                request.operation = (litryn_editor_range_action_kind)99;
                break;
            case 8:
                request.as.replace_literal.bytes = NULL;
                break;
            case 9:
                request.visual.end.index = 1;
                break;
            case 10:
                request.visual.end.display_byte_offset = 5;
                break;
            default:
                request.visual.start.kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK;
                break;
        }
        litryn_authored_text_edit_plan *plan = (void *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        litryn_editor_selection_range range = {.selection = {.start = 1234}};
        litryn_editor_range_action_measurement work = {.ownership_records_queried = 1234};
        const litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, &work);
        /* Empty-block endpoints are now representable, but a nonzero local
         * offset is malformed endpoint metadata rather than a command refusal. */
        if (bad >= 9 && bad <= 10)
            CHECK(status == LITRYN_OK && plan == NULL &&
                  disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && range.selection.start == 1234);
        else
            CHECK(status != LITRYN_OK && plan == (void *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE && range.selection.start == 1234 &&
                  work.ownership_records_queried == 1234);
    }
    fixture_destroy(&other);
    fixture_destroy(&f);
    const char *readonly[] = {"\\call{xx}", "Some \\strong{broken"};
    for (size_t i = 0; i < COUNT(readonly); ++i)
    {
        CHECK(fixture_build(&f, readonly[i], strlen(readonly[i])));
        litryn_editor_range_action_request request = replacement_request(&f, 0, 0, 1, "x");
        request.visual.start.kind = request.visual.end.kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        fixture_destroy(&f);
    }
    return true;
}

static bool range_replacement_lifetime(void)
{
    for (size_t variant = 0; variant < 6; ++variant)
    {
        action_fixture f;
        const bool noop = variant == 1;
        const char *input =
            variant == 5
                ? "\\emph{\\strong{\\emph{\\strong{\\emph{\\strong{\\emph{\\strong{d}}}}}}}}"
            : variant == 4 ? "\\strong{ab}cd"
            : variant == 3 ? "a      \\space{}b"
            : variant >= 2 ? "a\\space{}\\space{}b"
                           : "Some important text.";
        CHECK(fixture_build(&f, input, strlen(input)));
        char payload[16];
        snprintf(payload, sizeof(payload), "%s",
                 noop           ? "important"
                 : variant == 3 ? "u  v"
                                : "useful");
        litryn_editor_range_action_request request = replacement_request(
            &f, variant >= 2 ? 1 : 0, variant >= 2 ? 0 : 5, variant >= 2 ? 1 : 14, payload);
        if (variant >= 2)
            request.visual.end.index = 2;
        if (variant == 4)
        {
            request = replacement_request(&f, 0, 1, 1, payload);
            request.visual.end.index = 1;
        }
        if (variant == 5)
            request = replacement_request(&f, 0, 0, 1, payload);
        size_t attempts = 0;
        for (size_t fail = 0; fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_authored_text_edit_plan *plan = (void *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            litryn_editor_selection_range range = {.selection = {.start = 999}};
            litryn_editor_range_action_measurement work = {.ownership_records_queried = 999};
            litryn_result status =
                litryn_editor_range_action_plan_create(test_allocator_make(&state), &request, &plan,
                                                       &disposition, &capability, &range, &work);
            if (fail == 0)
            {
                CHECK(status == LITRYN_OK);
                attempts = state.attempts;
                CHECK(attempts == work.replacement_ownership.allocation_calls +
                                      work.authored_edit.allocation_calls);
            }
            else
            {
                CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && plan == (void *)(uintptr_t)1 &&
                      disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                      capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
                      range.selection.start == 999 && work.ownership_records_queried == 999);
                CHECK(state.live_count == 0);
                state.fail_on_attempt = 0;
                CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&state), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
                  !state.metadata_error);
        }
        CHECK(attempts > 4);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK);
        memset(payload, '?', strlen(payload));
        litryn_editor_view_destroy(f.view);
        f.view = NULL;
        litryn_authored_sidecar_destroy(f.sidecar);
        f.sidecar = NULL;
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        litryn_syntax_tree_destroy(f.syntax);
        f.syntax = NULL;
        litryn_token_stream_destroy(f.tokens);
        f.tokens = NULL;
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed == !noop);
        const char *expected =
            variant == 5
                ? "\\emph{\\strong{\\emph{\\strong{\\emph{\\strong{\\emph{\\strong{useful}}}}}}}}"
            : variant == 4 ? "\\strong{auseful}d"
            : noop         ? input
            : variant == 3 ? "au \\space{}vb"
            : variant >= 2 ? "ausefulb"
                           : "Some useful text.";
        CHECK(source_equals(&f, expected, strlen(expected)));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool fragment_replacement_cases(void)
{
    const struct
    {
        const char *source, *payload, *expected;
        size_t first, start, last, end, from, removed, caret;
    } rows[] = {
        {"a\\space{}\\space{}b", "X", "aXb", 1, 0, 2, 1, 1, 16, 2},
        {"a\\space{}\\space{}b", "X", "a\\space{}Xb", 2, 0, 2, 1, 9, 8, 10},
        {"ab\\space{}cd", "LONG", "aLONGd", 0, 1, 2, 1, 1, 10, 5},
        {"ab\\space{}cd", "XY", "aXYd", 0, 1, 2, 1, 1, 10, 3},
        {"a\\space{}b", " ", "a b", 1, 0, 1, 1, 1, 8, 2},
        {"ab\\*cd\r\nef", "X", "aXf", 0, 1, 4, 1, 1, 8, 2},
        {"ab\\*cd\nef", "X", "aXf", 0, 1, 4, 1, 1, 7, 2},
        {"ab\\*cd\ref", "X", "aXf", 0, 1, 4, 1, 1, 7, 2},
        {"a\\space{}b", "*", "a*b", 1, 0, 1, 1, 1, 8, 2},
        {"a\\space{}b", "{", "a\\{b", 1, 0, 1, 1, 1, 8, 3},
        {"a      b", " ", "a b", 1, 0, 1, 1, 1, 6, 2},
        {"ab  cd\\space{}ef", "X  Y", "aX \\space{}Yf", 0, 1, 4, 1, 1, 14, 12},
        {"a \\space{} b", "  ", "a \\space{}\\space{} b", 1, 0, 1, 1, 2, 8, 18},
        {"x\\space{}1. next", " ", "\\space{}1. next", 0, 0, 1, 1, 0, 9, 8},
        {"Hello   \n    world", "X", "HelloXworld", 1, 0, 1, 1, 5, 8, 6},
        {"Hello   \r\n    world", " ", "Hello world", 1, 0, 1, 1, 5, 9, 6},
        {"Hello   \r    world", "X  Y", "HelloX \\space{}Yworld", 1, 0, 1, 1, 5, 8, 16},
        {"Hello \n world", "X", "HelloXworld", 0, 5, 0, 6, 5, 3, 6},
        {"Hello \n world", "X", "HellXorld", 0, 4, 1, 1, 4, 5, 5},
    };

    for (size_t body = 0; body < 2; ++body)
        for (size_t row = 0; row < COUNT(rows); ++row)
        {
            char input[128];
            char expected[128];
            snprintf(input, sizeof(input), "%s%s\n\nTail.%s", body ? "\\document\n\n" : "",
                     rows[row].source, body ? "\n " : "");
            snprintf(expected, sizeof(expected), "%s%s\n\nTail.%s", body ? "\\document\n\n" : "",
                     rows[row].expected, body ? "\n " : "");
            const size_t base = body ? 11 : 0;
            action_fixture f;
            CHECK(fixture_build(&f, input, strlen(input)));
            litryn_editor_range_action_request request = replacement_request(
                &f, rows[row].first, rows[row].start, rows[row].end, rows[row].payload);
            request.visual.end.index = rows[row].last;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         NULL) == LITRYN_OK &&
                  disposition == LITRYN_AUTHORED_EDIT_PREPARED);
            CHECK(range.selection.start == base + rows[row].from &&
                  range.selection.length == rows[row].removed);
            size_t from;
            size_t length;
            CHECK(litryn_authored_text_edit_plan_footprint(plan, &from, &length) == LITRYN_OK);
            CHECK(from == base + rows[row].from && length == rows[row].removed);
            litryn_authored_edit_caret caret;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                  caret.position == base + rows[row].caret &&
                  caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            litryn_text_transition transition;
            CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
            bool changed;
            CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                  changed);
            bool present = true;
            litryn_authored_replacement_proof proof;
            size_t bytes;
            size_t spans;
            CHECK(litryn_authored_text_edit_plan_replacement_proof(plan, f.authored, f.source,
                                                                   &transition, &present, &proof,
                                                                   &bytes, &spans) == LITRYN_OK &&
                  !present);
            CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
            litryn_syntax_evidence *evidence = NULL;
            CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                      &evidence) == LITRYN_OK);
            litryn_authored_update_plan *update = NULL;
            CHECK(litryn_authored_update_plan_create(f.authored, f.sidecar, f.source, f.syntax,
                                                     (litryn_source_id){SOURCE_ID}, &transition,
                                                     evidence, &update) == LITRYN_OK);
            CHECK(litryn_authored_update_plan_lower(update) == LITRYN_OK);
            litryn_authored_result *result = NULL;
            litryn_authored_sidecar *sidecar = NULL;
            CHECK(litryn_authored_update_plan_publish(update, &result, &sidecar) == LITRYN_OK);
            litryn_authored_presentation_certificate *certificate = NULL;
            litryn_authored_presentation_measurement presentation;
            CHECK(litryn_authored_update_plan_certify_presentation(update, plan, &certificate,
                                                                   &presentation) == LITRYN_OK &&
                  certificate == NULL &&
                  presentation.disposition == LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED);
            /* Old immutable fragment/source provenance remains inspectable. */
            litryn_editor_view_run retained;
            CHECK(litryn_editor_view_run_at(f.view, rows[row].first, &retained) == LITRYN_OK);
            CHECK(retained.fragment.origin.start <= base + rows[row].from);
            litryn_authored_update_plan_destroy(update);
            litryn_syntax_evidence_destroy(evidence);
            litryn_authored_text_edit_plan_destroy(plan);
            litryn_editor_view_destroy(f.view);
            f.view = NULL;
            litryn_authored_result_destroy(f.authored);
            f.authored = result;
            litryn_authored_sidecar_destroy(f.sidecar);
            f.sidecar = sidecar;
            CHECK(fixture_make_view(&f));
            CHECK(oracle_equal(&f, expected, strlen(expected)));
            fixture_destroy(&f);
        }
    return true;
}

/* Same instrumentation as fragment ranges; source width, logical sequences,
 * transparent contexts and unrelated owners vary independently. */
static bool folded_whitespace_work(bool full)
{
    static const struct
    {
        size_t owners, sequences, width, wrappers;
    } rows[] = {{0, 1, 4, 0},    {10, 1, 4, 0},  {0, 16, 4, 0},      {0, 1, 1024, 0}, {0, 1, 4, 8},
                {1000, 1, 4, 0}, {0, 256, 4, 0}, {0, 1, 1048576, 0}, {0, 1, 4, 128}};

    for (size_t row = 0; row < (full ? COUNT(rows) : 5); ++row)
    {
        const size_t owners = rows[row].owners;
        const size_t sequences = rows[row].sequences;
        const size_t width = rows[row].width;
        const size_t wrappers = rows[row].wrappers;
        const size_t length = owners * 7 + 1 + sequences * (4 + width) + wrappers * 10;
        char *input = malloc(length + 1);
        CHECK(input != NULL);
        size_t at = 0;
        for (size_t i = 0; i < owners; ++i)
        {
            memcpy(input + at, "Tail.\n\n", 7);
            at += 7;
        }
        input[at++] = 'a';
        for (size_t i = 0; i < sequences; ++i)
        {
            memcpy(input + at, "  \n", 3);
            at += 3;
            memset(input + at, ' ', width);
            at += width;
            if (i == 0)
                for (size_t j = 0; j < wrappers; ++j)
                {
                    memcpy(input + at, "\\strong{ }", 10);
                    at += 10;
                }
            input[at++] = 'b';
        }
        CHECK(at == length);
        input[at] = 0;
        action_fixture f;
        CHECK(fixture_build(&f, input, length));
        litryn_editor_view *persistent = NULL;
        const litryn_editor_view_request request = {f.source,    f.syntax, f.authored,
                                                    {SOURCE_ID}, 1,        length};
        litryn_editor_view_preparation_measurement preparation;
        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view, &request,
                                                    &persistent, &preparation) == LITRYN_OK &&
              persistent);
        CHECK(litryn_editor_view_run_count(f.view) == owners + 2 * sequences + 1);
        for (size_t storage = 0; storage < 2; ++storage)
        {
            litryn_editor_caret_query_measurement work;
            litryn_editor_caret_query_disposition disposition;
            litryn_editor_caret_reason reason;
            litryn_editor_caret_candidate candidate;
            CHECK(litryn_editor_caret_query_display(storage ? persistent : f.view, owners + 1,
                                                    f.source, (litryn_source_id){SOURCE_ID}, 1,
                                                    length, 1, &disposition, &reason, &candidate,
                                                    &work) == LITRYN_OK &&
                  disposition == LITRYN_EDITOR_CARET_QUERY_FOUND);
            CHECK(candidate.source.position == owners * 7 + 4 + width &&
                  work.ordinary_fragments_inspected == 2 && work.allocation_calls == 0 &&
                  work.literal_bytes_inspected == 0);
            CHECK(storage ? work.record_directory_nodes > 0 && work.record_page_owners > 0
                          : work.record_directory_nodes == 0 && work.record_page_owners == 0);
            litryn_editor_range_action_request edit = replacement_request(&f, owners, 0, 1, "X  Y");
            edit.view = storage ? persistent : f.view;
            edit.visual.end.index = owners + sequences * 2;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition planned;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range mapped;
            litryn_editor_range_action_measurement range_work;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &edit, &plan,
                                                         &planned, &capability, &mapped,
                                                         &range_work) == LITRYN_OK);
            if (wrappers == 0)
            {
                CHECK(planned == LITRYN_AUTHORED_EDIT_PREPARED &&
                      range_work.selection.extent.run_records_probed == sequences * 2 + 1 &&
                      range_work.selection.extent.query.ordinary_fragments_inspected ==
                          sequences * 2 &&
                      range_work.selection.extent.query.allocation_calls == 0 &&
                      range_work.authored_edit.allocation_calls == 4);
                printf("folded range storage=%s owners=%zu sequences=%zu width=%zu "
                       "group_fragments=%zu extent_runs=%zu directories=%zu pages=%zu "
                       "source_copied=%zu planner_allocations=%zu\n",
                       storage ? "persistent" : "flat", owners, sequences, width,
                       range_work.selection.extent.query.ordinary_fragments_inspected,
                       range_work.selection.extent.run_records_probed,
                       range_work.selection.extent.query.record_directory_nodes,
                       range_work.selection.extent.query.record_page_owners,
                       range_work.authored_edit.source_bytes_copied,
                       range_work.authored_edit.allocation_calls);
            }
            else
            {
                /* Noncontributing scopes cannot be discarded with selected text. */
                CHECK(planned == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            const litryn_editor_view_measurement projection = litryn_editor_view_measure(f.view);
            printf("folded whitespace storage=%s owners=%zu sequences=%zu width=%zu wrappers=%zu "
                   "projection_records=%zu projection_source=%zu runs=%zu group_fragments=%zu "
                   "query_literal_bytes=%zu directories=%zu pages=%zu query_allocations=%zu\n",
                   storage ? "persistent" : "flat", owners, sequences, width, wrappers,
                   projection.authored_records_inspected, projection.source_bytes_inspected,
                   litryn_editor_view_run_count(f.view), work.ordinary_fragments_inspected,
                   work.literal_bytes_inspected, work.record_directory_nodes,
                   work.record_page_owners, work.allocation_calls);
        }
        litryn_editor_view_destroy(persistent);
        fixture_destroy(&f);
        free(input);
    }
    return true;
}

static bool fragment_range_work(bool full)
{
    CHECK(folded_whitespace_work(full));

    static const struct
    {
        size_t owners, atoms, width;
    } rows[] = {{0, 2, 0},   {10, 2, 0},   {0, 16, 0},   {0, 2, 6},      {10, 2, 6},
                {0, 16, 2},  {1000, 2, 0}, {0, 256, 0},  {0, 1024, 0},   {1000, 2, 6},
                {0, 256, 2}, {0, 1024, 2}, {0, 1, 1024}, {0, 1, 1048576}};

    for (size_t row = 0; row < (full ? COUNT(rows) : 6); ++row)
    {
        const size_t owners = rows[row].owners;
        const size_t atoms = rows[row].atoms;
        const size_t width = rows[row].width ? rows[row].width : 8;
        const size_t length = owners * 7 + atoms * (width + 1) + 1;
        char *input = malloc(length + 1);
        CHECK(input != NULL);
        size_t at = 0;
        for (size_t i = 0; i < owners; ++i)
        {
            memcpy(input + at, "Tail.\n\n", 7);
            at += 7;
        }
        input[at++] = 'a';
        for (size_t i = 0; i < atoms; ++i)
        {
            if (rows[row].width)
                memset(input + at, ' ', width);
            else
                memcpy(input + at, "\\space{}", 8);
            at += width;
            input[at++] = 'b';
        }
        input[at] = 0;
        action_fixture f;
        CHECK(fixture_build(&f, input, length));
        litryn_editor_view *persistent = NULL;
        const litryn_editor_view_request view_request = {f.source,    f.syntax, f.authored,
                                                         {SOURCE_ID}, 1,        length};
        litryn_editor_view_preparation_measurement preparation;
        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view,
                                                    &view_request, &persistent,
                                                    &preparation) == LITRYN_OK &&
              persistent != NULL);
        for (size_t storage = 0; storage < 2; ++storage)
        {
            litryn_editor_range_action_request request =
                replacement_request(&f, owners, 0, 1, "X  Y");
            request.view = storage ? persistent : f.view;
            request.visual.end.index = owners + 2 * atoms;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            litryn_editor_range_action_measurement work;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         &work) == LITRYN_OK &&
                  disposition == LITRYN_AUTHORED_EDIT_PREPARED);
            size_t literal_bytes = 0;
            size_t directories = 0;
            size_t pages = 0;
            const litryn_editor_caret_query_measurement queries[] = {
                work.selection.endpoints[0].query, work.selection.endpoints[1].query,
                work.selection.extent.query};
            for (size_t i = 0; i < COUNT(queries); ++i)
            {
                literal_bytes += queries[i].literal_bytes_inspected;
                directories += queries[i].record_directory_nodes;
                pages += queries[i].record_page_owners;
            }
            CHECK(literal_bytes == atoms + 1 &&
                  work.selection.extent.run_records_probed == atoms * 2 + 1 &&
                  work.selection.extent.block_records_probed == 1 &&
                  work.ownership_records_queried == 6 &&
                  work.selection.extent.query.allocation_calls == 0 &&
                  work.selection.extent.caret_maps_built == 0 &&
                  work.authored_edit.allocation_calls == 4 &&
                  work.authored_edit.text_fragments_inspected == atoms * 2 + 1 &&
                  work.authored_edit.replacement_bytes_inspected == 4);
            CHECK(storage ? directories > 0 && pages > 0 : directories == 0 && pages == 0);
            /* Point lookups repeat directory paths; bound them per participating
             * run rather than pretending there was one initial traversal. */
            CHECK(directories <= (atoms * 5 + 8) * 32 && pages <= (atoms * 5 + 8) * 32);
            CHECK(work.authored_edit.context_bytes_inspected <= atoms * (width + 1) + 16);
            printf("same-Text range storage=%s owners=%zu atoms=%zu width=%zu literal_bytes=%zu "
                   "extent_runs=%zu record_directories=%zu record_page_owners=%zu "
                   "planner_fragments=%zu planner_bytes=%zu planner_allocations=%zu "
                   "syntax_records=%zu\n",
                   storage ? "persistent" : "flat", owners, atoms, width, literal_bytes,
                   work.selection.extent.run_records_probed, directories, pages,
                   work.authored_edit.text_fragments_inspected,
                   work.authored_edit.context_bytes_inspected, work.authored_edit.allocation_calls,
                   work.authored_edit.syntax_records_inspected);
            litryn_authored_text_edit_plan_destroy(plan);
            if (rows[row].width != 0)
            {
                litryn_editor_action_request insertion = insert_request(
                    &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, owners, 1}, " ", 1);
                insertion.view = request.view;
                litryn_editor_action_resolution resolved;
                litryn_editor_action_measurement insertion_work;
                CHECK(create_plan(litryn_allocator_system(), &insertion, &plan, &resolved,
                                  &insertion_work));
                litryn_source_edit edit;
                CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK &&
                      edit.start == owners * 7 + 1 && edit.delete_length == 0 &&
                      edit.insert_length == 8 && memcmp(edit.insert, "\\space{}", 8) == 0);
                /* With the bytes beside the edit read by the comment check, and the byte before
                 * it read by the `\\-` check where an escape could precede it. */
                CHECK(insertion_work.authored_edit.generated_boundary_bytes_inspected == 10 &&
                      insertion_work.authored_edit.context_bytes_inspected ==
                          atoms * (width + 1) + 4 + (owners != 0) &&
                      insertion_work.authored_edit.allocation_calls == 4 &&
                      insertion_work.block_records_queried == 1 &&
                      insertion_work.run_records_queried == 1 &&
                      insertion_work.caret_maps_built == 0);
                printf("generated boundary storage=%s owners=%zu atoms=%zu width=%zu "
                       "boundary_bytes=%zu context_bytes=%zu syntax_records=%zu directories=%zu "
                       "page_owners=%zu allocations=%zu\n",
                       storage ? "persistent" : "flat", owners, atoms, width,
                       insertion_work.authored_edit.generated_boundary_bytes_inspected,
                       insertion_work.authored_edit.context_bytes_inspected,
                       insertion_work.authored_edit.syntax_records_inspected,
                       insertion_work.caret_query.record_directory_nodes,
                       insertion_work.caret_query.record_page_owners,
                       insertion_work.authored_edit.allocation_calls);
                litryn_authored_text_edit_plan_destroy(plan);
            }
        }
        litryn_editor_view_destroy(persistent);
        fixture_destroy(&f);
        free(input);
    }
    const size_t widths[] = {1, 16, 1024, 1048576};
    for (size_t row = 0; row < (full ? COUNT(widths) : 2); ++row)
    {
        const size_t n = widths[row];
        char *payload = malloc(n);
        char *source = malloc(n + 5);
        CHECK(payload != NULL && source != NULL);
        memset(payload, ' ', n);
        memcpy(source, "a X", 3);
        memset(source + 3, ' ', n);
        source[n + 3] = 'b';
        source[n + 4] = 0;
        for (size_t shield = 0; shield < 2; ++shield)
        {
            action_fixture f;
            CHECK(fixture_build(&f, shield ? source : "a X b", shield ? n + 4 : 5));
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, shield ? 3u : 2u},
                shield ? NULL : payload, shield ? 0 : n);
            if (shield)
                request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            litryn_source_edit edit;
            CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK &&
                  edit.start == 2 && edit.delete_length == (shield ? n + 1 : 0) &&
                  edit.insert_length == (shield ? 8 : n * 8));
            CHECK(work.authored_edit.allocation_calls == 4 &&
                  work.authored_edit.replacement_bytes_inspected == (shield ? 0 : n));
            printf("horizontal spelling shield=%zu width=%zu source_copied=%zu "
                   "payload_inspected=%zu boundary_inspected=%zu emitted=%zu allocations=%zu\n",
                   shield, n, work.authored_edit.source_bytes_copied,
                   work.authored_edit.replacement_bytes_inspected,
                   work.authored_edit.generated_boundary_bytes_inspected, edit.insert_length,
                   work.authored_edit.allocation_calls);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        free(source);
        free(payload);
    }
    return true;
}
