#ifndef LITRYN_DOCUMENT_PASS_H
#define LITRYN_DOCUMENT_PASS_H
/* One composition of a story among the passes of a compile or the edits of a session: its document
 * and the view of it, which the next is driven from. */
#include "authored_reuse.h"
#include "document_preview.h"
#include "test.h"

static inline litryn_evaluated_limits preview_limits(void)
{
    return (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000};
}

/* A text's locator in the authored result `user` (litryn_text_locate_fn). */
static inline bool locate_text(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    litryn_authored_locator locator;
    if (litryn_authored_locator_from_handle(user, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *token = locator.token;
    return true;
}

typedef struct pass
{
    litryn_document_report document;
    litryn_evaluated_report preview;
} pass;

static inline litryn_result pass_make(litryn_allocator a, litryn_document_request q,
                                      const pass *last, pass *out)
{
    *out = (pass){0};
    q.last = last ? last->preview.view : NULL;
    litryn_result r = litryn_document_evaluate(a, &q, &out->document);
    if (r == LITRYN_OK && out->document.result)
    {
        r = litryn_document_preview(a, out->document.result, q.last, 1, preview_limits(),
                                    &out->preview);
    }
    return r;
}

static inline void pass_drop(pass *p)
{
    litryn_evaluated_destroy(p->preview.view);
    litryn_document_destroy(p->document.result);
    litryn_document_report_release(&p->document);
    *p = (pass){0};
}

/* What `now`, driven from `last`, made of its chunks: their count, SIZE_MAX where it was made
 * whole. */
static inline size_t pass_made(const pass *now, const pass *last)
{
    litryn_content_realized from;
    litryn_content_driven driven;
    return now->document.local == LITRYN_CONTENT_DRIVE_TAKEN && now->document.result &&
                   litryn_document_driven_from(now->document.result, last->preview.view) &&
                   litryn_evaluated_realized(last->preview.view, &from) == LITRYN_OK &&
                   litryn_content_realization_driven(
                       litryn_document_realization(now->document.result), from.records.chunks,
                       &driven)
               ? driven.made_count
               : SIZE_MAX;
}

#endif
