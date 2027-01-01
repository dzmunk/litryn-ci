/* The source and history see the same bounded batch as a visual edit. Check the
 * whole batch before a no-op, and the copied edits in both directions. */
static bool edit_finalization_structural(void)
{
    static const char source[] = "\\paginate(s){\\blankline()\\blankline()}";
    const size_t start = sizeof("\\paginate(s){") - 1;
    const size_t width = sizeof("\\blankline()") - 1;
    fixture f;
    CHECK(build_fixture(&f, source, sizeof(source) - 1));
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t at = start + i * width;
        size_t position;
        bool found = false;
        CHECK(litryn_general_edit_empty_stop(f.source, 1, f.syntax, at, at + width, &position,
                                             &found, NULL) == LITRYN_OK &&
              found && position == at);
        litryn_general_edit *plan = NULL;
        CHECK(litryn_general_edit_plan(litryn_allocator_system(), f.source, 1, f.syntax, at,
                                       at + width, "Z", 1, LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                       LITRYN_AUTHORED_EDIT_LINE_LF, &plan) == LITRYN_OK &&
              plan);
        const litryn_authored_edit_post_selection caret = litryn_general_edit_post(plan);
        const litryn_source_edit *edits;
        size_t count;
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK &&
              litryn_general_edit_batch(plan, f.source, &edits, &count) == LITRYN_OK && count &&
              caret.revision == 2 && !caret.length && caret.start_affinity == caret.end_affinity);
        litryn_general_edit_destroy(plan);
    }
    const litryn_source_edit same[] = {{start, width, source + start, width},
                                       {start + width, width, source + start + width, width}};
    CHECK(litryn_source_apply(f.source, 1, same, 2) == LITRYN_OK &&
          litryn_source_revision(f.source) == 1 && source_is(f.source, source, sizeof(source) - 1));
    destroy_fixture(&f);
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
            litryn_source_history *history = NULL;
            litryn_source_history_entry *entry = NULL;
            test_allocator_state counted = {0};
            CHECK(litryn_source_history_create(test_allocator_make(&counted), 4, 64000, &history) ==
                  LITRYN_OK);
            bool same = false;
            CHECK(litryn_edits_same(source, revision, edits, rows[row].count, &same) == LITRYN_OK &&
                  same == (rows[row].effective == 0));
            size_t compared = 0;
            size_t changes = 0;
            for (size_t i = 0; i < rows[row].count; ++i)
            {
                bool equals = false;
                const litryn_source_edit e = edits[i];
                litryn_source_metrics_reset(source);
                CHECK(litryn_edits_same(source, revision, edits + i, 1, &equals) == LITRYN_OK);
                const size_t spans = litryn_source_measure(source).activity.visited_spans;
                const size_t read = e.delete_length == e.insert_length ? e.insert_length : 0;
                CHECK(read ? spans > 0 && spans <= read : spans == 0);
                compared += read;
                changes += !equals;
            }
            CHECK(compared == rows[row].compared && changes == rows[row].effective);
            const size_t before = counted.attempts;
            CHECK(litryn_source_history_prepare(history, source, revision, edits, rows[row].count,
                                                1, &entry) == LITRYN_OK &&
                  !!entry == !!changes);
            CHECK(!same || before == counted.attempts);
            memset(payloads, 0, sizeof(payloads));
            memset(edits, 0, sizeof(edits));
            CHECK(litryn_source_compact(source, revision) == LITRYN_OK);
            const litryn_source_edit *batch = NULL;
            size_t count = 0;
            if (entry)
            {
                litryn_source_history_entry_batch(entry, true, &batch, &count);
                CHECK(count == rows[row].count && batch);
                litryn_text_transition transition;
                litryn_text_change spans[4];
                CHECK(test_plan_transition(batch, count, revision, rows[row].before.length, spans,
                                           4, &transition) == LITRYN_OK &&
                      litryn_text_transition_validate(&transition) == LITRYN_OK &&
                      transition.new_length == rows[row].after.length);
                for (size_t i = 0; i < count; ++i)
                {
                    const litryn_source_edit want = rows[row].edits[i];
                    CHECK(batch[i].start == want.start &&
                          batch[i].delete_length == want.delete_length &&
                          batch[i].insert_length == want.insert_length &&
                          (!want.insert_length ||
                           !memcmp(batch[i].insert, want.insert, want.insert_length)));
                }
            }
            CHECK(litryn_source_apply(source, revision, batch, count) == LITRYN_OK &&
                  litryn_source_revision(source) == revision + !same &&
                  source_is(source, rows[row].after.data, rows[row].after.length));
            if (entry)
            {
                litryn_source_history_entry_batch(entry, false, &batch, &count);
                CHECK(litryn_source_apply(source, revision + 1, batch, count) == LITRYN_OK &&
                      litryn_source_revision(source) == revision + 2 &&
                      source_is(source, rows[row].before.data, rows[row].before.length));
                litryn_source_history_discard(entry);
            }
            litryn_source_history_destroy(history);
            CHECK(allocator_balanced(&counted));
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
        size_t attempts = 0;
        for (size_t fail = 0; fail <= attempts; ++fail)
        {
            test_allocator_state memory = {0};
            litryn_source_history *history = NULL;
            CHECK(litryn_source_history_create(test_allocator_make(&memory), 4, 64000, &history) ==
                  LITRYN_OK);
            const size_t first = memory.attempts;
            memory.fail_on_attempt = fail ? first + fail : 0;
            litryn_source_history_entry *entry = (void *)(uintptr_t)1;
            const litryn_result result =
                litryn_source_history_prepare(history, source, 1, edits, count, 1, &entry);
            if (fail)
            {
                CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && entry == (void *)(uintptr_t)1 &&
                      !litryn_source_history_get(history).steps &&
                      litryn_source_revision(source) == 1);
                memory.fail_on_attempt = 0;
                CHECK(litryn_source_history_prepare(history, source, 1, edits, count, 1, &entry) ==
                          LITRYN_OK &&
                      entry);
            }
            else
            {
                attempts = memory.attempts - first;
                CHECK(result == LITRYN_OK && entry && attempts);
            }
            const litryn_source_edit *batch;
            size_t stored;
            litryn_source_history_entry_batch(entry, true, &batch, &stored);
            litryn_text_transition transition;
            litryn_text_change changes[128];
            CHECK(stored == count &&
                  test_plan_transition(batch, stored, 1, sizeof(before), changes, 128,
                                       &transition) == LITRYN_OK &&
                  transition.count == count &&
                  litryn_text_transition_validate(&transition) == LITRYN_OK);
            if (fail == attempts)
            {
                memset(edits, 0, sizeof(edits));
                unsigned char actual[256];
                CHECK(litryn_source_compact(source, 1) == LITRYN_OK &&
                      litryn_source_apply(source, 1, batch, stored) == LITRYN_OK &&
                      litryn_source_revision(source) == 2 &&
                      litryn_source_copy(source, 2, 0, sizeof(actual), actual) == LITRYN_OK &&
                      !memcmp(actual, after, sizeof(actual)));
            }
            litryn_source_history_discard(entry);
            litryn_source_history_destroy(history);
            CHECK(allocator_balanced(&memory));
        }
        litryn_source_destroy(source);
    }
    return true;
}

/* The text typed in a word commits as one owned edit. */
static bool edit_finalization_typed_word(void)
{
    fixture f;
    CHECK(build_fixture(&f, "a word z\n", 9));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 2, &text));
    const text_probe request = insertion(&f, text, 2, "next", 4);
    litryn_general_edit *plan = NULL;
    litryn_authored_edit_measurement work;
    test_allocator_state memory = {0};
    CHECK(probe_plan(test_allocator_make(&memory), &request, &plan, &work) == LITRYN_OK && plan &&
          work.text_fragments_inspected && memory.attempts);
    litryn_general_edit_destroy(plan);
    CHECK(allocator_balanced(&memory));
    CHECK(expect_plan(&request, 2, 0, (bytes)B("next"), 6, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    CHECK(apply_owned_plan(&f, plan, "a nextword z\n", 13, NULL));
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool edit_finalization_validation(void)
{
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "abcd", 4, &source) == LITRYN_OK);
    const litryn_source_edit valid[] = {{0, 1, "a", 1}, {2, 1, "X", 1}};
    const litryn_source_edit faults[][2] = {
        {{0, 1, "a", 1}, {5, 1, "X", 1}},   {{0, 1, "a", 1}, {2, 3, "X", 1}},
        {{0, 1, "a", 1}, {2, 1, NULL, 1}},  {{0, 1, "a", 1}, {0, 1, "X", 1}},
        {{0, 3, "abc", 3}, {2, 1, "X", 1}}, {{0, 0, NULL, 0}, {0, 1, "X", 1}},
        {{2, 1, "c", 1}, {1, 1, "X", 1}},   {{0, 1, "a", 1}, {2, 1, "X", SIZE_MAX}}};
    litryn_source_history *history = NULL;
    CHECK(litryn_source_history_create(litryn_allocator_system(), 4, 64000, &history) == LITRYN_OK);
    litryn_source_history_entry *entry = (void *)(uintptr_t)1;
    for (size_t i = 0; i < COUNT(faults); ++i)
    {
        const litryn_result expected =
            i + 1 == COUNT(faults) ? LITRYN_ERROR_OVERFLOW : LITRYN_ERROR_INVALID_ARGUMENT;
        CHECK(litryn_source_history_prepare(history, source, 1, faults[i], 2, 1, &entry) ==
                  expected &&
              entry == (void *)(uintptr_t)1 && !litryn_source_history_get(history).steps);
        CHECK(litryn_source_apply(source, 1, faults[i], 2) == expected &&
              litryn_source_revision(source) == 1 && source_is(source, "abcd", 4));
    }
    CHECK(litryn_source_history_prepare(history, NULL, 1, valid, 2, 1, &entry) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare(history, source, 1, NULL, 1, 1, &entry) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_history_prepare(history, source, 1, valid, SIZE_MAX, 1, &entry) ==
          LITRYN_ERROR_OVERFLOW);
    for (size_t count = 0; count <= 2; ++count)
    {
        CHECK(litryn_source_history_prepare(history, source, 2, valid, count, 1, &entry) ==
                  LITRYN_ERROR_REVISION_MISMATCH &&
              entry == (void *)(uintptr_t)1 &&
              litryn_source_apply(source, 2, valid, count) == LITRYN_ERROR_REVISION_MISMATCH);
    }
    /* A failed span traversal is an error, never evidence of unequal bytes. */
    const litryn_source_node_id root = source->root;
    source->root = LITRYN_SOURCE_NODE_NONE;
    bool same = true;
    char copy = 'x';
    CHECK(litryn_source_copy(source, 1, 0, 1, &copy) == LITRYN_ERROR_INVALID_ARGUMENT &&
          copy == 'x');
    CHECK(litryn_edits_same(source, 1, valid, 2, &same) == LITRYN_ERROR_INVALID_ARGUMENT && same);
    CHECK(litryn_source_history_prepare(history, source, 1, valid, 2, 1, &entry) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          entry == (void *)(uintptr_t)1);
    source->root = root;
    source->revision = UINT64_MAX;
    CHECK(litryn_source_apply(source, UINT64_MAX, valid, 2) == LITRYN_ERROR_LIMIT &&
          litryn_source_apply(source, UINT64_MAX, valid, 1) == LITRYN_OK &&
          litryn_source_revision(source) == UINT64_MAX);
    source->revision = 1;
    /* Keep separate effective changes even when their aggregate bytes cancel. */
    const litryn_source_edit cancel[] = {{0, 1, NULL, 0}, {1, 0, "a", 1}};
    CHECK(litryn_edits_same(source, 1, cancel, 2, &same) == LITRYN_OK && !same &&
          litryn_source_history_prepare(history, source, 1, cancel, 2, 1, &entry) == LITRYN_OK &&
          entry);
    const litryn_source_edit *batch;
    size_t count;
    litryn_source_history_entry_batch(entry, true, &batch, &count);
    CHECK(count == 2 && batch[0].delete_length == 1 && batch[1].insert_length == 1);
    litryn_source_history_discard(entry);
    litryn_source_history_destroy(history);
    litryn_source_destroy(source);
    return true;
}
