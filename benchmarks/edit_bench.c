#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "litryn/version.h"
#include "source_internal.h"
#include "syntax_internal.h"
#include "token_store.h"

typedef struct allocation_stats
{
    litryn_allocator backing;
    size_t allocations;
    size_t deallocations;
    size_t allocated_bytes;
    size_t live_bytes;
    size_t peak_live_bytes;
} allocation_stats;

typedef enum workload_kind
{
    WORKLOAD_TYPING,
    WORKLOAD_TYPE_BACKSPACE,
    WORKLOAD_TWO_CURSOR,
    WORKLOAD_LOCAL_WINDOW,
    WORKLOAD_RANDOM,
    WORKLOAD_FORMATTING,
    WORKLOAD_PASTE_DELETE,
    WORKLOAD_MULTI_EDIT
} workload_kind;

typedef enum compaction_kind
{
    COMPACT_DEAD_ADD,
    COMPACT_FRAGMENTED_LIVE,
    COMPACT_DELETED_BASE
} compaction_kind;

typedef struct samples
{
    size_t *inspected;
    size_t *pieces;
    size_t *written;
    size_t count;
} samples;

static double elapsed(clock_t start, clock_t finish);

static void add_saturating(size_t *value, size_t amount)
{
    *value = amount > SIZE_MAX - *value ? SIZE_MAX : *value + amount;
}

static void *count_allocate(void *user, size_t size, size_t alignment)
{
    allocation_stats *stats = user;
    void *memory = stats->backing.allocate(stats->backing.user, size, alignment);
    if (memory != NULL)
    {
        add_saturating(&stats->allocations, 1);
        add_saturating(&stats->allocated_bytes, size);
        add_saturating(&stats->live_bytes, size);
        if (stats->live_bytes > stats->peak_live_bytes)
        {
            stats->peak_live_bytes = stats->live_bytes;
        }
    }
    return memory;
}

static void count_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    allocation_stats *stats = user;
    if (memory != NULL)
    {
        ++stats->deallocations;
        stats->live_bytes -= size;
    }
    stats->backing.deallocate(stats->backing.user, memory, size, alignment);
}

static litryn_allocator counting_allocator(allocation_stats *stats)
{
    stats->backing = litryn_allocator_system();
    return (litryn_allocator){stats, count_allocate, count_deallocate};
}

static litryn_u32 random_next(litryn_u32 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static bool succeeded(litryn_result result)
{
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Benchmark failed: %s\n", litryn_result_string(result));
        return false;
    }
    return true;
}

static bool allocate_memory(size_t length, size_t alignment, void **out)
{
    if (!succeeded(litryn_allocate(litryn_allocator_system(), length, alignment, out)))
    {
        return false;
    }
    return true;
}

static bool allocate_bytes(size_t length, unsigned char **out)
{
    void *memory = NULL;
    if (!allocate_memory(length, 1, &memory))
    {
        return false;
    }
    *out = memory;
    return true;
}

static bool make_document(size_t requested, unsigned char **out, size_t *out_length)
{
    static const unsigned char pattern[] =
        "= Section\n\n"
        "A realistic paragraph has words, punctuation, \\ref(item), and "
        "\\strong{formatting}.\n"
        "It continues on a second physical line for incremental parsing.\n\n";
    const size_t pattern_length = sizeof(pattern) - 1u;
    const size_t length = requested / pattern_length * pattern_length;
    unsigned char *bytes;
    if (length == 0 || !allocate_bytes(length, &bytes))
    {
        return false;
    }
    for (size_t offset = 0; offset < length; offset += pattern_length)
    {
        memcpy(bytes + offset, pattern, pattern_length);
    }
    *out = bytes;
    *out_length = length;
    return true;
}

static int compare_size(const void *left, const void *right)
{
    const size_t a = *(const size_t *)left;
    const size_t b = *(const size_t *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

static size_t percentile(size_t *values, size_t count, size_t percent)
{
    size_t index;
    qsort(values, count, sizeof(*values), compare_size);
    index = (count * percent + 99u) / 100u;
    if (index == 0)
    {
        return values[0];
    }
    if (index > count)
    {
        index = count;
    }
    return values[index - 1u];
}

static void record_sample(const litryn_source *source, samples *values, size_t index)
{
    values->inspected[index] = source->metrics.last_edit_node_visits;
    values->pieces[index] = source->metrics.last_edit_piece_inspections;
    values->written[index] =
        source->metrics.last_leaves_cloned + source->metrics.last_internal_nodes_cloned;
}

static bool apply_one(litryn_source *source, size_t start, size_t deleted, const void *insert,
                      size_t inserted, samples *values, size_t index)
{
    const litryn_source_edit edit = {start, deleted, insert, inserted};
    if (!succeeded(litryn_source_apply(source, litryn_source_revision(source), &edit, 1)))
    {
        return false;
    }
    record_sample(source, values, index);
    return true;
}

static bool run_workload(const char *name, workload_kind kind, size_t requested, size_t operations)
{
    unsigned char *base = NULL;
    size_t base_length = 0;
    litryn_source *source = NULL;
    allocation_stats allocations = {0};
    litryn_allocator allocator = counting_allocator(&allocations);
    samples values = {0};
    litryn_u32 random = UINT32_C(0x7c31f249);
    size_t left;
    size_t right;
    size_t cursor;
    size_t actual_operations = operations;
    size_t allocation_start;
    unsigned char *paste = NULL;
    const size_t paste_length = 64u * 1024u;
    clock_t begin;
    clock_t end;
    bool success = false;
    void *sample_memory = NULL;
    if (!make_document(requested, &base, &base_length))
    {
        return false;
    }
    if (!succeeded(litryn_source_create(allocator, base, base_length, &source)))
    {
        goto done;
    }
    if (!allocate_memory(operations * sizeof(size_t), _Alignof(size_t), &sample_memory))
    {
        goto done;
    }
    values.inspected = sample_memory;
    sample_memory = NULL;
    if (!allocate_memory(operations * sizeof(size_t), _Alignof(size_t), &sample_memory))
    {
        goto done;
    }
    values.pieces = sample_memory;
    sample_memory = NULL;
    if (!allocate_memory(operations * sizeof(size_t), _Alignof(size_t), &sample_memory))
    {
        goto done;
    }
    values.written = sample_memory;
    if (kind == WORKLOAD_PASTE_DELETE)
    {
        if (!allocate_bytes(paste_length, &paste))
        {
            goto done;
        }
        memset(paste, 'P', paste_length);
    }
    values.count = operations;
    left = litryn_source_length(source) / 4u;
    right = litryn_source_length(source) * 3u / 4u;
    cursor = litryn_source_length(source) / 2u;
    litryn_source_metrics_reset(source);
    allocation_start = allocations.allocations;
    begin = clock();
    for (size_t i = 0; i < operations; ++i)
    {
        unsigned char byte = (unsigned char)('a' + i % 26u);
        const size_t length = litryn_source_length(source);
        if (kind == WORKLOAD_TYPING)
        {
            if (!apply_one(source, cursor, 0, &byte, 1, &values, i))
            {
                goto done;
            }
            ++cursor;
        }
        else if (kind == WORKLOAD_TYPE_BACKSPACE)
        {
            if ((i & 1u) == 0u)
            {
                if (!apply_one(source, cursor, 0, &byte, 1, &values, i))
                {
                    goto done;
                }
                ++cursor;
            }
            else
            {
                if (!apply_one(source, cursor - 1u, 1, NULL, 0, &values, i))
                {
                    goto done;
                }
                --cursor;
            }
        }
        else if (kind == WORKLOAD_TWO_CURSOR)
        {
            size_t at;
            if ((i & 1u) == 0u)
            {
                at = left++;
                ++right;
            }
            else
            {
                at = right++;
            }
            if (!apply_one(source, at, 0, &byte, 1, &values, i))
            {
                goto done;
            }
        }
        else if (kind == WORKLOAD_LOCAL_WINDOW)
        {
            const size_t radius = 128u;
            const size_t low = cursor > radius ? cursor - radius : 0;
            const size_t high = cursor + radius < length ? cursor + radius : length;
            const size_t at = low + (size_t)random_next(&random) % (high - low + 1u);
            if ((random_next(&random) & 3u) == 0u && at < length)
            {
                if (!apply_one(source, at, 1, NULL, 0, &values, i))
                {
                    goto done;
                }
                cursor = at;
            }
            else
            {
                if (!apply_one(source, at, 0, &byte, 1, &values, i))
                {
                    goto done;
                }
                cursor = at + 1u;
            }
        }
        else if (kind == WORKLOAD_RANDOM)
        {
            const size_t at = (size_t)random_next(&random) % (length + 1u);
            if ((random_next(&random) & 1u) != 0u && at < length)
            {
                if (!apply_one(source, at, 1, NULL, 0, &values, i))
                {
                    goto done;
                }
            }
            else
            {
                if (!apply_one(source, at, 0, &byte, 1, &values, i))
                {
                    goto done;
                }
            }
        }
        else if (kind == WORKLOAD_FORMATTING)
        {
            const size_t start = length / 3u;
            const size_t finish = length * 2u / 3u;
            const litryn_source_edit edits[] = {{start, 0, "\\strong{", 8}, {finish, 0, "}", 1}};
            if (!succeeded(litryn_source_apply(source, litryn_source_revision(source), edits, 2)))
            {
                goto done;
            }
            record_sample(source, &values, i);
        }
        else if (kind == WORKLOAD_MULTI_EDIT)
        {
            litryn_source_edit edits[4];
            unsigned char inserted[4];
            for (size_t j = 0; j < 4u; ++j)
            {
                inserted[j] = (unsigned char)('0' + j);
                edits[j] = (litryn_source_edit){(j + 1u) * length / 5u, 0, &inserted[j], 1};
            }
            if (!succeeded(litryn_source_apply(source, litryn_source_revision(source), edits, 4)))
            {
                goto done;
            }
            record_sample(source, &values, i);
        }
        else
        {
            if (!apply_one(source, cursor, 0, paste, paste_length, &values, i))
            {
                goto done;
            }
            ++i;
            if (i == operations)
            {
                actual_operations = i;
                break;
            }
            if (!apply_one(source, cursor, paste_length, NULL, 0, &values, i))
            {
                goto done;
            }
        }
    }
    end = clock();
    {
        const litryn_source_measurement measurement = litryn_source_measure(source);
        double inspected = 0.0;
        double pieces = 0.0;
        double written = 0.0;
        const size_t p95 = percentile(values.inspected, actual_operations, 95u);
        const size_t p99 = percentile(values.inspected, actual_operations, 99u);
        const size_t pieces95 = percentile(values.pieces, actual_operations, 95u);
        const size_t pieces99 = percentile(values.pieces, actual_operations, 99u);
        const size_t moved95 = percentile(values.written, actual_operations, 95u);
        const size_t moved99 = percentile(values.written, actual_operations, 99u);
        for (size_t i = 0; i < actual_operations; ++i)
        {
            inspected += (double)values.inspected[i];
            pieces += (double)values.pieces[i];
            written += (double)values.written[i];
        }
        printf("WORKLOAD %-18s base=%zu edits=%zu final=%zu pieces=%zu peak=%zu "
               "nodes_avg=%.2f p95=%zu p99=%zu clones_avg=%.2f p95=%zu p99=%zu "
               "pieces_avg=%.2f p95=%zu p99=%zu "
               "height=%zu nodes=%zu/%zu slots=%zu/%zu metadata=%zu dense=%zu "
               "splits=%zu merges=%zu redistributions=%zu slabs=%zu "
               "add=%zu live=%zu dead=%zu source_allocs=%zu cpu=%.6f\n",
               name, base_length, actual_operations, litryn_source_length(source),
               measurement.piece_count, measurement.activity.peak_piece_count,
               inspected / (double)actual_operations, p95, p99, written / (double)actual_operations,
               moved95, moved99, pieces / (double)actual_operations, pieces95, pieces99,
               measurement.tree_height, measurement.internal_nodes, measurement.leaf_nodes,
               measurement.live_node_slots, measurement.slab_capacity,
               measurement.tree_metadata_bytes, measurement.dense_piece_bytes,
               measurement.activity.node_splits, measurement.activity.node_merges,
               measurement.activity.redistributions, measurement.activity.slabs_allocated,
               measurement.add_bytes, measurement.add_live_bytes, measurement.add_dead_bytes,
               allocations.allocations - allocation_start,
               begin == (clock_t)-1 || end == (clock_t)-1 || end < begin
                   ? -1.0
                   : ((double)end - (double)begin) / (double)CLOCKS_PER_SEC);
    }
    success = true;

done:
    litryn_deallocate(litryn_allocator_system(), paste, paste_length, 1);
    litryn_deallocate(litryn_allocator_system(), values.written, operations * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(litryn_allocator_system(), values.pieces, operations * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(litryn_allocator_system(), values.inspected, operations * sizeof(size_t),
                      _Alignof(size_t));
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), base, base_length, 1);
    if (allocations.live_bytes != 0 || allocations.allocations != allocations.deallocations)
    {
        fprintf(stderr, "Source allocation imbalance in %s\n", name);
        success = false;
    }
    return success;
}

static bool fragment_source_with_allocator(litryn_source **out_source, const unsigned char *bytes,
                                           size_t length, size_t stride, litryn_allocator allocator)
{
    unsigned char *mutated = NULL;
    litryn_source_edit *edits = NULL;
    void *memory = NULL;
    const size_t count = length / stride;
    litryn_source *source = NULL;
    bool success = false;
    if (!allocate_bytes(length, &mutated))
    {
        return false;
    }
    memcpy(mutated, bytes, length);
    if (!succeeded(litryn_allocate(litryn_allocator_system(), count * sizeof(*edits),
                                   _Alignof(litryn_source_edit), &memory)))
    {
        goto done;
    }
    edits = memory;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t at = i * stride + stride / 2u;
        mutated[at] ^= 0x80u;
        edits[i] = (litryn_source_edit){at, 1, bytes + at, 1};
    }
    if (!succeeded(litryn_source_create(allocator, mutated, length, &source)))
    {
        goto done;
    }
    if (!succeeded(litryn_source_apply(source, 1, edits, count)))
    {
        goto done;
    }
    *out_source = source;
    source = NULL;
    success = true;
done:
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), edits, count * sizeof(*edits),
                      _Alignof(litryn_source_edit));
    litryn_deallocate(litryn_allocator_system(), mutated, length, 1);
    return success;
}

static bool fragment_source(litryn_source **out_source, const unsigned char *bytes, size_t length,
                            size_t stride)
{
    return fragment_source_with_allocator(out_source, bytes, length, stride,
                                          litryn_allocator_system());
}

static bool run_compaction_case(const char *name, compaction_kind kind, size_t requested)
{
    const size_t paste_length = 64u * 1024u;
    unsigned char *bytes = NULL;
    unsigned char *paste = NULL;
    size_t length = 0;
    litryn_source *source = NULL;
    allocation_stats allocations = {0};
    const litryn_allocator allocator = counting_allocator(&allocations);
    litryn_source_measurement before;
    litryn_source_measurement after;
    size_t live_before;
    clock_t begin;
    clock_t end;
    bool success = false;
    if (!make_document(requested, &bytes, &length))
    {
        return false;
    }
    if (kind == COMPACT_FRAGMENTED_LIVE)
    {
        if (!fragment_source_with_allocator(&source, bytes, length, 128u, allocator))
        {
            goto done;
        }
    }
    else
    {
        if (!succeeded(litryn_source_create(allocator, bytes, length, &source)))
        {
            goto done;
        }
    }
    if (kind == COMPACT_DEAD_ADD)
    {
        if (!allocate_bytes(paste_length, &paste))
        {
            goto done;
        }
        memset(paste, 'P', paste_length);
        for (size_t i = 0; i < 64u; ++i)
        {
            const size_t at = litryn_source_length(source) / 2u;
            const litryn_source_edit insert = {at, 0, paste, paste_length};
            const litryn_source_edit remove = {at, paste_length, NULL, 0};
            if (!succeeded(
                    litryn_source_apply(source, litryn_source_revision(source), &insert, 1)) ||
                !succeeded(litryn_source_apply(source, litryn_source_revision(source), &remove, 1)))
            {
                goto done;
            }
        }
    }
    else if (kind == COMPACT_DELETED_BASE)
    {
        const size_t deleted = length - length / 10u;
        const litryn_source_edit remove = {0, deleted, NULL, 0};
        if (!succeeded(litryn_source_apply(source, litryn_source_revision(source), &remove, 1)))
        {
            goto done;
        }
    }
    before = litryn_source_measure(source);
    live_before = allocations.live_bytes;
    allocations.peak_live_bytes = live_before;
    begin = clock();
    if (!succeeded(litryn_source_compact(source, litryn_source_revision(source))))
    {
        goto done;
    }
    end = clock();
    after = litryn_source_measure(source);
    printf("COMPACT %-16s logical=%zu "
           "before(base=%zu add=%zu/%zu live_add=%zu dead_add=%zu "
           "pieces=%zu height=%zu slots=%zu/%zu metadata=%zu) "
           "after(base=%zu add=%zu/%zu live_add=%zu dead_add=%zu "
           "pieces=%zu height=%zu slots=%zu/%zu metadata=%zu) "
           "peak_extra=%zu cpu=%.6f\n",
           name, after.base_bytes, before.base_bytes, before.add_bytes, before.add_capacity,
           before.add_live_bytes, before.add_dead_bytes, before.piece_count, before.tree_height,
           before.live_node_slots, before.slab_capacity, before.tree_metadata_bytes,
           after.base_bytes, after.add_bytes, after.add_capacity, after.add_live_bytes,
           after.add_dead_bytes, after.piece_count, after.tree_height, after.live_node_slots,
           after.slab_capacity, after.tree_metadata_bytes,
           allocations.peak_live_bytes - live_before, elapsed(begin, end));
    success = true;
done:
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), paste, paste_length, 1);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    if (allocations.live_bytes != 0 || allocations.allocations != allocations.deallocations)
    {
        fprintf(stderr, "Source allocation imbalance in compaction %s\n", name);
        success = false;
    }
    return success;
}

static void reset_read_metrics(litryn_source *source)
{
    source->metrics.read_node_visits = 0;
    source->metrics.read_leaf_visits = 0;
    source->metrics.visited_spans = 0;
}

static double elapsed(clock_t start, clock_t finish)
{
    if (start == (clock_t)-1 || finish == (clock_t)-1 || finish < start)
    {
        return -1.0;
    }
    return ((double)finish - (double)start) / (double)CLOCKS_PER_SEC;
}

static bool run_frontend_case(const char *name, size_t requested, size_t stride)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_source_measurement source_edit;
    litryn_source_measurement lexer_read;
    litryn_source_measurement parser_read;
    litryn_text_change change;
    litryn_text_transition transition;
    litryn_source_edit edit;
    unsigned char replacement = 'Z';
    clock_t source_start;
    clock_t source_end;
    clock_t lexer_start;
    clock_t lexer_end;
    clock_t parser_start;
    clock_t parser_end;
    bool success = false;
    if (!make_document(requested, &bytes, &length))
    {
        return false;
    }
    if (!fragment_source(&source, bytes, length, stride))
    {
        goto done;
    }
    if (!succeeded(litryn_token_stream_create(litryn_allocator_system(), &tokens)) ||
        !succeeded(litryn_syntax_tree_create(litryn_allocator_system(), &tree)) ||
        !succeeded(litryn_token_stream_lex(tokens, source, litryn_source_revision(source))) ||
        !succeeded(litryn_syntax_tree_parse(tree, source, tokens, litryn_source_revision(source))))
    {
        goto done;
    }
    edit = (litryn_source_edit){length / 2u, 1, &replacement, 1};
    change = (litryn_text_change){edit.start, edit.delete_length, edit.insert_length};
    transition = (litryn_text_transition){litryn_source_revision(source),
                                          litryn_source_revision(source) + 1u,
                                          length,
                                          length,
                                          &change,
                                          1};
    litryn_source_metrics_reset(source);
    source_start = clock();
    if (!succeeded(litryn_source_apply(source, transition.old_revision, &edit, 1)))
    {
        goto done;
    }
    source_end = clock();
    source_edit = litryn_source_measure(source);
    reset_read_metrics(source);
    lexer_start = clock();
    if (!succeeded(litryn_token_stream_update(tokens, source, &transition)))
    {
        goto done;
    }
    lexer_end = clock();
    lexer_read = litryn_source_measure(source);
    reset_read_metrics(source);
    parser_start = clock();
    if (!succeeded(litryn_syntax_tree_update(tree, source, tokens, &transition)))
    {
        goto done;
    }
    parser_end = clock();
    parser_read = litryn_source_measure(source);
    printf("FRONTEND %-16s bytes=%zu pieces=%zu height=%zu nodes=%zu/%zu "
           "slots=%zu/%zu metadata=%zu dense=%zu "
           "source(nodes=%zu pieces=%zu clones=%zu/%zu splits=%zu merges=%zu cpu=%.6f) "
           "lexer(nodes=%zu leaves=%zu spans=%zu bytes=%zu reused=%zu cpu=%.6f) "
           "parser(nodes=%zu leaves=%zu spans=%zu bytes=%zu reused=%zu fallback=%s cpu=%.6f)\n",
           name, length, source_edit.piece_count, source_edit.tree_height,
           source_edit.internal_nodes, source_edit.leaf_nodes, source_edit.live_node_slots,
           source_edit.slab_capacity, source_edit.tree_metadata_bytes,
           source_edit.dense_piece_bytes, source_edit.activity.last_edit_node_visits,
           source_edit.activity.last_edit_piece_inspections,
           source_edit.activity.last_leaves_cloned, source_edit.activity.last_internal_nodes_cloned,
           source_edit.activity.last_node_splits, source_edit.activity.last_node_merges,
           elapsed(source_start, source_end), lexer_read.activity.read_node_visits,
           lexer_read.activity.read_leaf_visits, lexer_read.activity.visited_spans,
           tokens->stats.bytes, tokens->stats.reused_records, elapsed(lexer_start, lexer_end),
           parser_read.activity.read_node_visits, parser_read.activity.read_leaf_visits,
           parser_read.activity.visited_spans, tree->stats.bytes, tree->stats.reused_records,
           tree->stats.full_fallback ? "yes" : "no", elapsed(parser_start, parser_end));
    success = true;
done:
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return success;
}

static bool append_repeated(litryn_vector *bytes, const unsigned char *pattern,
                            size_t pattern_length, size_t target)
{
    while (bytes->length + pattern_length <= target)
    {
        if (!succeeded(litryn_vector_append(bytes, pattern, pattern_length)))
        {
            return false;
        }
    }
    return true;
}

static bool make_opaque_document(size_t requested, size_t percent, unsigned char **out,
                                 size_t *out_length, size_t *out_closer, size_t *out_closer_length)
{
    static const unsigned char prose[] =
        "= Results\n\nLater paragraph remains valid and visible.\n\n";
    static const unsigned char literal_open[] = "\\verbatim[[ opaque payload ";
    static const unsigned char literal_close[] = "]]\n";
    const unsigned char *open;
    const unsigned char *close;
    size_t open_length;
    size_t close_length;
    litryn_vector bytes = {0};
    size_t target = requested / 100u * percent;
    bool success = false;
    open = literal_open;
    open_length = sizeof(literal_open) - 1u;
    close = literal_close;
    close_length = 2u;
    if (!succeeded(litryn_vector_init(&bytes, litryn_allocator_system(), 1, 1)))
    {
        return false;
    }
    if (!append_repeated(&bytes, prose, sizeof(prose) - 1u, target) ||
        !succeeded(litryn_vector_append(&bytes, open, open_length)))
    {
        goto done;
    }
    *out_closer = bytes.length;
    *out_closer_length = close_length;
    if (!succeeded(litryn_vector_append(&bytes, close, sizeof(literal_close) - 1u)) ||
        !append_repeated(&bytes, prose, sizeof(prose) - 1u, requested))
    {
        goto done;
    }
    *out = bytes.data;
    *out_length = bytes.length;
    bytes = (litryn_vector){0};
    success = true;
done:
    litryn_vector_destroy(&bytes);
    return success;
}

static bool run_opaque_case(size_t requested, size_t percent, size_t stride)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t closer = 0;
    size_t closer_length = 0;
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_source_edit edit;
    litryn_text_change change;
    litryn_text_transition transition;
    litryn_source_measurement source_edit;
    litryn_source_measurement lexer_read;
    litryn_source_measurement parser_read;
    clock_t source_start;
    clock_t source_end;
    clock_t lexer_start;
    clock_t lexer_end;
    clock_t parser_start;
    clock_t parser_end;
    bool success = false;
    if (!make_opaque_document(requested, percent, &bytes, &length, &closer, &closer_length))
    {
        return false;
    }
    if (!fragment_source(&source, bytes, length, stride) ||
        !succeeded(litryn_token_stream_create(litryn_allocator_system(), &tokens)) ||
        !succeeded(litryn_syntax_tree_create(litryn_allocator_system(), &tree)) ||
        !succeeded(litryn_token_stream_lex(tokens, source, litryn_source_revision(source))) ||
        !succeeded(
            litryn_syntax_tree_parse(tree, source, tokens, litryn_source_revision(source))) ||
        litryn_syntax_tree_diagnostic_count(tree) != 0)
    {
        goto done;
    }
    edit = (litryn_source_edit){closer, closer_length, NULL, 0};
    change = (litryn_text_change){closer, closer_length, 0};
    transition = (litryn_text_transition){litryn_source_revision(source),
                                          litryn_source_revision(source) + 1u,
                                          length,
                                          length - closer_length,
                                          &change,
                                          1};
    litryn_source_metrics_reset(source);
    source_start = clock();
    if (!succeeded(litryn_source_apply(source, transition.old_revision, &edit, 1)))
    {
        goto done;
    }
    source_end = clock();
    source_edit = litryn_source_measure(source);
    reset_read_metrics(source);
    lexer_start = clock();
    if (!succeeded(litryn_token_stream_update(tokens, source, &transition)))
    {
        goto done;
    }
    lexer_end = clock();
    lexer_read = litryn_source_measure(source);
    reset_read_metrics(source);
    parser_start = clock();
    if (!succeeded(litryn_syntax_tree_update(tree, source, tokens, &transition)))
    {
        goto done;
    }
    parser_end = clock();
    parser_read = litryn_source_measure(source);
    printf("OPAQUE %-13s bytes=%zu at=%zu%% pieces=%zu "
           "source(nodes=%zu pieces=%zu clones=%zu/%zu cpu=%.6f) "
           "lexer(nodes=%zu leaves=%zu spans=%zu bytes=%zu reused=%zu cpu=%.6f) "
           "parser(nodes=%zu leaves=%zu spans=%zu bytes=%zu reused=%zu fallback=%s escalation=%zu "
           "cpu=%.6f)\n",
           "literal-group", length, percent, source_edit.piece_count,
           source_edit.activity.last_edit_node_visits,
           source_edit.activity.last_edit_piece_inspections,
           source_edit.activity.last_leaves_cloned, source_edit.activity.last_internal_nodes_cloned,
           elapsed(source_start, source_end), lexer_read.activity.read_node_visits,
           lexer_read.activity.read_leaf_visits, lexer_read.activity.visited_spans,
           tokens->stats.bytes, tokens->stats.reused_records, elapsed(lexer_start, lexer_end),
           parser_read.activity.read_node_visits, parser_read.activity.read_leaf_visits,
           parser_read.activity.visited_spans, tree->stats.bytes, tree->stats.reused_records,
           tree->stats.full_fallback ? "yes" : "no", tree->stats.escalations,
           elapsed(parser_start, parser_end));
    success = true;
done:
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    return success;
}

static size_t argument_or_default(int argc, char **argv, int index, size_t fallback)
{
    char *end = NULL;
    uintmax_t value;
    if (index >= argc)
    {
        return fallback;
    }
    value = strtoumax(argv[index], &end, 10);
    if (argv[index][0] == '\0' || end == NULL || *end != '\0' || value == 0 || value > SIZE_MAX)
    {
        fprintf(stderr, "Invalid positive size: %s\n", argv[index]);
        return 0;
    }
    return (size_t)value;
}

int main(int argc, char **argv)
{
    const size_t kib = 1024u;
    const size_t mib = 1024u * kib;
    const size_t operations = argument_or_default(argc, argv, 1, 5000u);
    const size_t long_operations = argument_or_default(argc, argv, 2, 20000u);
    const size_t large_mib = argument_or_default(argc, argv, 3, 12u);
    size_t sizes[3];
    const char *names[] = {"100KiB", "1MiB", "large"};
    if (argc > 4 || operations == 0 || long_operations == 0 || large_mib == 0 ||
        operations > SIZE_MAX / sizeof(size_t) || long_operations > SIZE_MAX / sizeof(size_t) ||
        large_mib > SIZE_MAX / mib)
    {
        fprintf(stderr, "Usage: litryn_edit_bench [operations [long_operations [large_mib]]]\n");
        return 1;
    }
    sizes[0] = 100u * kib;
    sizes[1] = mib;
    sizes[2] = large_mib * mib;
    printf("Litryn %s edit/source/frontend audit (%s)\n", litryn_version_string(),
           litryn_build_compiler());
    printf("metrics=%s operations=%zu long_operations=%zu large_mib=%zu\n",
           LITRYN_ENABLE_SOURCE_METRICS ? "enabled" : "disabled", operations, long_operations,
           large_mib);
    if (!LITRYN_ENABLE_SOURCE_METRICS)
    {
        fprintf(stderr, "Benchmark requires LITRYN_ENABLE_SOURCE_METRICS\n");
        return 1;
    }
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
    {
        const size_t count = i == 0   ? operations
                             : i == 1 ? operations / 2u + 1u
                                      : operations / 10u + 1u;
        if (!run_workload("typing", WORKLOAD_TYPING, sizes[i], count) ||
            !run_workload("type-backspace", WORKLOAD_TYPE_BACKSPACE, sizes[i], count) ||
            !run_workload("two-cursor", WORKLOAD_TWO_CURSOR, sizes[i], count) ||
            !run_workload("local-window", WORKLOAD_LOCAL_WINDOW, sizes[i], count) ||
            !run_workload("random", WORKLOAD_RANDOM, sizes[i], count) ||
            !run_workload("format-pairs", WORKLOAD_FORMATTING, sizes[i], count) ||
            !run_workload("paste-delete", WORKLOAD_PASTE_DELETE, sizes[i],
                          count < 128u ? count : 128u) ||
            !run_workload("multi-edit", WORKLOAD_MULTI_EDIT, sizes[i], count))
        {
            fprintf(stderr, "Workload group failed for %s\n", names[i]);
            return 1;
        }
    }
    if (!run_workload("long-two-cursor", WORKLOAD_TWO_CURSOR, 100u * kib, long_operations) ||
        !run_frontend_case("1MiB/256", mib, 256u) ||
        !run_frontend_case("4MiB/128", 4u * mib, 128u) ||
        !run_compaction_case("dead-add-1MiB", COMPACT_DEAD_ADD, mib) ||
        !run_compaction_case("fragmented-1MiB", COMPACT_FRAGMENTED_LIVE, mib) ||
        !run_compaction_case("deleted-base-12MiB", COMPACT_DELETED_BASE, 12u * mib))
    {
        return 1;
    }
    if (!run_opaque_case(mib, 10u, 512u) || !run_opaque_case(mib, 50u, 512u) ||
        !run_opaque_case(4u * mib, 10u, 256u))
        return 1;
    return 0;
}
