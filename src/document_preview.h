#ifndef LITRYN_DOCUMENT_PREVIEW_H
#define LITRYN_DOCUMENT_PREVIEW_H
#include "document_evaluate.h"
#include "evaluated_view.h"
/* Optional adapter only; no execution. Temporary descriptors use caller allocation
 * and share the storage cap with projection. Result is detached from document. `last`, optional
 * and borrowed during the call, is the story's last view: when the driver made the document's
 * realization from it (litryn_document_driven_from), the view takes it but for the chunks made
 * again (litryn_evaluated_request.last). */
litryn_result litryn_document_preview(litryn_allocator allocator,
                                      const litryn_document_result *document,
                                      const litryn_evaluated_view *last, litryn_u64 publication,
                                      litryn_evaluated_limits limits, litryn_evaluated_report *out);
#endif
