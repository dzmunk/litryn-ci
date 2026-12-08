#ifndef LITRYN_DOCUMENT_PREVIEW_H
#define LITRYN_DOCUMENT_PREVIEW_H
#include "document_evaluate.h"
#include "evaluated_view.h"
/* Optional adapter only; no execution. Temporary descriptors use caller allocation
 * and share the storage cap with projection. Result is detached from document. */
litryn_result litryn_document_preview(litryn_allocator allocator,
                                      const litryn_document_result *document,
                                      litryn_u64 publication, litryn_evaluated_limits limits,
                                      litryn_evaluated_report *out);
#endif
