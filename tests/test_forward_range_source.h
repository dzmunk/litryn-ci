#ifndef LITRYN_TEST_FORWARD_RANGE_SOURCE_H
#define LITRYN_TEST_FORWARD_RANGE_SOURCE_H
#include "editor_range.h"

static bool source_paragraph_at(const fixture *f, litryn_authored_handle body, size_t position,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    CHECK(litryn_authored_result_node(f->authored, body, &n) == LITRYN_OK);
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_child(f->authored, body, i, &child) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f->authored, child, &info) == LITRYN_OK);
        if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
            continue;
        for (size_t j = 0; j < info.origin_count; ++j)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(f->authored, child, j, &o) == LITRYN_OK);
            if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE && o.start <= position &&
                position - o.start <= o.length)
            {
                *out = child;
                return true;
            }
        }
    }
    return false;
}

static bool range_source_case(const char *marked, const char *expected_body, unsigned action,
                              const char *payload, unsigned mode,
                              litryn_authored_edit_line_ending ending, bool differential)
{
    char body[2048];
    char original[2200];
    char expected[2200];
    size_t endpoints[2] = {0};
    size_t n = 0;
    size_t k = 0;
    for (size_t i = 0; marked[i]; ++i)
    {
        if (marked[i] == '|')
        {
            CHECK(k < 2);
            endpoints[k++] = n;
        }
        else
            body[n++] = marked[i];
    }
    CHECK(k == 2);
    body[n] = 0;
    const char *prefix = "\xef\xbb\xbf-- exterior\r\n\\identity{";
    const size_t offset = strlen(prefix);
    snprintf(original, sizeof(original), "%s%s}\r\n-- untouched", prefix, body);
    snprintf(expected, sizeof(expected), "%s%s}\r\n-- untouched", prefix,
             expected_body ? expected_body : body);
    fixture f;
    litryn_command_report bound;
    litryn_content_binding binding;
    litryn_authored_handle first;
    litryn_authored_handle last;
    CHECK(bind_body(&f, original, mode, &bound, &binding, &first));
    if (mode == 2)
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    CHECK(text_at(f.authored, binding.reference.content, offset + endpoints[0], &first));
    CHECK(text_at(f.authored, binding.reference.content, offset + endpoints[1], &last));
    const litryn_authored_text_edit_request request = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = source_id,
        .expected_revision = litryn_source_revision(f.source),
        .expected_length = strlen(original),
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = first,
        .selection = {offset + endpoints[0], endpoints[1] - endpoints[0],
                      LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    const litryn_authored_content_scope scope = {
        .content = binding.reference.content, .records = 100000, .bytes = 1000000};
    test_allocator_state memory = {0};
    litryn_allocator allocator = test_allocator_make(&memory);
    litryn_authored_format_range *range = NULL;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_measurement work;
    litryn_authored_edit_measurement planned;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    CHECK(litryn_authored_content_format_range_create(allocator, &request, last, scope, &range,
                                                      &cap, &work) == LITRYN_OK);
    litryn_editor_range_measurement unicode = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    if (cap == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        CHECK(litryn_editor_range_certify(f.source, request.expected_revision, f.authored, first,
                                          range, litryn_authored_format_range_count(range) > 1,
                                          action     ? LITRYN_EDITOR_RANGE_CERTIFY
                                          : *payload ? LITRYN_EDITOR_RANGE_REPLACE
                                                     : LITRYN_EDITOR_RANGE_DELETE,
                                          payload, strlen(payload), &cap, &unicode) == LITRYN_OK);
        if (cap == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            litryn_result status =
                action ? litryn_authored_range_paragraph_break_plan(allocator, range, ending, &plan,
                                                                    &disposition, &cap, &planned)
                : *payload
                    ? litryn_authored_range_replace_plan(allocator, range, payload, strlen(payload),
                                                         &plan, &disposition, &cap, &planned)
                    : litryn_authored_range_delete_plan(allocator, range, &plan, &disposition, &cap,
                                                        &planned);
            CHECK(status == LITRYN_OK);
        }
    }
    if (!expected_body)
    {
        CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
    }
    else
    {
        if (!plan)
            fprintf(stderr, "cross source refused cap=%d: %s\n", cap, marked);
        CHECK(plan && cap == LITRYN_AUTHORED_EDIT_CAPABLE &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        size_t fp;
        size_t fl;
        CHECK(litryn_authored_text_edit_plan_footprint(plan, &fp, &fl) == LITRYN_OK &&
              fp >= offset && fp + fl <= offset + n);
        for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
        {
            litryn_source_edit e;
            CHECK(litryn_authored_text_edit_plan_edit(plan, i, &e) == LITRYN_OK &&
                  e.start >= offset && e.start + e.delete_length <= offset + n);
        }
        if (differential)
        {
            fixture root;
            CHECK(create(&root, body, mode));
            litryn_authored_handle content;
            litryn_authored_handle texts[2];
            litryn_authored_handle paragraphs[2];
            CHECK(litryn_authored_result_root_content(root.authored, &content) == LITRYN_OK);
            for (size_t i = 0; i < 2; ++i)
            {
                CHECK(text_at(root.authored, content, endpoints[i], &texts[i]));
                CHECK(source_paragraph_at(&root, content, endpoints[i], &paragraphs[i]));
            }
            litryn_authored_format_range_request rr = {
                .first = {.source = root.source,
                          .syntax = root.syntax,
                          .result = root.authored,
                          .source_id = source_id,
                          .expected_revision = litryn_source_revision(root.source),
                          .expected_length = n,
                          .paragraph = paragraphs[0],
                          .text = texts[0],
                          .selection = {endpoints[0], endpoints[1] - endpoints[0],
                                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}},
                .last_paragraph = paragraphs[1],
                .last_text = texts[1],
                .roles = {LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT}};
            litryn_authored_format_range *root_range = NULL;
            litryn_authored_text_edit_plan *root_plan = NULL;
            CHECK(litryn_authored_format_range_create(allocator, &rr, &root_range, &cap,
                                                      &planned) == LITRYN_OK &&
                  root_range);
            CHECK((action ? litryn_authored_range_paragraph_break_plan(allocator, root_range,
                                                                       ending, &root_plan,
                                                                       &disposition, &cap, &planned)
                   : *payload ? litryn_authored_range_replace_plan(allocator, root_range, payload,
                                                                   strlen(payload), &root_plan,
                                                                   &disposition, &cap, &planned)
                              : litryn_authored_range_delete_plan(allocator, root_range, &root_plan,
                                                                  &disposition, &cap, &planned)) ==
                      LITRYN_OK &&
                  root_plan);
            CHECK(litryn_authored_text_edit_plan_edit_count(root_plan) ==
                  litryn_authored_text_edit_plan_edit_count(plan));
            for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
            {
                litryn_source_edit a;
                litryn_source_edit b;
                CHECK(litryn_authored_text_edit_plan_edit(plan, i, &a) == LITRYN_OK &&
                      litryn_authored_text_edit_plan_edit(root_plan, i, &b) == LITRYN_OK);
                CHECK(a.start == b.start + offset && a.delete_length == b.delete_length &&
                      a.insert_length == b.insert_length &&
                      (!a.insert_length || !memcmp(a.insert, b.insert, a.insert_length)));
            }
            litryn_authored_edit_post_selection a;
            litryn_authored_edit_post_selection b;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &a) == LITRYN_OK &&
                  litryn_authored_text_edit_plan_post_selection(root_plan, &b) == LITRYN_OK);
            CHECK(a.start == b.start + offset && a.kind == b.kind &&
                  a.start_affinity == b.start_affinity);
            litryn_authored_text_edit_plan_destroy(root_plan);
            litryn_authored_format_range_destroy(root_range);
            destroy(&root);
        }
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed);
        char actual[2200] = {0};
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0,
                                 litryn_source_length(f.source), actual) == LITRYN_OK);
        if (strcmp(actual, expected))
            fprintf(stderr, "cross source actual %s expected %s\n", actual, expected);
        CHECK(!strcmp(actual, expected));
    }
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_authored_format_range_destroy(range);
    CHECK(!memory.live_count && !memory.metadata_error);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

static bool range_source_locality(void)
{
    const size_t tails[] = {0, 100, 1000};
    size_t baseline = 0;
    size_t text_baseline = 0;
    for (size_t row = 0; row < 3; ++row)
    {
        char source[16000] = "\\identity{Abc\n\ndeF";
        for (size_t i = 0; i < tails[row]; ++i)
            strcat(source, "\n\nUnrelated.");
        strcat(source, "}");
        fixture f;
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle first;
        litryn_authored_handle last;
        CHECK(bind_body(&f, source, 0, &bound, &body, &first));
        CHECK(text_at(f.authored, body.reference.content, 17, &last));
        litryn_authored_text_edit_request r = {.source = f.source,
                                               .syntax = f.syntax,
                                               .result = f.authored,
                                               .source_id = source_id,
                                               .expected_revision = 1,
                                               .expected_length = strlen(source),
                                               .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                               .target = first,
                                               .selection = {11, 6,
                                                             LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_format_range *range = NULL;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement acquired;
        litryn_authored_edit_measurement planned;
        /* Independent endpoint-owner lookup: adding unrelated later siblings
         * may add binary-search levels, never a scan of every sibling. */
        litryn_authored_edit_selection envelope;
        litryn_authored_edit_measurement text_work;
        CHECK(litryn_authored_content_text_query(
                  litryn_allocator_system(), &r,
                  (litryn_authored_content_scope){
                      .content = body.reference.content, .records = 100000, .bytes = 1000000},
                  &envelope, &cap, &text_work) == LITRYN_OK &&
              cap == LITRYN_AUTHORED_EDIT_CAPABLE && envelope.start == 10 && envelope.length == 3);
        if (!row)
            text_baseline = text_work.authored_records_inspected;
        else
            CHECK(text_work.authored_records_inspected <= text_baseline + 10);
        printf("scoped Text locality tail=%zu authored=%zu syntax=%zu\n", tails[row],
               text_work.authored_records_inspected, text_work.syntax_records_inspected);
        CHECK(litryn_authored_content_format_range_create(
                  litryn_allocator_system(), &r, last,
                  (litryn_authored_content_scope){
                      .content = body.reference.content, .records = 100000, .bytes = 1000000},
                  &range, &cap, &acquired) == LITRYN_OK &&
              range);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        CHECK(litryn_authored_range_replace_plan(litryn_allocator_system(), range, "X", 1, &plan,
                                                 &disposition, &cap, &planned) == LITRYN_OK &&
              plan);
        const size_t records =
            acquired.authored_records_inspected + planned.authored_records_inspected;
        if (!row)
            baseline = records;
        else
        {
            size_t levels = 0;
            for (size_t n = tails[row] + 2; n; n /= 2)
                ++levels;
            CHECK(records <= baseline + 32 * levels);
        }
        printf("scoped range locality tail=%zu authored=%zu syntax=%zu profile_events=%zu "
               "context_bytes=%zu allocations=%zu\n",
               tails[row], records,
               acquired.syntax_records_inspected + planned.syntax_records_inspected,
               acquired.profile_events_inspected + planned.profile_events_inspected,
               acquired.context_bytes_inspected + planned.context_bytes_inspected,
               acquired.allocation_calls + planned.allocation_calls);
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_authored_format_range_destroy(range);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    return true;
}

static bool cross_range_sources(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
        for (unsigned e = 0; e < 3; ++e)
        {
            litryn_authored_edit_line_ending ending = (litryn_authored_edit_line_ending)e;
            const char *sep = e == 0 ? "\n\n" : e == 1 ? "\r\n\r\n" : "\r\r";
            char result[256];
            CHECK(range_source_case("A|bc\n\n\\blankline{}\n\nde|F", "AXF", 0, "X", mode, ending,
                                    true));
            CHECK(range_source_case("A|bc\n\nMiddle\n\nde|F", "AF", 0, "", mode, ending, true));
            snprintf(result, sizeof(result), "A%sF", sep);
            CHECK(range_source_case("A|bc\n\nMiddle\n\nde|F", result, 1, "", mode, ending, true));
            snprintf(result, sizeof(result), "\\blankline{}%s\\blankline{}", sep);
            CHECK(range_source_case("|Abc\n\nMiddle\n\ndeF|", result, 1, "", mode, ending, false));
            CHECK(range_source_case("|Abc\n\n\\blankline{}\n\ndeF|", "\\blankline{}", 0, "", mode,
                                    ending, true));
            CHECK(range_source_case("A| \\strong{B} |C", "AXC", 0, "X", mode, ending, true));
            CHECK(range_source_case("é|中\n\nΩ|Z", "éXZ", 0, "X", mode, ending, true));
        }
    CHECK(range_source_case("A|bc\n\n\\unknown{middle}\n\nde|F", NULL, 0, "X", 0,
                            LITRYN_AUTHORED_EDIT_LINE_LF, false));
    CHECK(range_source_case("A|bc\n-- [hidden] \n\nde|F", NULL, 0, "X", 0,
                            LITRYN_AUTHORED_EDIT_LINE_LF, false));
    CHECK(range_source_case("A|b\\newline{}c\n\nde|F", NULL, 1, "", 0, LITRYN_AUTHORED_EDIT_LINE_LF,
                            false));
    /* Removing a separator would fuse regional indicators into one flag grapheme. */
    CHECK(range_source_case("🇩|x\n\ny|🇰", NULL, 0, "", 0, LITRYN_AUTHORED_EDIT_LINE_LF, false));
    CHECK(
        range_source_case("A|\\strong{B}|A", NULL, 1, "", 0, LITRYN_AUTHORED_EDIT_LINE_LF, false));
    CHECK(range_source_case("A|A\\strong{B}A|A", "A\n\nA", 1, "", 0, LITRYN_AUTHORED_EDIT_LINE_LF,
                            true));
    CHECK(range_source_case("\\strong{A|B} \\emph{C|D}", "\\strong{AX}\\emph{D}", 0, "X", 0,
                            LITRYN_AUTHORED_EDIT_LINE_LF, true));
    CHECK(range_source_case("\\strong{A|B} \\emph{C|D}", "\\strong{A}\\emph{D}", 0, "", 0,
                            LITRYN_AUTHORED_EDIT_LINE_LF, true));
    CHECK(range_source_case("\\strong{A|B} \\emph{C|D}", "\\strong{A}\n\n\\emph{D}", 1, "", 0,
                            LITRYN_AUTHORED_EDIT_LINE_LF, true));
    CHECK(range_source_case("A|bc\n\nde|F", NULL, 0, "́", 0, LITRYN_AUTHORED_EDIT_LINE_LF, false));
    CHECK(range_source_locality());
    puts("scoped cross-range source: 63 exact/root differential cases, UTF-8/seam and structural "
         "refusals");
    return true;
}
#endif
