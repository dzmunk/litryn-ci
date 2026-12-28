#include "source_internal.h"

#include <string.h>

static void metric_increment(size_t *value)
{
#if LITRYN_ENABLE_SOURCE_METRICS
    if (*value != SIZE_MAX)
    {
        ++*value;
    }
#else
    (void)value;
#endif
}

static void metric_add(size_t *value, size_t amount)
{
#if LITRYN_ENABLE_SOURCE_METRICS
    *value = amount > SIZE_MAX - *value ? SIZE_MAX : *value + amount;
#else
    (void)value;
    (void)amount;
#endif
}

static litryn_result validate_read(const litryn_source *source, litryn_u64 revision, size_t start,
                                   size_t length)
{
    if (source == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != source->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (start > source->length || length > source->length - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static void destroy_storage(litryn_source *source)
{
    litryn_source_tree_destroy(source);
    litryn_vector_destroy(&source->added);
    litryn_deallocate(source->allocator, source->base, source->base_length, 1);
    source->base = NULL;
    source->base_length = 0;
}

litryn_result litryn_source_create(litryn_allocator allocator, const void *bytes, size_t length,
                                   litryn_source **out_source)
{
    litryn_source *source;
    void *memory = NULL;
    litryn_result result;
    if (out_source == NULL || (bytes == NULL && length != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_allocate(allocator, sizeof(litryn_source), _Alignof(litryn_source), &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    source = memory;
    *source = (litryn_source){0};
    source->allocator = allocator;
    source->root = LITRYN_SOURCE_NODE_NONE;
    result = litryn_vector_init(&source->added, allocator, 1, 1);
    if (result != LITRYN_OK)
    {
        goto fail;
    }
    result = litryn_source_tree_init(source);
    if (result != LITRYN_OK)
    {
        goto fail;
    }
    if (length != 0)
    {
        const litryn_source_piece piece = {
            .offset = 0,
            .length = length,
            .added = false,
        };
        result = litryn_allocate(allocator, length, 1, &memory);
        if (result != LITRYN_OK)
        {
            goto fail;
        }
        source->base = memory;
        source->base_length = length;
        memcpy(source->base, bytes, length);
        result = litryn_source_tree_set_initial(source, piece);
        if (result != LITRYN_OK)
        {
            goto fail;
        }
    }
    source->length = length;
    source->revision = 1;
    litryn_source_metrics_reset(source);
    *out_source = source;
    return LITRYN_OK;

fail:
    litryn_source_destroy(source);
    return result;
}

void litryn_source_destroy(litryn_source *source)
{
    if (source != NULL)
    {
        const litryn_allocator allocator = source->allocator;
        destroy_storage(source);
        litryn_source_text_supersede(source);
        litryn_deallocate(allocator, source, sizeof(litryn_source), _Alignof(litryn_source));
    }
}

size_t litryn_source_length(const litryn_source *source)
{
    return source == NULL ? 0 : source->length;
}

litryn_u64 litryn_source_revision(const litryn_source *source)
{
    return source == NULL ? 0 : source->revision;
}

litryn_result litryn_source_copy(const litryn_source *source, litryn_u64 expected_revision,
                                 size_t start, size_t length, void *destination)
{
    litryn_source_cursor cursor;
    unsigned char *output = destination;
    litryn_result result = validate_read(source, expected_revision, start, length);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (destination == NULL && length != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_source_cursor_seek(source, start, &cursor);
    if (result != LITRYN_OK)
    {
        return result;
    }
    while (length != 0)
    {
        const unsigned char *bytes;
        size_t available;
        const bool present = litryn_source_cursor_span(&cursor, &bytes, &available);
        const size_t take = length < available ? length : available;
        if (!present)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(output, bytes, take);
        output += take;
        length -= take;
        litryn_source_cursor_advance(&cursor, take);
    }
    return LITRYN_OK;
}

litryn_result litryn_source_visit(const litryn_source *source, litryn_u64 expected_revision,
                                  size_t start, size_t length, litryn_source_visit_fn visitor,
                                  void *user)
{
    litryn_source_cursor cursor;
    litryn_source *metrics_source = (litryn_source *)source;
    litryn_result result = validate_read(source, expected_revision, start, length);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (visitor == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_source_cursor_seek(source, start, &cursor);
    if (result != LITRYN_OK)
    {
        return result;
    }
    while (length != 0)
    {
        const unsigned char *bytes;
        size_t available;
        const bool present = litryn_source_cursor_span(&cursor, &bytes, &available);
        const size_t take = length < available ? length : available;
        if (!present)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        metric_increment(&metrics_source->metrics.visited_spans);
        result = visitor(user, bytes, take);
        if (result != LITRYN_OK)
        {
            return result;
        }
        length -= take;
        litryn_source_cursor_advance(&cursor, take);
    }
    return LITRYN_OK;
}

static litryn_result validate_edits(const litryn_source *source, const litryn_source_edit *edits,
                                    size_t count, size_t *inserted, size_t *new_length)
{
    size_t deleted = 0;
    size_t end = 0;
    *inserted = 0;
    if (count > SIZE_MAX / sizeof(*edits))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit *edit = &edits[i];
        if (edit->start > source->length || edit->delete_length > source->length - edit->start ||
            (edit->insert == NULL && edit->insert_length != 0) ||
            (i != 0 && (edit->start <= edits[i - 1u].start || edit->start < end)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        end = edit->start + edit->delete_length;
        deleted += edit->delete_length;
        if (edit->insert_length > SIZE_MAX - *inserted)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        *inserted += edit->insert_length;
    }
    *new_length = source->length - deleted;
    if (*inserted > SIZE_MAX - *new_length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *new_length += *inserted;
    return LITRYN_OK;
}

static bool cursor_matches_bytes(litryn_source *source, litryn_source_cursor *cursor,
                                 const unsigned char *bytes, size_t length)
{
    while (length != 0)
    {
        const unsigned char *existing;
        size_t available;
        size_t take;
        if (!litryn_source_cursor_span(cursor, &existing, &available))
        {
            return false;
        }
        take = length < available ? length : available;
        metric_increment(&source->metrics.edit_piece_inspections);
        if (bytes != existing && memcmp(bytes, existing, take) != 0)
        {
            return false;
        }
        bytes += take;
        length -= take;
        litryn_source_cursor_advance(cursor, take);
    }
    return true;
}

static bool cursors_match(litryn_source *source, litryn_source_cursor *input,
                          litryn_source_cursor *reference, size_t length)
{
    while (length != 0)
    {
        const unsigned char *bytes;
        size_t available;
        size_t take;
        if (!litryn_source_cursor_span(input, &bytes, &available))
        {
            return false;
        }
        take = length < available ? length : available;
        if (!cursor_matches_bytes(source, reference, bytes, take))
        {
            return false;
        }
        metric_increment(&source->metrics.edit_piece_inspections);
        litryn_source_cursor_advance(input, take);
        length -= take;
    }
    return true;
}

static bool edits_are_identical(litryn_source *source, const litryn_source_edit *edits,
                                size_t count)
{
    litryn_source_cursor input;
    litryn_source_cursor reference;
    size_t consumed;
    if (count == 0)
    {
        return true;
    }
    consumed = edits[0].start;
    if (litryn_source_cursor_seek(source, consumed, &input) != LITRYN_OK ||
        litryn_source_cursor_seek(source, consumed, &reference) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (!cursors_match(source, &input, &reference, edits[i].start - consumed))
        {
            return false;
        }
        litryn_source_cursor_advance(&input, edits[i].delete_length);
        if (!cursor_matches_bytes(source, &reference, edits[i].insert, edits[i].insert_length))
        {
            return false;
        }
        consumed = edits[i].start + edits[i].delete_length;
    }
    /* Equal total lengths guarantee that both cursors realign after the final
     * insertion. The remaining suffix is therefore unchanged by construction. */
    return input.position == reference.position;
}

static void reset_last_edit_metrics(litryn_source *source)
{
    source->metrics.last_edit_node_visits = source->metrics.edit_node_visits;
    source->metrics.last_edit_piece_inspections = source->metrics.edit_piece_inspections;
    source->metrics.last_leaves_cloned = source->metrics.leaves_cloned;
    source->metrics.last_internal_nodes_cloned = source->metrics.internal_nodes_cloned;
    source->metrics.last_node_splits = source->metrics.node_splits;
    source->metrics.last_node_merges = source->metrics.node_merges;
}

static void finish_last_edit_metrics(litryn_source *source)
{
    source->metrics.last_edit_node_visits =
        source->metrics.edit_node_visits - source->metrics.last_edit_node_visits;
    source->metrics.last_edit_piece_inspections =
        source->metrics.edit_piece_inspections - source->metrics.last_edit_piece_inspections;
    source->metrics.last_leaves_cloned =
        source->metrics.leaves_cloned - source->metrics.last_leaves_cloned;
    source->metrics.last_internal_nodes_cloned =
        source->metrics.internal_nodes_cloned - source->metrics.last_internal_nodes_cloned;
    source->metrics.last_node_splits =
        source->metrics.node_splits - source->metrics.last_node_splits;
    source->metrics.last_node_merges =
        source->metrics.node_merges - source->metrics.last_node_merges;
}

/* Room for `more` added bytes. Where what was added is `held` it keeps its own. */
static litryn_result added_reserve(litryn_source *source, size_t more, bool held)
{
    const size_t length = source->added.length;
    if (!held || more <= source->added.capacity - length)
    {
        return litryn_vector_reserve(&source->added, length + more);
    }
    litryn_vector grown = {0};
    litryn_result result = litryn_vector_init(&grown, source->allocator, 1, 1);
    if (result == LITRYN_OK)
    {
        result = litryn_vector_reserve(&grown, length + more);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_append(&grown, source->added.data, length);
    }
    if (result != LITRYN_OK)
    {
        litryn_vector_destroy(&grown);
        return result;
    }
    source->added = grown;
    return LITRYN_OK;
}

/* The edits made. What the source was is let go of, or stands in `held` to be put back, which keeps
 * what it holds already. */
static litryn_result make_edits(litryn_source *source, litryn_u64 expected_revision,
                                const litryn_source_edit *edits, size_t count,
                                litryn_source_before *held)
{
    litryn_vector insertions = {0};
    litryn_source_node_id staged_root = LITRYN_SOURCE_NODE_NONE;
    litryn_source_pool_checkpoint checkpoint = {0};
    size_t inserted;
    size_t new_length;
    size_t read_nodes;
    size_t read_leaves;
    bool tree_staged = false;
    litryn_result result;
    if (source == NULL || (edits == NULL && count != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (expected_revision != source->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    result = validate_edits(source, edits, count, &inserted, &new_length);
    if (result != LITRYN_OK)
    {
        return result;
    }
    metric_increment(&source->metrics.edit_calls);
    reset_last_edit_metrics(source);
    read_nodes = source->metrics.read_node_visits;
    read_leaves = source->metrics.read_leaf_visits;
    if (new_length == source->length && edits_are_identical(source, edits, count))
    {
        metric_increment(&source->metrics.no_op_commits);
        metric_add(&source->metrics.edit_node_visits,
                   source->metrics.read_node_visits - read_nodes);
        source->metrics.read_node_visits = read_nodes;
        source->metrics.read_leaf_visits = read_leaves;
        finish_last_edit_metrics(source);
        return LITRYN_OK;
    }
    metric_add(&source->metrics.edit_node_visits, source->metrics.read_node_visits - read_nodes);
    source->metrics.read_node_visits = read_nodes;
    source->metrics.read_leaf_visits = read_leaves;
    if (source->revision == UINT64_MAX)
    {
        finish_last_edit_metrics(source);
        return LITRYN_ERROR_LIMIT;
    }
    if (inserted > SIZE_MAX - source->added.length)
    {
        finish_last_edit_metrics(source);
        return LITRYN_ERROR_OVERFLOW;
    }
    result = litryn_vector_init(&insertions, source->allocator, 1, 1);
    if (result != LITRYN_OK)
    {
        finish_last_edit_metrics(source);
        return result;
    }
    result = litryn_vector_reserve(&insertions, inserted);
    for (size_t i = 0; i < count && result == LITRYN_OK; ++i)
    {
        result = litryn_vector_append(&insertions, edits[i].insert, edits[i].insert_length);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_source_tree_stage_edits(source, edits, count, source->added.length,
                                                &staged_root, &checkpoint);
        tree_staged = result == LITRYN_OK;
    }
    if (result == LITRYN_OK)
    {
        const size_t capacity = source->added.capacity;
        result =
            added_reserve(source, inserted, held != NULL && held->added.data == source->added.data);
        if (result == LITRYN_OK && source->added.capacity != capacity)
        {
            metric_increment(&source->metrics.add_buffer_growths);
        }
    }
    if (result == LITRYN_OK)
    {
        const litryn_source_node_id old_root = source->root;
        const litryn_source_text *old_text = source->text;
        if (inserted != 0)
        {
            memcpy((unsigned char *)source->added.data + source->added.length, insertions.data,
                   inserted);
        }
        source->added.length += inserted;
        source->root = staged_root;
        source->length = new_length;
        ++source->revision;
        source->text = NULL;
        metric_increment(&source->metrics.changed_commits);
        metric_add(&source->metrics.inserted_bytes_appended, inserted);
        {
            const size_t pieces = litryn_source_tree_piece_count(source);
            if (pieces > source->metrics.peak_piece_count)
            {
                source->metrics.peak_piece_count = pieces;
            }
        }
        if (held != NULL && held->root == LITRYN_SOURCE_NODE_NONE)
        {
            held->root = old_root;
            held->text = old_text;
            held->pool = checkpoint;
        }
        else
        {
            litryn_source_text_outdate(old_text);
            litryn_source_tree_release(source, old_root);
        }
    }
    else if (tree_staged)
    {
        litryn_source_tree_release(source, staged_root);
        litryn_source_tree_rollback_pool(source, checkpoint);
    }
    finish_last_edit_metrics(source);
    litryn_vector_destroy(&insertions);
    return result;
}

litryn_result litryn_source_apply(litryn_source *source, litryn_u64 expected_revision,
                                  const litryn_source_edit *edits, size_t count)
{
    return make_edits(source, expected_revision, edits, count, NULL);
}

litryn_result litryn_source_try(litryn_source *source, litryn_u64 expected_revision,
                                const litryn_source_edit *edits, size_t count,
                                litryn_source_before *out)
{
    if (source == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_source_before){.root = LITRYN_SOURCE_NODE_NONE,
                                  .length = source->length,
                                  .revision = source->revision,
                                  .added = source->added,
                                  .metrics = source->metrics};
    const litryn_result result = make_edits(source, expected_revision, edits, count, out);
    if (result != LITRYN_OK)
    {
        source->metrics = out->metrics;
    }
    return result;
}

litryn_result litryn_source_try_on(litryn_source *source, litryn_u64 expected_revision,
                                   const litryn_source_edit *edits, size_t count,
                                   litryn_source_before *before)
{
    return before ? make_edits(source, expected_revision, edits, count, before)
                  : LITRYN_ERROR_INVALID_ARGUMENT;
}

void litryn_source_take_back(litryn_source *source, const litryn_source_before *before)
{
    if (before->root != LITRYN_SOURCE_NODE_NONE)
    {
        litryn_source_text_supersede(source); /* One made of the edits. */
        litryn_source_tree_release(source, source->root);
        if (source->pool.slabs.length > before->pool.slab_count)
        {
            litryn_source_tree_rollback_pool(source, before->pool);
        }
        if (source->added.data != before->added.data)
        {
            litryn_vector_destroy(&source->added);
        }
        source->root = before->root;
        source->length = before->length;
        source->added = before->added;
        source->text = before->text;
        source->revision = before->revision;
    }
    source->metrics = before->metrics;
}

static litryn_result copy_current_bytes(const litryn_source *source, unsigned char *destination)
{
    litryn_source_cursor cursor;
    size_t remaining = source->length;
    litryn_result result = litryn_source_cursor_seek(source, 0, &cursor);
    if (result != LITRYN_OK)
    {
        return result;
    }
    while (remaining != 0)
    {
        const unsigned char *bytes;
        size_t available;
        size_t take;
        if (!litryn_source_cursor_span(&cursor, &bytes, &available))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        take = remaining < available ? remaining : available;
        memcpy(destination, bytes, take);
        destination += take;
        remaining -= take;
        litryn_source_cursor_advance(&cursor, take);
    }
    return LITRYN_OK;
}

static bool storage_is_compact(const litryn_source *source)
{
    return source->base_length == source->length && source->added.data == NULL &&
           source->added.length == 0 && source->added.capacity == 0 &&
           litryn_source_tree_is_minimal(source);
}

litryn_result litryn_source_compact(litryn_source *source, litryn_u64 expected_revision)
{
    litryn_source staged = {0};
    litryn_source old = {0};
    litryn_source_metrics metrics;
    void *memory = NULL;
    litryn_result result;
    if (source == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (expected_revision != source->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (storage_is_compact(source))
    {
        metric_increment(&source->metrics.compaction_no_ops);
        return LITRYN_OK;
    }
    metrics = source->metrics;
    staged.allocator = source->allocator;
    staged.root = LITRYN_SOURCE_NODE_NONE;
    staged.length = source->length;
    staged.revision = source->revision;
    result = litryn_vector_init(&staged.added, staged.allocator, 1, 1);
    if (result == LITRYN_OK)
    {
        result = litryn_source_tree_init(&staged);
    }
    if (result == LITRYN_OK && staged.length != 0)
    {
        result = litryn_allocate(staged.allocator, staged.length, 1, &memory);
        if (result == LITRYN_OK)
        {
            staged.base = memory;
            staged.base_length = staged.length;
            result = copy_current_bytes(source, staged.base);
        }
    }
    if (result == LITRYN_OK && staged.length != 0)
    {
        result = litryn_source_tree_set_initial(
            &staged, (litryn_source_piece){.offset = 0, .length = staged.length, .added = false});
    }
    if (result == LITRYN_OK)
    {
        result = litryn_source_tree_check(&staged);
    }
    if (result != LITRYN_OK)
    {
        destroy_storage(&staged);
        source->metrics = metrics;
        return result;
    }

    old.allocator = source->allocator;
    old.base = source->base;
    old.base_length = source->base_length;
    old.added = source->added;
    old.pool = source->pool;
    old.root = source->root;

    source->base = staged.base;
    source->base_length = staged.base_length;
    source->added = staged.added;
    source->pool = staged.pool;
    source->root = staged.root;
    source->metrics = metrics;
    metric_increment(&source->metrics.compaction_commits);
    metric_add(&source->metrics.compacted_bytes, source->length);
    destroy_storage(&old);
    return LITRYN_OK;
}
