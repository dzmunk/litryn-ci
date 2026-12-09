/* Same-revision storage benchmark. Fixture/frontend construction and exhaustive
 * audits are outside timing. This does NOT measure incremental live edits. */
#include "authored_update.h"
#include "editor_caret.h"
#include "editor_view_persistent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SAMPLES 9u

typedef struct counter
{
    size_t calls, releases, requested, live;
} counter;

static void require_impl(bool condition, int line)
{
    if (!condition)
    {
        fprintf(stderr, "view storage benchmark invariant failed at line %d\n", line);
        exit(EXIT_FAILURE);
    }
}

#define require(condition) require_impl((condition), __LINE__)
#define ok(status) require((status) == LITRYN_OK)

static void *count_allocate(void *user, size_t bytes, size_t alignment)
{
    counter *c = user;
    void *memory = NULL;
    if (bytes > SIZE_MAX - c->live || bytes > SIZE_MAX - c->requested ||
        litryn_allocate(litryn_allocator_system(), bytes, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    ++c->calls;
    c->requested += bytes;
    c->live += bytes;
    return memory;
}

static void count_free(void *user, void *memory, size_t bytes, size_t alignment)
{
    counter *c = user;
    if (memory != NULL)
    {
        require(bytes <= c->live);
        c->live -= bytes;
        ++c->releases;
        litryn_deallocate(litryn_allocator_system(), memory, bytes, alignment);
    }
}

static litryn_allocator counted(counter *c)
{
    return (litryn_allocator){.user = c, .allocate = count_allocate, .deallocate = count_free};
}

static struct timespec now(void)
{
    struct timespec stamp;
    require(timespec_get(&stamp, TIME_UTC) == TIME_UTC);
    return stamp;
}

static double milliseconds(struct timespec start)
{
    const struct timespec end = now();
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static int compare_double(const void *a, const void *b)
{
    const double left = *(const double *)a;
    const double right = *(const double *)b;
    return left < right ? -1 : left > right ? 1 : 0;
}

static double median(double *samples, size_t count)
{
    qsort(samples, count, sizeof(*samples), compare_double);
    return samples[count / 2];
}

static size_t enumerate(const litryn_editor_view *view, bool sequential)
{
    size_t sum = 0;
    if (!sequential)
    {
        for (size_t i = 0; i < litryn_editor_view_block_count(view); ++i)
        {
            litryn_editor_view_block block;
            ok(litryn_editor_view_block_at(view, i, &block));
            sum += block.first_run + block.run_count + block.whole_origin.start;
        }
        for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
        {
            litryn_editor_view_run run;
            ok(litryn_editor_view_run_at(view, i, &run));
            sum += run.block + run.fragment.origin.start + run.fragment.origin.length;
        }
    }
    else
    {
        litryn_editor_view_audit_cursor cursor;
        ok(litryn_editor_view_audit_begin(view, &cursor));
        bool available;
        size_t blocks = 0;
        size_t runs = 0;
        for (;;)
        {
            litryn_editor_view_block block;
            ok(litryn_editor_view_audit_next(&cursor, &available, &block));
            if (!available)
            {
                break;
            }
            ++blocks;
            sum += block.first_run + block.run_count + block.whole_origin.start;
        }
        ok(litryn_editor_view_audit_begin(view, &cursor));
        for (;;)
        {
            litryn_editor_view_run run;
            ok(litryn_editor_view_audit_next_run(&cursor, &available, &run));
            if (!available)
            {
                break;
            }
            ++runs;
            sum += run.block + run.fragment.origin.start + run.fragment.origin.length;
        }
        require(blocks == litryn_editor_view_block_count(view) &&
                runs == litryn_editor_view_run_count(view));
    }
    return sum;
}

static double relocate(litryn_allocator allocator, const litryn_editor_view *view,
                       const litryn_editor_view_request *r, size_t paragraphs,
                       litryn_editor_caret_location_measurement *out_work)
{
    litryn_editor_view_run run;
    ok(litryn_editor_view_run_at(view, paragraphs / 2, &run));
    const litryn_authored_edit_caret caret = {.source_id = r->source_id,
                                              .revision = r->expected_revision,
                                              .position = run.fragment.origin.start + 3,
                                              .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    litryn_editor_caret_location_disposition disposition;
    litryn_editor_caret_location_reason reason;
    litryn_editor_visual_target target;
    const struct timespec start = now();
    ok(litryn_editor_caret_locate_source(allocator, view, r->source, r->source_id,
                                         r->expected_revision, r->expected_length, caret,
                                         &disposition, &reason, &target, out_work));
    const double time = milliseconds(start);
    require(disposition == LITRYN_EDITOR_CARET_LOCATION_FOUND &&
            reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NONE &&
            target.kind == LITRYN_EDITOR_VISUAL_RUN && target.index == paragraphs / 2 &&
            target.display_byte_offset == 3);
    require(out_work->caret_maps_built == 0 && out_work->query.queries == 1);
    return time;
}

static void series(size_t paragraphs, size_t samples)
{
    const char paragraph[] = "Ordinary paragraph with source linked text for local edits.";
    const size_t width = sizeof(paragraph) - 1;
    require(paragraphs != 0 && paragraphs <= SIZE_MAX / (width + 2));
    const size_t length = paragraphs * (width + 2) - 2;
    unsigned char *bytes = NULL;
    const litryn_allocator a = litryn_allocator_system();
    ok(litryn_allocate(a, length, 1, (void **)&bytes));
    for (size_t i = 0; i < paragraphs; ++i)
    {
        memcpy(bytes + i * (width + 2), paragraph, width);
        if (i + 1 < paragraphs)
        {
            memcpy(bytes + i * (width + 2) + width, "\n\n", 2);
        }
    }
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    ok(litryn_source_create(a, bytes, length, &source));
    ok(litryn_token_stream_create(a, &tokens));
    ok(litryn_syntax_tree_create(a, &syntax));
    ok(litryn_token_stream_lex(tokens, source, 1));
    ok(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    ok(litryn_authored_update_initialize(a, source, syntax, (litryn_source_id){11111}, &authored,
                                         &sidecar, NULL));
    const litryn_editor_view_request r = {.source = source,
                                          .syntax = syntax,
                                          .result = authored,
                                          .source_id = {11111},
                                          .expected_revision = 1,
                                          .expected_length = length};
    double build[SAMPLES];
    double prep[SAMPLES];
    double flat_queries[SAMPLES];
    double tree_queries[SAMPLES];
    double audit[SAMPLES];
    double flat_reverse[SAMPLES];
    double tree_reverse[SAMPLES];
    counter full_count = {0};
    counter persistent_count = {0};
    litryn_editor_view_preparation_measurement measured = {0};
    litryn_editor_caret_location_measurement flat_work = {0};
    litryn_editor_caret_location_measurement tree_work = {0};
    litryn_editor_view_query_work point_work = {0};
    size_t flat_live = 0;
    /* One fresh full/preparation warmup precedes the recorded samples. */
    for (size_t sample = 0; sample <= samples; ++sample)
    {
        counter fc = {0};
        counter pc = {0};
        litryn_editor_view *full = NULL;
        litryn_editor_view *persistent = NULL;
        struct timespec start = now();
        ok(litryn_editor_view_create(counted(&fc), &r, &full));
        const double full_ms = milliseconds(start);
        start = now();
        litryn_editor_view_preparation_measurement m;
        ok(litryn_editor_view_prepare_persistent(counted(&pc), full, &r, &persistent, &m));
        const double prep_ms = milliseconds(start);
        require(m.disposition == LITRYN_EDITOR_VIEW_PREPARED && m.owners_enumerated == paragraphs &&
                m.blocks_consumed == paragraphs && m.runs_consumed == paragraphs);
        require(litryn_editor_view_measure(persistent).profile_projections_attempted == 0);
        require(m.allocation_calls == pc.calls && m.allocated_bytes == pc.requested &&
                m.live_bytes == pc.live);
        ok(litryn_editor_view_persistent_check(persistent));
        ok(litryn_editor_view_point_work(persistent, paragraphs / 2, true, &point_work));
        require(point_work.directory_nodes <= m.directory_height && point_work.page_owners <= 7);
        start = now();
        const size_t fs = enumerate(full, false);
        const double fq_ms = milliseconds(start);
        start = now();
        const size_t ps = enumerate(persistent, false);
        const double pq_ms = milliseconds(start);
        start = now();
        const size_t as = enumerate(persistent, true);
        const double audit_ms = milliseconds(start);
        require(fs == ps && ps == as);
        const double fr_ms = relocate(counted(&fc), full, &r, paragraphs, &flat_work);
        const double pr_ms = relocate(counted(&pc), persistent, &r, paragraphs, &tree_work);
        /* Independent exact text/source audit, outside the measured work. */
        for (size_t i = 0; i < paragraphs; ++i)
        {
            unsigned char copied[sizeof(paragraph)];
            size_t copied_length;
            ok(litryn_editor_view_copy_run_text(persistent, i, source, r.source_id, 1, length,
                                                copied, sizeof(copied), &copied_length, NULL));
            require(copied_length == width && memcmp(copied, paragraph, width) == 0);
        }
        require(litryn_source_revision(source) == 1 && litryn_source_length(source) == length);
        flat_live = fc.live;
        if (sample != 0)
        {
            const size_t index = sample - 1;
            build[index] = full_ms;
            prep[index] = prep_ms;
            flat_queries[index] = fq_ms;
            tree_queries[index] = pq_ms;
            audit[index] = audit_ms;
            flat_reverse[index] = fr_ms;
            tree_reverse[index] = pr_ms;
            full_count = fc;
            persistent_count = pc;
            measured = m;
        }
        litryn_editor_view_destroy(full);
        litryn_editor_view_destroy(persistent);
        require(fc.live == 0 && fc.calls == fc.releases && pc.live == 0 && pc.calls == pc.releases);
    }
    const double build_median = median(build, samples);
    const double prepare_median = median(prep, samples);
    const double flat_query_median = median(flat_queries, samples);
    const double tree_query_median = median(tree_queries, samples);
    const double audit_median = median(audit, samples);
    const double flat_reverse_median = median(flat_reverse, samples);
    const double tree_reverse_median = median(tree_reverse, samples);
    printf(
        "{\"case\":\"view_storage\",\"paragraphs\":%zu,\"source_bytes\":%zu,\"samples\":%zu,"
        "\"full_ms\":%.6f,\"full_p90_ms\":%.6f,\"prepare_ms\":%.6f,\"prepare_p90_ms\":%.6f,"
        "\"flat_enumeration_ms\":%.6f,\"persistent_enumeration_ms\":%.6f,\"persistent_audit_ms\":%."
        "6f,"
        "\"flat_reverse_ms\":%.6f,\"persistent_reverse_ms\":%.6f,\"flat_live_bytes\":%zu,"
        "\"prepared_live_bytes\":%zu,\"payload_bytes\":%zu,\"prefix_bytes\":%zu,\"directory_"
        "bytes\":%zu,"
        "\"prepare_allocations\":%zu,\"prepare_requested_bytes\":%zu,\"pages\":%zu,\"leaves\":%zu,"
        "\"branches\":%zu,\"height\":%zu,\"locators\":%zu,\"origins\":%zu,\"profiles\":0,"
        "\"point_nodes\":%zu,\"point_owner_probes\":%zu,\"reverse_nodes\":%zu,\"reverse_owner_"
        "probes\":%zu,"
        "\"reverse_candidate_blocks\":%zu,\"reverse_queries\":%zu,\"full_calls_with_reverse\":%zu,"
        "\"prepared_calls_with_reverse\":%zu}\n",
        paragraphs, length, samples, build_median, build[samples - 1], prepare_median,
        prep[samples - 1], flat_query_median, tree_query_median, audit_median, flat_reverse_median,
        tree_reverse_median, flat_live, measured.live_bytes, measured.payload_bytes,
        measured.prefix_bytes, measured.directory_bytes, measured.allocation_calls,
        measured.allocated_bytes, measured.payload_pages, measured.directory_leaves,
        measured.directory_branches, measured.directory_height, measured.locator_translations,
        measured.origins_relativized, point_work.directory_nodes, point_work.page_owners,
        tree_work.directory_nodes_probed, tree_work.page_owners_probed,
        tree_work.block_records_probed, tree_work.query.queries, full_count.calls,
        persistent_count.calls);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_deallocate(a, bytes, length, 1);
}

int main(int argc, char **argv)
{
    const bool smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    require(argc == 1 || smoke);
    const size_t sizes[] = {10, 100, 1000, 10000};
    for (size_t i = 0; i < (smoke ? 2u : 4u); ++i)
    {
        series(sizes[i], smoke ? 2 : SAMPLES);
    }
    return EXIT_SUCCESS;
}
