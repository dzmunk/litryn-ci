#ifndef LITRYN_SOURCE_METRICS_H
#define LITRYN_SOURCE_METRICS_H

#include "litryn/source.h"

/* Private work reporting and counter reset; no mutable tree layout. */
typedef struct litryn_source_metrics
{
    size_t peak_piece_count;
    size_t edit_calls;
    size_t changed_commits;
    size_t no_op_commits;
    size_t edit_node_visits;
    size_t edit_piece_inspections;
    size_t leaves_cloned;
    size_t internal_nodes_cloned;
    size_t node_splits;
    size_t node_merges;
    size_t redistributions;
    size_t root_splits;
    size_t root_collapses;
    size_t coalesces;
    size_t slabs_allocated;
    size_t add_buffer_growths;
    size_t inserted_bytes_appended;
    size_t compaction_commits;
    size_t compaction_no_ops;
    size_t compacted_bytes;
    size_t read_node_visits;
    size_t read_leaf_visits;
    size_t visited_spans;
    size_t last_edit_node_visits;
    size_t last_edit_piece_inspections;
    size_t last_leaves_cloned;
    size_t last_internal_nodes_cloned;
    size_t last_node_splits;
    size_t last_node_merges;
} litryn_source_metrics;

typedef struct litryn_source_measurement
{
    litryn_source_metrics activity;
    size_t piece_count;
    size_t tree_height;
    size_t internal_nodes;
    size_t leaf_nodes;
    size_t live_node_slots;
    size_t free_node_slots;
    size_t slab_count;
    size_t slab_capacity;
    size_t tree_metadata_bytes;
    size_t dense_piece_bytes;
    size_t base_bytes;
    size_t base_live_bytes;
    size_t add_bytes;
    size_t add_capacity;
    size_t add_live_bytes;
    size_t add_dead_bytes;
} litryn_source_measurement;

size_t litryn_source_tree_piece_count(const litryn_source *source);
void litryn_source_metrics_reset(litryn_source *source);
litryn_source_measurement litryn_source_measure(const litryn_source *source);

#endif
