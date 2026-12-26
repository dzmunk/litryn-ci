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
    const litryn_result status = litryn_document_get_identity(document, &id);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_evaluated_request request = {
        .realization = litryn_document_realization(document),
        .identity = {.publication = publication,
                     .evaluation = id.evaluation,
                     .revision = id.revision,
                     .source_id = id.source_id,
                     .source_length = id.source_length},
        .limits = limits,
        .story_source = id.story_source,
        .story_authored = id.story_authored,
        .story_content = id.story_id[0] ? &id.story_content : NULL,
        .outside = id.outside,
        .last = litryn_document_driven_from(document, last) ? last : NULL};
    return litryn_evaluated_create(allocator, &request, out);
}
