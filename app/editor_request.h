#ifndef LITRYN_EDITOR_REQUEST_H
#define LITRYN_EDITOR_REQUEST_H

#include "editor_session.h"

/* Private request readers. The frame length is four big-endian bytes and each word eight. */
static inline litryn_u64 decode(const unsigned char *p, size_t n)
{
    litryn_u64 value = 0;
    for (size_t i = 0; i < n; ++i)
    {
        value = (value << 8) | p[i];
    }
    return value;
}

/* Source changes allocate the vector on success. Its inserts and visual text borrow the
 * payload until dispatch ends. Only the session can authorize an edit. */
litryn_result litryn_editor_read_source_changes(litryn_allocator allocator,
                                                const unsigned char *data, size_t length,
                                                size_t count, litryn_vector *out,
                                                litryn_editor_command *command);
litryn_result litryn_editor_read_visual(const unsigned char *payload, size_t length,
                                        litryn_editor_command *c);
litryn_result litryn_editor_read_format(const unsigned char *payload, size_t length,
                                        litryn_editor_command *c);

#endif
