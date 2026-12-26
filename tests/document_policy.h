#ifndef LITRYN_DOCUMENT_POLICY_H
#define LITRYN_DOCUMENT_POLICY_H
#include "document_evaluate.h"
#include "realization_checks.h"

static litryn_document_request document_policy(const litryn_source *source,
                                               const litryn_authored_result *authored,
                                               litryn_source_id id)
{
    const litryn_content_realize_request flow = realization_request(NULL);
    return (litryn_document_request){
        .document = {.source = source, .authored = authored, .source_id = id},
        .revision = litryn_source_revision(source),
        .source_length = litryn_source_length(source),
        .identity = 911,
        .baseline = flow.baseline,
        .registrations = 100,
        .registry = {.fields = 100,
                     .bytes = 100000,
                     .visits = 100000,
                     .depth = 10000,
                     .storage_bytes = 16000000},
        .binding = {.fields = 100,
                    .bytes = 100000,
                    .visits = 100000,
                    .depth = 10000,
                    .storage_bytes = 16000000},
        .operation = {.payload_bytes = 100000,
                      .vm_bytes = 4 * 1024 * 1024,
                      .instructions = 100000,
                      .result_bytes = 100000,
                      .diagnostic_bytes = 256,
                      .input_count = 100,
                      .native_operations = 10000,
                      .table_entries = 100000,
                      .content = {.storage_bytes = 8 * 1024 * 1024,
                                  .nodes = 20000,
                                  .edges = 40000,
                                  .text_bytes = 100000,
                                  .depth = 20000}},
        .limits = {.calls = 1000,
                   .storage_bytes = 128 * 1024 * 1024,
                   .payload_bytes = 1000000,
                   .instructions = 1000000,
                   .native_operations = 100000,
                   .table_entries = 1000000,
                   .registry_visits = 1000000,
                   .registry_bytes = 1000000,
                   .binding_visits = 1000000,
                   .binding_bytes = 1000000,
                   .graph_nodes = 100000,
                   .graph_edges = 200000,
                   .graph_bytes = 1000000,
                   .flow = flow.limits}};
}

/* The same with none of the document's totals limited, as every host asks (litryn_preview_policy).
 */
static inline litryn_document_request document_unlimited(litryn_document_request r)
{
    const size_t depth = r.limits.flow.depth;
    r.limits = (litryn_document_limits){
        .calls = SIZE_MAX,
        .storage_bytes = SIZE_MAX,
        .payload_bytes = SIZE_MAX,
        .instructions = UINT64_MAX,
        .native_operations = UINT64_MAX,
        .table_entries = SIZE_MAX,
        .registry_visits = SIZE_MAX,
        .registry_bytes = SIZE_MAX,
        .binding_visits = SIZE_MAX,
        .binding_bytes = SIZE_MAX,
        .graph_nodes = SIZE_MAX,
        .graph_edges = SIZE_MAX,
        .graph_bytes = SIZE_MAX,
        .flow = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, depth, SIZE_MAX, SIZE_MAX}};
    return r;
}

#endif
