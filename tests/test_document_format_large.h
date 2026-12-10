#ifndef LITRYN_TEST_DOCUMENT_FORMAT_LARGE_H
#define LITRYN_TEST_DOCUMENT_FORMAT_LARGE_H

/* Optional test-only libc observation brackets exactly the action planner. */
#ifndef LITRYN_TEST_FORMAT_BEGIN
#define LITRYN_TEST_FORMAT_BEGIN() ((void)0)
#define LITRYN_TEST_FORMAT_END() ((void)0)
#endif

typedef struct format_arena
{
    unsigned char *memory;
    size_t capacity, used, calls, bytes, releases;
    bool invalid;
} format_arena;

static void *format_arena_allocate(void *user, size_t size, size_t alignment)
{
    format_arena *arena = user;
    const size_t padding = (alignment - arena->used % alignment) % alignment;
    if (padding > arena->capacity - arena->used || size > arena->capacity - arena->used - padding)
        return NULL;
    void *memory = arena->memory + arena->used + padding;
    arena->used += padding + size;
    ++arena->calls;
    arena->bytes += size;
    return memory;
}

static void format_arena_release(void *user, void *memory, size_t size, size_t alignment)
{
    format_arena *arena = user;
    const size_t offset = (size_t)((unsigned char *)memory - arena->memory);
    arena->invalid |=
        offset > arena->used || size > arena->used - offset || offset % alignment != 0;
    ++arena->releases;
}

static bool document_format_large(size_t paragraphs, size_t samples)
{
    static const struct
    {
        const char *before, *after, *text;
        unsigned char marks[4];
        bool on;
        size_t runs, last_length, count;
        expected_edit edits[6];
    } rows[] = {
        {"Word",
         "\\strong{Word}",
         "Word",
         {1, 1, 1, 1},
         true,
         1,
         4,
         2,
         {{0, 0, "\\strong{", 8}, {4, 0, "}", 1}}},
        {"a\\strong{b}\\emph{c}d",
         "\\strong{a}\\strong{b}\\emph{\\strong{c}}\\strong{d}",
         "abcd",
         {1, 1, 3, 1},
         true,
         4,
         1,
         6,
         {{0, 0, "\\strong{", 8},
          {1, 0, "}", 1},
          {17, 0, "\\strong{", 8},
          {18, 0, "}", 1},
          {19, 0, "\\strong{", 8},
          {20, 0, "}", 1}}},
        {"\\strong{a\\emph{b}\\strong{c}d}",
         "a\\emph{b}cd",
         "abcd",
         {0, 2, 0, 0},
         false,
         4,
         1,
         4,
         {{0, 8, NULL, 0}, {17, 8, NULL, 0}, {26, 1, NULL, 0}, {28, 1, NULL, 0}}},
        {"\\strong{a}\\strong{b}\\emph{\\strong{c}}d",
         "ab\\emph{c}d",
         "abcd",
         {0, 0, 2, 0},
         false,
         4,
         1,
         5,
         {{0, 8, NULL, 0}, {9, 9, NULL, 0}, {19, 1, NULL, 0}, {26, 8, NULL, 0}, {35, 1, NULL, 0}}},
    };

    CHECK(paragraphs >= 32 && paragraphs <= 512 && samples != 0);
    for (size_t shape = 0; shape < COUNT(rows); ++shape)
        for (size_t body = 0; body < 2; ++body)
        {
            const size_t capacity = paragraphs * 128 + 64;
            char *before = malloc(capacity);
            char *after = malloc(capacity);
            expected_edit *edits = malloc(paragraphs * rows[shape].count * sizeof(*edits));
            format_arena arena = {.capacity = 16u * 1024u * 1024u};
            arena.memory = malloc(arena.capacity);
            CHECK(before && after && edits && arena.memory);
            size_t old = 0;
            size_t next = 0;
            size_t count = 0;
            if (body)
            {
                memcpy(before, "\\document\n", 10);
                memcpy(after, "\\document\n", 10);
                old = next = 10;
            }
            const size_t start = next + (rows[shape].on ? 8 : 0);
            for (size_t p = 0; p < paragraphs; ++p)
            {
                for (size_t e = 0; e < rows[shape].count; ++e)
                {
                    edits[count] = rows[shape].edits[e];
                    edits[count++].start += old;
                }
                const size_t a = strlen(rows[shape].before);
                const size_t b = strlen(rows[shape].after);
                memcpy(before + old, rows[shape].before, a);
                old += a;
                memcpy(after + next, rows[shape].after, b);
                next += b;
                if (p + 1 != paragraphs)
                {
                    const char *separator = p % 2 ? "\n\n" : "\n\n\\blankline{}\n\n";
                    const size_t n = strlen(separator);
                    memcpy(before + old, separator, n);
                    old += n;
                    memcpy(after + next, separator, n);
                    next += n;
                }
            }
            const size_t end = next - (rows[shape].on ? 1 : 0);
            const char *tail = "\n\nTail \\strong{kept}";
            strcpy(before + old, tail);
            strcpy(after + next, tail);
            action_fixture f;
            action_fixture frozen;
            CHECK(fixture_build(&f, before, strlen(before)) &&
                  fixture_build(&frozen, before, strlen(before)));
            litryn_editor_range_action_request request = document_request(
                &f, 0, 0, paragraphs * rows[shape].runs - 1, rows[shape].last_length);
            request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG;
            request.as.wrapper.state =
                rows[shape].on ? LITRYN_AUTHORED_EDIT_WRAPPER_ON : LITRYN_AUTHORED_EDIT_WRAPPER_OFF;
            for (size_t sample = 0; sample < samples; ++sample)
            {
                arena.used = arena.calls = arena.bytes = arena.releases = 0;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                const clock_t started = clock();
                LITRYN_TEST_FORMAT_BEGIN();
                const litryn_result status = litryn_editor_range_action_plan_create(
                    (litryn_allocator){&arena, format_arena_allocate, format_arena_release},
                    &request, &plan, &disposition, &capability, &range, &work);
                LITRYN_TEST_FORMAT_END();
                const double micros = (double)(clock() - started) * 1000000.0 / CLOCKS_PER_SEC;
                CHECK(status == LITRYN_OK && plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      expect_edits(plan, edits, count));
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.start == start && post.length == end - start &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                printf("format allocation paragraphs=%zu shape=%zu body=%zu sample=%zu "
                       "caller_calls=%zu caller_bytes=%zu copies=%zu edits=%zu payload=%zu "
                       "owners=%zu projections=%zu unicode=%zu plan_us=%.1f\n",
                       paragraphs, shape, body, sample, arena.calls, arena.bytes,
                       work.authored_edit.source_bytes_copied,
                       work.authored_edit.emitted_edit_count,
                       work.authored_edit.emitted_insert_bytes,
                       work.formatting_ownership.formatting_body_owners,
                       work.formatting_ownership.formatting_paragraphs,
                       work.formatting_boundaries.bytes_decoded, micros);
                if (sample + 1 == samples)
                {
                    CHECK(immutable_transition(&f, &frozen, plan, after) &&
                          litryn_source_revision(f.source) == 2);
                    litryn_editor_selection_disposition mapped;
                    litryn_editor_selection_reason reason;
                    CHECK(litryn_editor_selection_map_range(f.view, f.authored, f.source,
                                                            strlen(after), post, &mapped, &reason,
                                                            &range, NULL) == LITRYN_OK &&
                          mapped == LITRYN_EDITOR_SELECTION_MAPPED &&
                          range.endpoints[0].source.position == start &&
                          range.endpoints[1].source.position == end);
                    size_t at = 0;
                    for (size_t r = 0; r < litryn_editor_view_run_count(f.view); ++r)
                    {
                        litryn_editor_view_run run;
                        unsigned char text[8];
                        size_t length;
                        CHECK(litryn_editor_view_run_at(f.view, r, &run) == LITRYN_OK &&
                              litryn_editor_view_copy_run_text(
                                  f.view, r, f.source, (litryn_source_id){SOURCE_ID}, 2,
                                  strlen(after), text, sizeof(text), &length, NULL) == LITRYN_OK);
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
                        for (size_t j = 0; j < length; ++j, ++at)
                        {
                            CHECK(text[j] ==
                                  (unsigned char)(at < paragraphs * 4
                                                      ? rows[shape].text[at % 4]
                                                      : "Tail kept"[at - paragraphs * 4]));
                            CHECK(mark == (at < paragraphs * 4       ? rows[shape].marks[at % 4]
                                           : at < paragraphs * 4 + 5 ? 0
                                                                     : 1));
                        }
                    }
                    CHECK(at == paragraphs * 4 + 9);
                }
                litryn_authored_text_edit_plan_destroy(plan);
                CHECK(arena.calls == arena.releases && !arena.invalid);
            }
            fixture_destroy(&f);
            fixture_destroy(&frozen);
            free(arena.memory);
            free(edits);
            free(after);
            free(before);
        }
    return true;
}

#endif
