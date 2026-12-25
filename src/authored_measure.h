#ifndef LITRYN_AUTHORED_MEASURE_H
#define LITRYN_AUTHORED_MEASURE_H

#include "litryn/authored.h"

typedef struct litryn_authored_measurement litryn_authored_measurement;

struct litryn_authored_measurement
{
    size_t records;
    size_t nodes;
    size_t text_fragments;
    size_t string_fragments;
    size_t origins;
    size_t origin_groups;
    size_t ownership_relations;
    size_t reference_relations;
    size_t issues;
    size_t names;
    size_t name_segments;
    size_t allocated_blocks;
    size_t minimum_payload_bytes;
};

typedef struct litryn_authored_lower_measurement
{
    size_t syntax_nodes;
    size_t syntax_diagnostics;
    size_t syntax_metadata_records_visited;
    size_t syntax_relations_visited;
    size_t source_seeks;
    size_t source_bytes_inspected;
    size_t semantic_records_produced;
    size_t authored_nodes;
    size_t authored_origins;
    size_t validation_records_visited;
    size_t validation_relations_visited;
    size_t published_blocks;
    size_t minimum_payload_bytes;
} litryn_authored_lower_measurement;

/* The issues of all a result's nodes: a number it holds, not one it counts. */
size_t litryn_authored_result_issue_total(const litryn_authored_result *result);

#endif
