#ifndef LITRYN_COMPOSED_PROBLEMS_H
#define LITRYN_COMPOSED_PROBLEMS_H
#include "publication_compile.h"

/* Adds everything a composition tells of its document (document_problems.h), in no order: what its
 * graph left out and what it stood in for, each with the page that marks it; what its index finds,
 * and what evaluating its texts did; each page number read of a page that has none; and its
 * warnings. Their labels are the compilation's. */
litryn_result litryn_problems_composed(litryn_allocator, const litryn_publication_compiled *,
                                       const litryn_publication_compile_report *,
                                       litryn_vector *out);
#endif
