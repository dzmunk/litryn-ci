#ifndef LITRYN_TEST_DOCUMENT_FORMAT_LARGE_H
#define LITRYN_TEST_DOCUMENT_FORMAT_LARGE_H

/* Strong set and cleared over a range of many paragraphs by the format planner the session calls
 * (litryn_authored_content_format_range_create, litryn_authored_format_range_plan), every
 * allocation from a caller arena. tests/format_allocation.py brackets exactly the planning with a
 * libc observer: the planner, its edit sorter included, takes nothing from malloc. */
#ifndef LITRYN_TEST_FORMAT_BEGIN
#define LITRYN_TEST_FORMAT_BEGIN() ((void)0)
#define LITRYN_TEST_FORMAT_END() ((void)0)
#endif
#include "authored_plan.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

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

/* `paragraphs` copies of each shape's paragraph in one body, separated by blank lines and every
 * other one by a `\blankline{}` paragraph, then `Tail \strong{kept}` outside the range: Strong set
 * over plain and mixed text, cleared over nested wrappers. `samples` plannings each; the last
 * one's plan gives exactly the shape's bytes in every paragraph and selects the formatted text. */
static bool document_format_large(size_t paragraphs, size_t samples)
{
    static const struct
    {
        const char *before, *after;
        bool on;
        size_t count, lead; /* lead: the bytes before the first letter */
    } rows[] = {
        {"Word", "\\strong{Word}", true, 2, 0},
        {"a\\strong{b}\\emph{c}d", "\\strong{a}\\strong{b}\\emph{\\strong{c}}\\strong{d}", true, 6,
         0},
        {"\\strong{a\\emph{b}\\strong{c}d}", "a\\emph{b}cd", false, 4, 8},
        {"\\strong{a}\\strong{b}\\emph{\\strong{c}}d", "ab\\emph{c}d", false, 5, 8},
    };

    static const char prefix[] = "\\identity{";
    CHECK(paragraphs >= 32 && paragraphs <= 512 && samples != 0);
    for (size_t shape = 0; shape < sizeof(rows) / sizeof(*rows); ++shape)
    {
        const size_t capacity = paragraphs * 128 + 64;
        char *before = malloc(capacity);
        char *after = malloc(capacity);
        format_arena arena = {.capacity = 16u * 1024u * 1024u};
        arena.memory = malloc(arena.capacity);
        CHECK(before && after && arena.memory);
        size_t old = sizeof(prefix) - 1, next = old;
        memcpy(before, prefix, old);
        memcpy(after, prefix, next);
        const size_t start = next + (rows[shape].on ? 8 : 0);
        size_t last = 0; /* The last paragraph's last letter: each shape ends in one. */
        for (size_t p = 0; p < paragraphs; ++p)
        {
            const size_t a = strlen(rows[shape].before), b = strlen(rows[shape].after);
            memcpy(before + old, rows[shape].before, a);
            old += a;
            for (last = old - 1; before[last] == '}'; --last)
                ;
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
        static const char tail[] = "\n\nTail \\strong{kept}}";
        memcpy(before + old, tail, sizeof(tail));
        memcpy(after + next, tail, sizeof(tail));
        fixture f = {0};
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle first, final;
        CHECK(bind_body(&f, before, 0, &bound, &body, &first));
        CHECK(text_at(f.authored, body.reference.content, sizeof(prefix) - 1 + rows[shape].lead,
                      &first) &&
              text_at(f.authored, body.reference.content, last + 1, &final));
        const litryn_authored_text_edit_request request = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = source_id,
            .expected_revision = litryn_source_revision(f.source),
            .expected_length = strlen(before),
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = first,
            .selection = {.start = sizeof(prefix) - 1 + rows[shape].lead,
                          .length = last + 1 - (sizeof(prefix) - 1 + rows[shape].lead),
                          .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        const litryn_allocator caller = {&arena, format_arena_allocate, format_arena_release};
        for (size_t sample = 0; sample < samples; ++sample)
        {
            arena.used = arena.calls = arena.bytes = arena.releases = 0;
            litryn_authored_format_range *range = NULL;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work = {0}, planning = {0};
            const clock_t started = clock();
            LITRYN_TEST_FORMAT_BEGIN();
            litryn_result status = litryn_authored_content_format_range_create(
                caller, &request, final,
                (litryn_authored_content_scope){
                    .content = body.reference.content, .records = 1u << 24, .bytes = 1u << 28},
                &range, &capability, &work);
            if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
                status = litryn_authored_format_range_plan(
                    caller, range, LITRYN_AUTHORED_WRAPPER_STRONG,
                    rows[shape].on ? LITRYN_AUTHORED_EDIT_WRAPPER_ON
                                   : LITRYN_AUTHORED_EDIT_WRAPPER_OFF,
                    &plan, &disposition, &capability, &planning);
            LITRYN_TEST_FORMAT_END();
            const double micros = (double)(clock() - started) * 1000000.0 / CLOCKS_PER_SEC;
            CHECK(status == LITRYN_OK && plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  litryn_authored_text_edit_plan_edit_count(plan) ==
                      paragraphs * rows[shape].count);
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.start == start && post.length == end - start &&
                  post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                  post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            printf("format allocation paragraphs=%zu shape=%zu sample=%zu caller_calls=%zu "
                   "caller_bytes=%zu copies=%zu edits=%zu payload=%zu plan_us=%.1f\n",
                   paragraphs, shape, sample, arena.calls, arena.bytes,
                   planning.source_bytes_copied, planning.emitted_edit_count,
                   planning.emitted_insert_bytes, micros);
            if (sample + 1 == samples)
            {
                bool changed = false;
                const size_t length = strlen(after);
                char *got = malloc(length + 1);
                CHECK(got &&
                      litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed && litryn_source_length(f.source) == length &&
                      litryn_source_copy(f.source, litryn_source_revision(f.source), 0, length,
                                         got) == LITRYN_OK &&
                      !memcmp(got, after, length));
                free(got);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            litryn_authored_format_range_destroy(range);
            CHECK(arena.calls == arena.releases && !arena.invalid);
        }
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
        free(arena.memory);
        free(after);
        free(before);
    }
    return true;
}

#endif
