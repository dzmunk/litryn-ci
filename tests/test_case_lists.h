#ifndef LITRYN_TEST_CASE_LISTS_H
#define LITRYN_TEST_CASE_LISTS_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "test.h"
#include "test_live_native.h"

/* A case list's cases in order. ctest runs each list in shards (--shard K/M takes every M-th
 * case from the K-th, so long neighbours spread), each shard its own process with its own fonts;
 * --list K/M names a shard's cases, and --check-shards M proves the M shards together take every
 * case exactly once. After a failure a shard's remaining cases are skipped. */
typedef enum
{
    CASES_RUN,
    CASES_LIST,
    CASES_COUNT, /* Count the selected cases in taken, running nothing. */
} case_mode;

typedef struct
{
    size_t shard; /* 1-based; 0 takes every case. */
    size_t shards;
    case_mode mode;
    size_t *taken; /* CASES_COUNT: per case, how many shards took it. */
    size_t taken_count;
    size_t count; /* Cases seen, selected or not. */
} case_selection;

/* Whether this case runs: every case is counted, whether or not it is selected. */
static inline bool case_runs(case_selection *selection, const char *name)
{
    const size_t index = selection->count++;
    if (selection->shard && index % selection->shards != selection->shard - 1)
    {
        return false;
    }
    if (selection->mode == CASES_LIST)
    {
        printf("%s\n", name);
    }
    if (selection->mode == CASES_COUNT && index < selection->taken_count)
    {
        ++selection->taken[index];
    }
    return selection->mode == CASES_RUN;
}

#define SESSION_CASE(call) \
    do \
    { \
        if (case_runs(selection, #call) && passed) \
        { \
            const clock_t started = clock(); \
            passed = (call); \
            printf("case %s %s %.1fs\n", #call, passed ? "passed" : "FAILED", \
                   (double)(clock() - started) / CLOCKS_PER_SEC); \
        } \
    } while (0)

/* Every case in exactly one of the shards: the selection ctest's shard entries run. */
static inline bool shards_partition(bool (*cases)(case_selection *), const char *list,
                                    size_t shards)
{
    case_selection all = {.mode = CASES_COUNT};
    CHECK(cases(&all) && all.count > 0);
    CHECK(shards > 0 && shards <= all.count);
    size_t *taken = calloc(all.count, sizeof(*taken));
    CHECK(taken);
    bool each_once = true;
    for (size_t k = 1; k <= shards; ++k)
    {
        case_selection one = {.shard = k,
                              .shards = shards,
                              .mode = CASES_COUNT,
                              .taken = taken,
                              .taken_count = all.count};
        each_once = each_once && cases(&one) && one.count == all.count;
    }
    for (size_t i = 0; i < all.count; ++i)
    {
        if (taken[i] != 1)
        {
            fprintf(stderr, "case %zu taken by %zu of %zu shards\n", i, taken[i], shards);
            each_once = false;
        }
    }
    free(taken);
    CHECK(each_once);
    printf("PASS %s shards: %zu cases in %zu shards, each exactly once\n", list, all.count, shards);
    return true;
}

/* The session's list, or with --publication first the publication session's (NULL where an
 * executable holds no such list): all of it, one shard (ctest runs each), a shard's names, or the
 * check that the shards take every case exactly once. */
static inline int run_case_lists(int argc, char **argv, bool (*session_list)(case_selection *),
                                 bool (*publication_list)(case_selection *),
                                 const test_allocator_state *fonts)
{
    const bool publication = argc >= 2 && !strcmp(argv[1], "--publication");
    bool (*const cases)(case_selection *) = publication ? publication_list : session_list;
    const int first = publication ? 2 : 1;
    if (!cases)
    {
        fprintf(stderr, "no %s cases here\n",
                publication ? "publication session" : "editor session");
        litryn_font_opentype_destroy(session_native.fonts);
        return 2;
    }
    if (argc == first + 2 && !strcmp(argv[first], "--check-shards"))
    {
        const bool passed =
            shards_partition(cases, publication ? "publication session" : "editor session",
                             strtoul(argv[first + 1], NULL, 10));
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    case_selection selection = {.shards = 1};
    if (argc == first + 2 && (!strcmp(argv[first], "--shard") || !strcmp(argv[first], "--list")))
    {
        char *end = NULL;
        selection.shard = strtoul(argv[first + 1], &end, 10);
        selection.shards = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
        selection.mode = !strcmp(argv[first], "--list") ? CASES_LIST : CASES_RUN;
        if (*end || !selection.shards || !selection.shard || selection.shard > selection.shards)
        {
            fprintf(stderr, "usage: %s [--publication] [--shard|--list K/M]\n", argv[0]);
            litryn_font_opentype_destroy(session_native.fonts);
            return 2;
        }
    }
    else if (argc > first)
    {
        fprintf(stderr, "unknown arguments\n");
        litryn_font_opentype_destroy(session_native.fonts);
        return 2;
    }
    const bool passed = cases(&selection);
    litryn_font_opentype_destroy(session_native.fonts);
    return !passed || fonts->live_count || fonts->metadata_error;
}

#endif
