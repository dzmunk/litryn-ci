#ifndef LITRYN_CONTENT_STORAGE_H
#define LITRYN_CONTENT_STORAGE_H
#include "content_realize.h"

/* One budget for the realization and its shareable text. */
typedef struct litryn_content_storage
{
    litryn_allocator allocator;
    size_t live, peak, allocations, cap;
    bool storage_limit, allocation_failed;
    litryn_sealed_text *text;
} litryn_content_storage;

litryn_allocator litryn_content_storage_init(litryn_content_storage *, litryn_allocator,
                                             size_t initial, size_t cap);
litryn_result litryn_content_storage_text(litryn_content_storage *, litryn_allocator lasting,
                                          litryn_allocator *out);
litryn_sealed_text *litryn_content_storage_hold(const litryn_content_storage *, size_t *bytes);
void litryn_content_storage_finish(litryn_content_storage *, litryn_text_itemization *);
#endif
