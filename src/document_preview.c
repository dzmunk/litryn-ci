#include "document_preview.h"

litryn_result litryn_document_preview(litryn_allocator allocator,
                                      const litryn_document_result *document,
                                      const litryn_evaluated_view *last, litryn_u64 publication,
                                      litryn_evaluated_limits limits, litryn_evaluated_report *out)
{
    if (document == NULL || out == NULL || publication == 0 ||
        !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_document_identity id;
    litryn_result status = litryn_document_get_identity(document, &id);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* Each call is answered by a call that ran or by a stand-in (a problem's, or untrusted, a
     * needs-trust one), in the order assembly met them. */
    const size_t count = litryn_document_answer_count(document);
    if (count > limits.records || count >= limits.visits ||
        count > SIZE_MAX / sizeof(litryn_evaluated_call_input))
    {
        *out = (litryn_evaluated_report){.outcome = LITRYN_EVALUATED_LIMIT};
        return LITRYN_OK;
    }
    const size_t bytes = count * sizeof(litryn_evaluated_call_input);
    if (bytes >= limits.storage_bytes)
    {
        *out = (litryn_evaluated_report){.outcome = LITRYN_EVALUATED_LIMIT};
        return LITRYN_OK;
    }
    litryn_evaluated_call_input *calls = NULL;
    if (count != 0)
    {
        status = litryn_allocate(allocator, bytes, _Alignof(litryn_evaluated_call_input),
                                 (void **)&calls);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t ran = 0, stood = 0;
    for (size_t i = 0; i < count && status == LITRYN_OK; ++i)
    {
        litryn_luajit_view call = {0};
        const bool stand_in = litryn_document_answered_by_stand_in(document, i);
        const litryn_content_value *value =
            stand_in ? litryn_document_stand_in(document, stood++) : NULL;
        if (!stand_in)
        {
            status = litryn_document_call(document, ran++, &call);
            value = call.content;
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        litryn_content_node root;
        status = litryn_content_inspect(value, litryn_content_root(value), &root);
        if (status != LITRYN_OK)
        {
            break;
        }
        calls[i] = (litryn_evaluated_call_input){
            .command = root.generator.command,
            .binding = stand_in ? NULL : call.invocation.binding.result,
            .setup = root.generator,
            .problem = litryn_document_answered_by_problem(document, i)};
    }
    if (status == LITRYN_OK)
    {
        litryn_evaluated_request request = {
            .realization = litryn_document_realization(document),
            .calls = calls,
            .call_count = count,
            .identity = {.publication = publication,
                         .evaluation = id.evaluation,
                         .revision = id.revision,
                         .source_id = id.source_id,
                         .source_length = id.source_length},
            .limits = limits,
            .story_source = id.story_source,
            .story_authored = id.story_authored,
            .story_content = id.story_id[0] ? &id.story_content : NULL,
            .last = litryn_document_spliced_from(document, last) ? last : NULL};
        request.limits.storage_bytes -= bytes;
        request.limits.visits -= count;
        status = litryn_evaluated_create(allocator, &request, out);
        if (status == LITRYN_OK)
        {
            out->work.peak_bytes += bytes;
            out->work.visits += count;
        }
    }
    litryn_deallocate(allocator, calls, bytes, _Alignof(litryn_evaluated_call_input));
    return status;
}
