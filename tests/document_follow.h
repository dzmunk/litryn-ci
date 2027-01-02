#ifndef LITRYN_DOCUMENT_FOLLOW_H
#define LITRYN_DOCUMENT_FOLLOW_H
/* A document after an edit of its first story's text, and what a pass driven from one before the
 * edit is told of it. */
#include "document_pass.h"
#include "semantic_documents.h"

typedef struct followed
{
    litryn_authored_result *before;
    litryn_publishing_report was; /* The graph before the edit. */
    litryn_authored_changes changes;
    litryn_u64 revision; /* The source's then. */
} followed;

/* Applies the edit, with `behind` put in behind all it finds where that is given: the document's
 * source, authored result and graph are those after it. */
static inline void document_follow_round(document *d, const edit *e, const char *behind,
                                         followed *out)
{
    const litryn_authored_handle text =
        litryn_publishing_story_at(d->graph.result, 0).definition->body;
    *out = (followed){.revision = litryn_source_revision(d->source), .was = d->graph};
    CHECK(litryn_authored_reuse_share(d->authored, &out->before) == LITRYN_OK);
    litryn_content_splice splice;
    size_t root_child = 0;
    const size_t spans = document_edit_round(d, e, behind, &splice, &root_child);
    CHECK(spans == 1 || (behind && spans));
    CHECK(litryn_authored_changes_init(&out->changes, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_authored_reuse_changes(out->before, text, d->authored, text, text,
                                        &out->changes) == LITRYN_OK &&
          out->changes.stated);
    const litryn_publishing_derivation from = {.last = out->was.result};
    CHECK(litryn_publishing_build_values(litryn_allocator_system(), d->source, ID, d->authored,
                                         NULL, NULL, NULL, NULL, NULL, &from,
                                         &d->graph) == LITRYN_OK &&
          d->graph.result);
}

static inline void document_follow(document *d, const edit *e, followed *out)
{
    document_follow_round(d, e, NULL, out);
}

/* What a request for a pass driven from the last one before the edit states of it. */
static inline void followed_state(const followed *f, litryn_document_request *q)
{
    q->document.semantic_last = litryn_publishing_semantics(f->was.result)->numbers;
    q->document.semantic_revision = f->revision;
    q->change = (litryn_story_change){.stated = true,
                                      .numbered = true,
                                      .touched = f->changes.touched.data,
                                      .touched_count = f->changes.touched.length};
}

static inline void followed_drop(followed *f)
{
    litryn_authored_changes_destroy(&f->changes);
    litryn_publishing_report_destroy(&f->was);
    litryn_authored_result_destroy(f->before);
}

#endif
