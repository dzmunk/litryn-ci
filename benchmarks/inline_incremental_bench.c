#include "syntax_internal.h"
#include "test_syntax_check.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RETAINED_SAMPLES 9u

static bool conservative;

typedef enum edit_kind
{
    EDIT_INSERT,
    EDIT_DELETE
} edit_kind;

typedef struct fixture
{
    unsigned char *bytes;
    size_t length;
} fixture;

typedef struct allocation_work
{
    size_t calls, bytes, live, peak;
} allocation_work;

static size_t count_add(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

static void *count_allocate(void *user, size_t size, size_t alignment)
{
    allocation_work *work = user;
    void *memory = NULL;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    work->calls = count_add(work->calls, 1);
    work->bytes = count_add(work->bytes, size);
    work->live += size;
    if (work->live > work->peak)
    {
        work->peak = work->live;
    }
    return memory;
}

static void count_free(void *user, void *memory, size_t size, size_t alignment)
{
    allocation_work *work = user;
    work->live -= size;
    litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
}

typedef struct timing
{
    double source_ms, lexer_ms, parser_ms, frontend_ms, initial_ms;
    size_t allocations, requested, live_before, live_after, peak_extra;
} timing;

static void require_impl(bool condition, int line)
{
    if (!condition)
    {
        fprintf(stderr, "inline incremental benchmark failure at line %d\n", line);
        exit(EXIT_FAILURE);
    }
}

#define require(condition) require_impl((condition), __LINE__)

static void ok(litryn_result result)
{
    require(result == LITRYN_OK);
}

static struct timespec now(void)
{
    struct timespec value;
    require(timespec_get(&value, TIME_UTC) == TIME_UTC);
    return value;
}

static double elapsed(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static fixture repeated(size_t length, const unsigned char *pattern, size_t pattern_length)
{
    fixture value = {0};
    require(pattern_length != 0);
    value.bytes = malloc(length == 0 ? 1 : length);
    require(value.bytes != NULL);
    value.length = length;
    for (size_t offset = 0; offset < length;)
    {
        const size_t take = pattern_length < length - offset ? pattern_length : length - offset;
        memcpy(value.bytes + offset, pattern, take);
        offset += take;
    }
    return value;
}

static fixture wrapped(size_t length, const char *prefix, unsigned char fill, const char *suffix)
{
    const size_t before = strlen(prefix);
    const size_t after = strlen(suffix);
    require(length >= before + after);
    fixture value = {.bytes = malloc(length), .length = length};
    require(value.bytes != NULL);
    memcpy(value.bytes, prefix, before);
    memset(value.bytes + before, fill, length - before - after);
    memcpy(value.bytes + length - after, suffix, after);
    return value;
}

static void fixture_destroy(fixture *value)
{
    free(value->bytes);
    *value = (fixture){0};
}

static void verify_source(const litryn_source *source, const unsigned char *expected, size_t length)
{
    unsigned char *actual = malloc(length == 0 ? 1 : length);
    require(actual != NULL);
    ok(litryn_source_copy(source, litryn_source_revision(source), 0, length, actual));
    require(memcmp(actual, expected, length) == 0);
    free(actual);
}

static void emit(const char *suite, const char *family, const char *position_name, size_t sample,
                 size_t old_length, size_t position, size_t deleted, size_t inserted,
                 size_t old_tokens, size_t new_tokens, size_t old_nodes,
                 const litryn_token_stream *tokens, const litryn_syntax_tree *tree,
                 const litryn_syntax_evidence *evidence, timing times)
{
    const litryn_incremental_stats lex = tokens->stats;
    const litryn_incremental_stats parse = tree->stats;
    const litryn_syntax_neutral_work w = tree->neutral_work;
    printf("{\"neutral_local\":%s,\"neutral_reason\":%d,\"inserted_inspected\":%zu,"
           "\"boundary_inspected\":%zu,\"proof_records\":%zu,\"lookup_nodes\":%zu,"
           "\"initial_parse_ms\":%.6f,\"checkpoint_bytes\":%zu,\"syntax_record_bytes\":%zu,"
           "\"ledger_records_copied\":%zu,\"cleanup_nodes\":%zu,",
           w.local ? "true" : "false", (int)w.reason, w.inserted_bytes, w.boundary_bytes,
           w.proof_records, w.lookup.query_index_nodes, times.initial_ms,
           sizeof(litryn_syntax_checkpoint), sizeof(litryn_syntax_record),
           parse.secondary_publication.payload_records_copied,
           parse.primary_cleanup.index_nodes_reclaimed);
    printf("\"allocations\":%zu,\"requested_bytes\":%zu,\"live_before\":%zu,"
           "\"live_after\":%zu,\"peak_extra\":%zu,",
           times.allocations, times.requested, times.live_before, times.live_after,
           times.peak_extra);
    printf("\"suite\":\"%s\",\"family\":\"%s\",\"position\":\"%s\","
           "\"sample\":%zu,\"fixture_bytes\":%zu,\"edit_offset\":%zu,"
           "\"deleted_bytes\":%zu,\"inserted_bytes\":%zu,"
           "\"source_ms\":%.6f,\"lexer_ms\":%.6f,\"parser_ms\":%.6f,"
           "\"frontend_ms\":%.6f,\"old_tokens\":%zu,\"new_tokens\":%zu,"
           "\"old_nodes\":%zu,\"new_nodes\":%zu,\"diagnostics\":%zu,"
           "\"evidence_regions\":%zu,",
           suite, family, position_name, sample, old_length, position, deleted, inserted,
           times.source_ms, times.lexer_ms, times.parser_ms, times.frontend_ms, old_tokens,
           new_tokens, old_nodes, litryn_syntax_tree_node_count(tree),
           litryn_syntax_tree_diagnostic_count(tree), evidence->region_count);
    printf("\"lexer_bytes\":%zu,\"lexer_records\":%zu,\"lexer_reused\":%zu,"
           "\"lexer_full_fallback\":%s,\"lexer_index_visited\":%zu,"
           "\"lexer_index_created\":%zu,\"lexer_shared_subtrees\":%zu,",
           lex.bytes, lex.records, lex.reused_records, lex.full_fallback ? "true" : "false",
           lex.primary_publication.index_nodes_visited, lex.primary_publication.index_nodes_created,
           lex.primary_publication.shared_subtrees);
    printf("\"parser_bytes\":%zu,\"parser_records\":%zu,\"parser_reused\":%zu,"
           "\"parser_reused_views\":%zu,\"parser_full_fallback\":%s,"
           "\"parser_index_visited\":%zu,\"parser_index_created\":%zu,"
           "\"parser_shared_subtrees\":%zu}\n",
           parse.bytes, parse.records, parse.reused_records, parse.reused_views,
           parse.full_fallback ? "true" : "false", parse.primary_publication.index_nodes_visited,
           parse.primary_publication.index_nodes_created,
           parse.primary_publication.shared_subtrees);
}

static void run_edit(const char *suite, const char *family, const char *position_name,
                     const fixture *input, size_t position, size_t deleted,
                     const unsigned char *inserted, size_t inserted_length, size_t samples)
{
    require(position <= input->length && deleted <= input->length - position);
    require(input->length - deleted <= SIZE_MAX - inserted_length);
    const size_t new_length = input->length - deleted + inserted_length;
    unsigned char *expected = malloc(new_length == 0 ? 1 : new_length);
    require(expected != NULL);
    memcpy(expected, input->bytes, position);
    if (inserted_length != 0)
    {
        require(inserted != NULL);
        memcpy(expected + position, inserted, inserted_length);
    }
    memcpy(expected + position + inserted_length, input->bytes + position + deleted,
           input->length - position - deleted);

    for (size_t sample = 0; sample <= samples; ++sample)
    {
        allocation_work allocations = {0};
        const litryn_allocator allocator = {&allocations, count_allocate, count_free};
        litryn_source *source = NULL;
        litryn_token_stream *tokens = NULL;
        litryn_token_stream *oracle_tokens = NULL;
        litryn_syntax_tree *tree = NULL;
        litryn_syntax_tree *oracle = NULL;
        litryn_syntax_evidence *evidence = NULL;
        ok(litryn_source_create(allocator, input->bytes, input->length, &source));
        ok(litryn_token_stream_create(allocator, &tokens));
        ok(litryn_syntax_tree_create(allocator, &tree));
        ok(litryn_token_stream_lex(tokens, source, 1));
        tree->test_disable_neutral = conservative;
        const struct timespec initial_start = now();
        ok(litryn_syntax_tree_parse(tree, source, tokens, 1));
        const double initial_ms = elapsed(initial_start, now());
        const size_t old_tokens = litryn_token_stream_count(tokens);
        const size_t old_nodes = litryn_syntax_tree_node_count(tree);
        const litryn_source_edit edit = {
            .start = position,
            .delete_length = deleted,
            .insert = inserted,
            .insert_length = inserted_length,
        };
        const litryn_text_change change = {
            .old_start = position, .old_length = deleted, .new_length = inserted_length};
        const litryn_text_transition transition = {.old_revision = 1,
                                                   .new_revision = 2,
                                                   .old_length = input->length,
                                                   .new_length = new_length,
                                                   .changes = &change,
                                                   .count = 1};
        const allocation_work before = allocations;
        allocations.peak = allocations.live;
        timing times = {.initial_ms = initial_ms, .live_before = before.live};
        struct timespec total_start = now();
        struct timespec start = total_start;
        ok(litryn_source_apply(source, 1, &edit, 1));
        struct timespec finish = now();
        times.source_ms = elapsed(start, finish);
        start = now();
        ok(litryn_token_stream_update(tokens, source, &transition));
        finish = now();
        times.lexer_ms = elapsed(start, finish);
        start = now();
        ok(litryn_syntax_tree_update_evidenced(tree, source, tokens, &transition, &evidence));
        finish = now();
        times.parser_ms = elapsed(start, finish);
        times.frontend_ms = elapsed(total_start, finish);
        times.allocations = allocations.calls - before.calls;
        times.requested = allocations.bytes - before.bytes;
        times.live_after = allocations.live;
        times.peak_extra = allocations.peak - before.live;
        require(litryn_source_revision(source) == 2 && litryn_source_length(source) == new_length);
        require(evidence != NULL &&
                litryn_syntax_evidence_validate(evidence, tree, &transition) == LITRYN_OK);
        verify_source(source, expected, new_length);

        if (sample == 1)
        {
            ok(litryn_token_stream_create(litryn_allocator_system(), &oracle_tokens));
            ok(litryn_syntax_tree_create(litryn_allocator_system(), &oracle));
            ok(litryn_token_stream_lex(oracle_tokens, source, 2));
            ok(litryn_syntax_tree_parse(oracle, source, oracle_tokens, 2));
            require(test_syntax_equal(tree, oracle));
        }
        if (sample != 0)
        {
            emit(suite, family, position_name, sample, input->length, position, deleted,
                 inserted_length, old_tokens, litryn_token_stream_count(tokens), old_nodes, tokens,
                 tree, evidence, times);
        }
        litryn_syntax_tree_destroy(oracle);
        litryn_token_stream_destroy(oracle_tokens);
        litryn_syntax_evidence_destroy(evidence);
        litryn_syntax_tree_destroy(tree);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
        require(allocations.live == 0);
    }
    free(expected);
}

static size_t aligned_position(size_t length, size_t part, size_t pattern_length)
{
    size_t position = part == 0 ? 1u : part == 1 ? length / 2 : length - 1;
    if (pattern_length > 1)
    {
        position = position / pattern_length * pattern_length;
    }
    return position;
}

static void baseline(size_t samples)
{
    static const unsigned char ascii[] = "a";
    static const unsigned char mixed[] = "a\xc3\xa9\xce\xbb\xe2\x82\xac\xf0\x9f\x98\x80";
    static const char *const positions[] = {"begin", "middle", "end"};
    const size_t sizes[] = {1024u, 16u * 1024u, 128u * 1024u, 1024u * 1024u};
    for (size_t family = 0; family < 2; ++family)
    {
        const unsigned char *pattern = family == 0 ? ascii : mixed;
        const size_t width = family == 0 ? sizeof(ascii) - 1 : sizeof(mixed) - 1;
        for (size_t size = 0; size < sizeof(sizes) / sizeof(sizes[0]); ++size)
        {
            fixture input = repeated(sizes[size], pattern, width);
            /* Only complete UTF-8 units; fill the final partial unit with ASCII. */
            memset(input.bytes + input.length / width * width, 'a', input.length % width);
            for (size_t position = 0; position < 3; ++position)
            {
                run_edit("baseline", family == 0 ? "plain_ascii" : "mixed_utf8",
                         positions[position], &input,
                         aligned_position(input.length, position, width), EDIT_INSERT,
                         (const unsigned char *)"X", 1, samples);
            }
            fixture_destroy(&input);
        }
    }
}

static void stress(size_t samples)
{
    struct stress_case
    {
        const char *name, *pattern;
    };
    static const struct stress_case cases[] = {
        {"plain_words", "ordinary plain words "},
        {"literal_stars", "aa *bb* cc **dd** ee "},
        {"formatting", "aa \\emph{bb} cc \\strong{dd} ee "},
        {"escapes", "aa \\* bb \\@ cc \\\\ dd "},
        {"construct", "aa \\style{inside *x*} bb "},
        {"content", "aa {inside \\x()} bb "},
        {"soft_newline", "aa soft line\nbb soft line\n"},
        {"formatting_recovery", "aa \\emph{bb \\strong{cc aa "},
    };
    /* Rich repeated atoms create many public CST nodes; 16 KiB is sufficient to
     * expose propagation while keeping the independent full-oracle audit bounded. */
    const size_t length = 16u * 1024u;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture input =
            repeated(length, (const unsigned char *)cases[i].pattern, strlen(cases[i].pattern));
        run_edit("stress", cases[i].name, "middle", &input, length / 2, EDIT_INSERT,
                 (const unsigned char *)"X", 1, samples);
        fixture_destroy(&input);
    }
    static const unsigned char arbitrary[] = {'a', 0, 0xff, 0xc3, 'b', ' '};
    fixture input = repeated(length, arbitrary, sizeof(arbitrary));
    run_edit("stress", "nul_invalid_utf8", "middle", &input, length / 2, EDIT_INSERT,
             (const unsigned char *)"X", 1, samples);
    fixture_destroy(&input);
}

static void adversarial(size_t samples)
{
    const size_t length = 128u * 1024u;
    fixture plain = repeated(length, (const unsigned char *)"a", 1);
    run_edit("adversarial", "open_emphasis", "begin", &plain, 0, EDIT_INSERT,
             (const unsigned char *)"\\emph{", 6, samples);
    run_edit("adversarial", "open_strong", "begin", &plain, 0, EDIT_INSERT,
             (const unsigned char *)"\\strong{", 8, samples);
    fixture construct = wrapped(length, "\\style{", 'a', "}");
    run_edit("adversarial", "construct_open_delete", "begin", &construct, 6, EDIT_DELETE, NULL, 0,
             samples);
    fixture_destroy(&construct);
    fixture_destroy(&plain);
}

int main(int argc, char **argv)
{
    size_t samples = RETAINED_SAMPLES;
    if (argc > 1 && strcmp(argv[argc - 1], "--conservative") == 0)
    {
        conservative = true;
        --argc;
    }
    if (argc == 2 && strcmp(argv[1], "--deletion") == 0)
    {
        const size_t sizes[] = {16384, 131072, 1048576};
        for (size_t i = 0; i < 3; ++i)
        {
            for (size_t family = 0; family < 2; ++family)
            {
                fixture input =
                    repeated(sizes[i], (const unsigned char *)(family == 0 ? "a" : "a b "),
                             family == 0 ? 1u : 4u);
                const size_t removed[] = {1, 64, sizes[i] / 2, sizes[i] - 2};
                for (size_t j = 0; j < 4; ++j)
                {
                    run_edit("deletion", family == 0 ? "plain_ascii" : "horizontal", "interior",
                             &input, (sizes[i] - removed[j]) / 2, removed[j], NULL, 0, samples);
                }
                fixture_destroy(&input);
            }
        }
        return EXIT_SUCCESS;
    }
    if (argc == 2 && strcmp(argv[1], "--small") == 0)
    {
        const size_t sizes[] = {32, 128, 512};
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
        {
            fixture plain = repeated(sizes[i], (const unsigned char *)"a", 1);
            run_edit("small", "plain_ascii", "middle", &plain, sizes[i] / 2, EDIT_INSERT,
                     (const unsigned char *)"X", 1, 99);
            fixture_destroy(&plain);
            fixture prose = repeated(sizes[i], (const unsigned char *)"Ordinary prose. ", 16);
            run_edit("small", "ordinary_prose", "middle", &prose, sizes[i] / 2, EDIT_INSERT,
                     (const unsigned char *)"X", 1, 99);
            fixture_destroy(&prose);
        }
        return EXIT_SUCCESS;
    }
    if (argc == 2 && strcmp(argv[1], "--smoke") == 0)
    {
        fixture neutral = repeated(1024, (const unsigned char *)"a", 1);
        run_edit("smoke", "plain_ascii", "middle", &neutral, 512, EDIT_INSERT,
                 (const unsigned char *)"X", 1, 1);
        fixture_destroy(&neutral);
        static const char formatting[] = "plain \\emph{formatted} text ";
        fixture input = repeated(1024, (const unsigned char *)formatting, sizeof(formatting) - 1);
        run_edit("smoke", "plain_and_formatting", "middle", &input, input.length / 2, EDIT_INSERT,
                 (const unsigned char *)"X", 1, 1);
        fixture_destroy(&input);
        return EXIT_SUCCESS;
    }
    else if (argc != 1)
    {
        return EXIT_FAILURE;
    }
    baseline(samples);
    stress(samples);
    adversarial(samples);
    return EXIT_SUCCESS;
}
