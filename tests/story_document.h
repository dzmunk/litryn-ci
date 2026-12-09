#ifndef LITRYN_STORY_DOCUMENT_H
#define LITRYN_STORY_DOCUMENT_H
#include "document_fixture.h"
#include "publishing.h"
#include <stdio.h>

/* Build the graph and evaluate one story; the caller destroys both results. */
static bool story_document(const fixture *f, size_t story, litryn_publishing_report *graph,
                           litryn_document_report *document)
{
    *graph = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, NULL, NULL, graph) == LITRYN_OK);
    if (graph->outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "graph outcome %u hint %u at %zu\n", (unsigned)graph->outcome,
                (unsigned)graph->hint, graph->origin.start);
    }
    CHECK(graph->outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request request = document_request(f);
    request.document.publishing = graph->result;
    request.document.story = story;
    return document_requested(&request, document);
}

/* A source with a story or paginate takes the graph route of every host, evaluating its first
 * story; other text is root Content, evaluated directly below the graph. `graph` stays empty then.
 */
static bool text_document(const fixture *f, const char *text, litryn_publishing_report *graph,
                          litryn_document_report *document)
{
    *graph = (litryn_publishing_report){0};
    return strstr(text, "\\story(") || strstr(text, "\\paginate(")
               ? story_document(f, 0, graph, document)
               : document_success(f, document);
}
#endif
