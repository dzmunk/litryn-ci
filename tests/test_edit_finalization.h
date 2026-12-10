#ifndef LITRYN_TEST_EDIT_FINALIZATION_H
#define LITRYN_TEST_EDIT_FINALIZATION_H

/* Raw byte finalization controls are deliberately below semantic admission. */
static bool finalization_error(const litryn_authored_edit_test_batch *request,
                               litryn_result expected, bool fail_allocation)
{
    test_allocator_state counter = {.fail_on_attempt = fail_allocation ? 1u : 0u};
    litryn_authored_text_edit_plan *plan = (void *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    litryn_authored_edit_measurement work = {.allocation_calls = 123};
    unsigned char saved[sizeof(work)];
    memcpy(saved, &work, sizeof(work));
    CHECK(litryn_authored_text_edit_plan_test_batch(test_allocator_make(&counter), request, &plan,
                                                    &disposition, &capability, &work) == expected &&
          plan == (void *)(uintptr_t)1 && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
          memcmp(saved, &work, sizeof(work)) == 0 && allocator_balanced(&counter));
    return true;
}

static bool edit_finalization_structural(void)
{
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "\\blankline()\\blankline()", 24,
                               &source) == LITRYN_OK);

    const struct
    {
        size_t position;
        litryn_authored_selection_role first, last;
        litryn_authored_edit_affinity start, end;
        bool caret;
    } cases[] = {{12, LITRYN_AUTHORED_SELECTION_AFTER_BLOCK, LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK,
                  LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, false},
                 {0, LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK, LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK,
                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, false},
                 {0, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT,
                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, true}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        const litryn_authored_edit_test_batch request = {
            .source = source,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = 24,
            .footprint_start = cases[i].position,
            .footprint_end = cases[i].position,
            .post = {cases[i].position, 0, cases[i].start, cases[i].end},
            .roles = {cases[i].first, cases[i].last}};
        CHECK(finalization_error(&request, LITRYN_ERROR_OUT_OF_MEMORY, true));
        test_allocator_state counter = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_text_edit_plan_test_batch(test_allocator_make(&counter), &request,
                                                        &plan, &disposition, &capability,
                                                        &work) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE && work.allocation_calls == 1 &&
              work.source_bytes_copied == 0 && work.source_bytes_compared == 0 &&
              litryn_authored_text_edit_plan_edit_count(plan) == 0);
        litryn_authored_edit_caret caret = {.position = SIZE_MAX};
        CHECK(test_plan_caret(plan, &caret) ==
                  (cases[i].caret ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT) &&
              caret.position == (cases[i].caret ? cases[i].position : SIZE_MAX));
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == cases[i].position && post.length == 0 &&
              post.roles[0] == cases[i].first && post.roles[1] == cases[i].last &&
              post.start_affinity == cases[i].start && post.end_affinity == cases[i].end);
        bool changed = true;
        CHECK(litryn_source_compact(source, 1) == LITRYN_OK &&
              litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
              !changed && litryn_source_revision(source) == 1 &&
              source_is(source, "\\blankline()\\blankline()", 24));
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocator_balanced(&counter));
    }
    litryn_source_destroy(source);
    return true;
}

static bool edit_finalization_bytes(void)
{
    const struct
    {
        bytes before, after;
        litryn_source_edit edits[4];
        size_t count, effective, compared, post;
    } rows[] = {
        {B("abcd"), B("abXYcd"), {{2, 0, "XY", 2}}, 1, 1, 0, 4},
        {B("abcd"), B("ad"), {{1, 2, NULL, 0}}, 1, 1, 0, 1},
        {B("abcd"), B("aXd"), {{1, 2, "X", 1}}, 1, 1, 0, 2},
        {B("abcd"), B("abcd"), {{1, 2, "bc", 2}}, 1, 0, 2, 3},
        {B("abcd"), B("abcd"), {{2, 0, NULL, 0}}, 1, 0, 0, 2},
        {B("abcd"), B("abcd"), {{0}}, 0, 0, 0, 1},
        {B("abcd"), B("abcd"), {{0, 1, "a", 1}, {1, 2, "bc", 2}, {3, 1, "d", 1}}, 3, 0, 4, 1},
        {B("abcd"),
         B("aXcd"),
         {{0, 1, "a", 1}, {1, 1, "X", 1}, {2, 0, NULL, 0}, {3, 1, "d", 1}},
         4,
         1,
         3,
         2},
        {B("\0\r\n\xc3\xa9\xffx\0"),
         B("\0\r\n\xc3\xa9\xffx\0"),
         {{0, 8, "\0\r\n\xc3\xa9\xffx\0", 8}},
         1,
         0,
         8,
         0},
        {B("\0\r\n\xc3\xa9\xffx\0"),
         B("!\r\n\xc3\xa9\xffx\0"),
         {{0, 8, "!\r\n\xc3\xa9\xffx\0", 8}},
         1,
         1,
         8,
         0},
        {B("\0\r\n\xc3\xa9\xffx\0"),
         B("\0\r\n\xc3!\xffx\0"),
         {{0, 8, "\0\r\n\xc3!\xffx\0", 8}},
         1,
         1,
         8,
         0},
        {B("\0\r\n\xc3\xa9\xffx\0"),
         B("\0\r\n\xc3\xa9\xffx!"),
         {{0, 8, "\0\r\n\xc3\xa9\xffx!", 8}},
         1,
         1,
         8,
         0},
    };

    for (size_t row = 0; row < COUNT(rows); ++row)
        for (size_t storage = 0; storage < 3; ++storage)
        {
            litryn_source *source = NULL;
            litryn_source *other = NULL;
            CHECK(litryn_source_create(litryn_allocator_system(), rows[row].before.data,
                                       rows[row].before.length, &source) == LITRYN_OK);
            if (storage != 0)
            {
                for (size_t i = 0; i < rows[row].before.length; ++i)
                {
                    const unsigned char temporary = (unsigned char)rows[row].before.data[i] ^ 1u;
                    litryn_source_edit edit = {i, 1, &temporary, 1};
                    CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) ==
                          LITRYN_OK);
                    edit.insert = rows[row].before.data + i;
                    CHECK(litryn_source_apply(source, litryn_source_revision(source), &edit, 1) ==
                          LITRYN_OK);
                }
                CHECK(litryn_source_tree_piece_count(source) == rows[row].before.length);
                if (storage == 2)
                    CHECK(litryn_source_compact(source, litryn_source_revision(source)) ==
                          LITRYN_OK);
            }
            const litryn_u64 revision = litryn_source_revision(source);
            unsigned char payloads[4][8];
            litryn_source_edit edits[4];
            memcpy(edits, rows[row].edits, sizeof(edits));
            for (size_t i = 0; i < rows[row].count; ++i)
                if (edits[i].insert_length != 0)
                {
                    memcpy(payloads[i], edits[i].insert, edits[i].insert_length);
                    edits[i].insert = payloads[i];
                }
            const litryn_authored_edit_test_batch request = {
                .source = source,
                .source_id = {SOURCE_ID},
                .expected_revision = revision,
                .expected_length = rows[row].before.length,
                .edits = edits,
                .edit_count = rows[row].count,
                .footprint_start = 0,
                .footprint_end = rows[row].before.length,
                .post = {rows[row].post, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                         LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
            CHECK(finalization_error(&request, LITRYN_ERROR_OUT_OF_MEMORY, true));
            test_allocator_state counter = {0};
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work;
            CHECK(litryn_authored_text_edit_plan_test_batch(test_allocator_make(&counter), &request,
                                                            &plan, &disposition, &capability,
                                                            &work) == LITRYN_OK &&
                  disposition == (rows[row].effective ? LITRYN_AUTHORED_EDIT_PREPARED
                                                      : LITRYN_AUTHORED_EDIT_NOOP) &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE && work.allocation_calls == 1 &&
                  counter.attempts == 1 && counter.live_count == 1 &&
                  work.source_bytes_copied == 0 &&
                  work.source_bytes_compared == rows[row].compared &&
                  work.context_bytes_inspected == 0 &&
                  litryn_authored_text_edit_plan_edit_count(plan) == rows[row].effective);
            size_t start;
            size_t length;
            CHECK(litryn_authored_text_edit_plan_footprint(plan, &start, &length) == LITRYN_OK &&
                  start == 0 && length == rows[row].before.length);
            if (rows[row].effective)
            {
                const size_t index = row == 7 ? 1 : 0;
                litryn_source_edit edit;
                CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK &&
                      edit.start == rows[row].edits[index].start &&
                      edit.delete_length == rows[row].edits[index].delete_length &&
                      edit.insert_length == rows[row].edits[index].insert_length &&
                      (edit.insert_length == 0 || memcmp(edit.insert, rows[row].edits[index].insert,
                                                         edit.insert_length) == 0));
                litryn_text_transition transition;
                litryn_text_change changes[4];
                CHECK(test_plan_transition(plan, request.expected_revision, request.expected_length,
                                           changes, 4, &transition) == LITRYN_OK &&
                      transition.count == 1 && transition.old_length == rows[row].before.length &&
                      transition.new_length == rows[row].after.length &&
                      transition.changes[0].old_start == edit.start &&
                      transition.changes[0].old_length == edit.delete_length &&
                      transition.changes[0].new_length == edit.insert_length);
            }
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.start == rows[row].post && post.length == 1 &&
                  post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                  post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                  post.revision == revision + (rows[row].effective ? 1u : 0u));
            memset(payloads, '?', sizeof(payloads)); /* Final payload cannot borrow these. */
            CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
            CHECK(litryn_source_create(litryn_allocator_system(), rows[row].before.data,
                                       rows[row].before.length, &other) == LITRYN_OK);
            other->revision = revision;
            bool changed = true;
            CHECK(litryn_authored_text_edit_plan_apply(plan, other, &changed) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  changed);
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed == (rows[row].effective != 0) &&
                  litryn_source_revision(source) == post.revision &&
                  source_is(source, rows[row].after.data, rows[row].after.length));
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(allocator_balanced(&counter));
            litryn_source_destroy(other);
            litryn_source_destroy(source);
        }
    return true;
}

static bool edit_finalization_variable_batch(void)
{
    for (size_t count = 2; count <= 128; count *= 2)
    {
        unsigned char before[256];
        unsigned char after[256];
        memset(before, 'a', sizeof(before));
        memset(after, 'a', sizeof(after));
        litryn_source_edit edits[128];
        for (size_t i = 0; i < count; ++i)
        {
            edits[i] = (litryn_source_edit){i * 2, 1, "X", 1};
            after[i * 2] = 'X';
        }
        litryn_source *source = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), before, sizeof(before), &source) ==
              LITRYN_OK);
        const litryn_authored_edit_test_batch request = {
            .source = source,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = sizeof(before),
            .edits = edits,
            .edit_count = count,
            .footprint_end = sizeof(before),
            .post = {0, sizeof(before), LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                     LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        const size_t allocations = count > 4 ? 3 : 1;
        for (size_t fail = 1; fail <= allocations; ++fail)
        {
            test_allocator_state counter = {.fail_on_attempt = fail};
            litryn_authored_text_edit_plan *plan = (void *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
            litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            CHECK(litryn_authored_text_edit_plan_test_batch(test_allocator_make(&counter), &request,
                                                            &plan, &disposition, &capability,
                                                            NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  plan == (void *)(uintptr_t)1 && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  allocator_balanced(&counter));
        }
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_text_edit_plan_test_batch(litryn_allocator_system(), &request, &plan,
                                                        &disposition, &capability,
                                                        &work) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              litryn_authored_text_edit_plan_edit_count(plan) == count &&
              work.allocation_calls == (count > 4 ? 2u : 1u) &&
              work.source_bytes_compared == count);
        litryn_text_transition transition;
        litryn_text_change changes[128];
        CHECK(test_plan_transition(plan, request.expected_revision, request.expected_length,
                                   changes, 128, &transition) == LITRYN_OK &&
              transition.count == count &&
              litryn_text_transition_validate(&transition) == LITRYN_OK);
        memset(edits, 0, sizeof(edits));
        bool changed = false;
        unsigned char actual[256];
        CHECK(litryn_source_compact(source, 1) == LITRYN_OK &&
              litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
              changed && litryn_source_revision(source) == 2 &&
              litryn_source_copy(source, 2, 0, sizeof(actual), actual) == LITRYN_OK &&
              memcmp(actual, after, sizeof(actual)) == 0);
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_source_destroy(source);
    }
    return true;
}

static bool edit_finalization_literal_planner(void)
{
    const struct
    {
        const char *replacement, *expected;
        size_t removed;
        bool noop;
    } rows[] = {{"word", "a word z\n", 4, true},     {"Word", "a Word z\n", 4, false},
                {"woRd", "a woRd z\n", 4, false},    {"worD", "a worD z\n", 4, false},
                {"x", "a x z\n", 4, false},          {"", "a \\space()z\n", 4, false},
                {"next", "a nextword z\n", 0, false}};

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, "a word z\n", 9));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 2, &text));
        const size_t inserted = strlen(rows[i].replacement);
        const litryn_authored_text_edit_request request =
            planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, rows[i].removed,
                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                            rows[i].removed ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                            : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                            rows[i].replacement, inserted);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                    &capability, &work) == LITRYN_OK &&
              disposition ==
                  (rows[i].noop ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED) &&
              /* Two are the byte before the edit, read by the `\\-` and comment checks; the
               * `\\space` row reads the byte after it too, which decides its `()`. */
              work.allocation_calls == 4 && work.source_bytes_copied == (i == 5 ? 11u : 10u) &&
              work.source_bytes_compared == (i < 4 ? 4u : 0u));
        if (!rows[i].noop)
        {
            litryn_source_edit edit;
            CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 1 &&
                  litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK &&
                  edit.start == 2 && edit.delete_length == (i == 5 ? 5 : rows[i].removed) &&
                  edit.insert_length == (i == 5 ? 8 : inserted) &&
                  memcmp(edit.insert, i == 5 ? "\\space()" : rows[i].replacement,
                         i == 5 ? 8 : inserted) == 0);
        }
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == 2 + inserted && post.length == 0 &&
              post.start_affinity == (inserted ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                               : LITRYN_AUTHORED_EDIT_BEFORE_NEXT) &&
              post.end_affinity == post.start_affinity);
        CHECK(apply_owned_plan(&f, plan, rows[i].expected, strlen(rows[i].expected), NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool edit_finalization_validation(void)
{
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "abcd", 4, &source) == LITRYN_OK);
    const litryn_source_edit valid[] = {{0, 1, "a", 1}, {2, 1, "X", 1}};
    const litryn_authored_edit_test_batch valid_request = {
        .source = source,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 4,
        .edits = valid,
        .edit_count = 2,
        .footprint_start = 0,
        .footprint_end = 4,
        .post = {1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    for (size_t fault = 0; fault < 23; ++fault)
    {
        litryn_authored_edit_test_batch request = valid_request;
        litryn_source_edit edits[2];
        memcpy(edits, valid, sizeof(edits));
        request.edits = edits;
        litryn_result expected = LITRYN_ERROR_INVALID_ARGUMENT;
        switch (fault)
        {
            case 0:
                request.source = NULL;
                break;
            case 1:
                request.expected_revision = 2;
                expected = LITRYN_ERROR_REVISION_MISMATCH;
                break;
            case 2:
                request.expected_length = 5;
                break;
            case 3:
                edits[1].start = 5;
                break;
            case 4:
                edits[1].delete_length = 3;
                break;
            case 5:
                edits[1].insert = NULL;
                break;
            case 6:
                edits[1].start = 0;
                break;
            case 7:
                edits[0].delete_length = 3;
                break;
            case 8:
                request.footprint_start = 5;
                break;
            case 9:
                request.footprint_end = SIZE_MAX;
                break;
            case 10:
                request.post.start = 5;
                expected = LITRYN_ERROR_OVERFLOW;
                break;
            case 11:
                request.post.length = SIZE_MAX;
                expected = LITRYN_ERROR_OVERFLOW;
                break;
            case 12:
                edits[1].insert_length = SIZE_MAX;
                expected = LITRYN_ERROR_OVERFLOW;
                break;
            case 13:
                request.edit_count = SIZE_MAX;
                expected = LITRYN_ERROR_OVERFLOW;
                break;
            case 14:
                request.post.start_affinity = (litryn_authored_edit_affinity)99;
                break;
            case 15:
                edits[0].start = 2;
                edits[1].start = 1;
                break;
            case 16:
                request.post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                break; /* A collapsed Text caret still needs one affinity. */
            case 17:
                request.roles[0] = (litryn_authored_selection_role)99;
                break;
            case 18:
                request.roles[1] = (litryn_authored_selection_role)-1;
                break;
            case 19:
                request.roles[0] = LITRYN_AUTHORED_SELECTION_AFTER_BLOCK;
                break; /* AFTER_BLOCK cannot have BEFORE_NEXT affinity. */
            case 20:
                request.roles[1] = LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK;
                request.post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                break;
            case 21:
                request.roles[0] = LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK;
                request.post.start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                break;
            default:
                request.source_id.value = 0;
                break;
        }
        CHECK(finalization_error(&request, expected, false));
        CHECK(source_is(source, "abcd", 4) && litryn_source_revision(source) == 1);
    }
    /* Empty and unequal-length batches cannot bypass source-state checks. */
    for (size_t count = 0; count < 2; ++count)
    {
        const litryn_source_edit deletion = {1, 1, NULL, 0};
        litryn_authored_edit_test_batch request = valid_request;
        request.edits = &deletion;
        request.edit_count = count;
        request.expected_revision = 2;
        CHECK(finalization_error(&request, LITRYN_ERROR_REVISION_MISMATCH, false));
        request.expected_revision = 1;
        request.expected_length = 5;
        CHECK(finalization_error(&request, LITRYN_ERROR_INVALID_ARGUMENT, false));
    }
    /* A failed span traversal is an error, never evidence of unequal bytes. */
    const litryn_source_node_id root = source->root;
    source->root = LITRYN_SOURCE_NODE_NONE;
    CHECK(finalization_error(&valid_request, LITRYN_ERROR_INVALID_ARGUMENT, false));
    source->root = root;
    source->revision = UINT64_MAX;
    litryn_authored_edit_test_batch request = valid_request;
    request.expected_revision = UINT64_MAX;
    CHECK(finalization_error(&request, LITRYN_ERROR_LIMIT, false));
    request.edit_count = 1; /* Identical replacement still succeeds at exhaustion. */
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_text_edit_plan_test_batch(litryn_allocator_system(), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK && !changed &&
          litryn_source_revision(source) == UINT64_MAX);
    litryn_authored_text_edit_plan_destroy(plan);
    source->revision = 1;
    /* Keep separate effective changes even when their aggregate bytes cancel. */
    const litryn_source_edit cancel[] = {{0, 1, NULL, 0}, {1, 0, "a", 1}};
    request = valid_request;
    request.edits = cancel;
    CHECK(litryn_authored_text_edit_plan_test_batch(litryn_allocator_system(), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          litryn_authored_text_edit_plan_edit_count(plan) == 2);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(source);
    return true;
}
#endif
