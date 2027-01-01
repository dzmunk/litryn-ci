#ifndef LITRYN_CONTENT_PAGE_READS_H
#define LITRYN_CONTENT_PAGE_READS_H
#include "content_reads.h"
#include "content_realize.h"

/* The page reads of a driven realization's chunks (`read`), recorded with the pages read as a full
 * realization records them and in its order, chunk by chunk, each by its reader: the chunks are
 * found by name in the sequence's index, none walked. Nothing where no page table records what is
 * read of it (litryn_semantic_pages.reads). */
litryn_result litryn_content_page_reads_record(const litryn_readings *from,
                                               const litryn_driver_sequence *read,
                                               litryn_allocator allocator);

#endif
