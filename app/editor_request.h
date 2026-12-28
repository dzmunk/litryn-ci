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
/* A length's unit above its word's low byte (litryn_publishing_unit), taken from it. */
bool litryn_editor_typed_unit(litryn_u64 *word, unsigned *unit);
/* A text property set or taken away, by the five words of STYLE_PROPERTY and its spelling. */
litryn_result litryn_editor_read_property(const unsigned char *words, const void *text,
                                          size_t length, litryn_publishing_property_change *out);
/* `count` formats chosen at a caret for the text typed next (litryn_editor_typing_format), from
 * *at, which ends past them: each its kind, a property's five words or a mark's wrapper and
 * whether it is put on, and its text by its length. They are kept in `out`. */
litryn_result litryn_editor_read_typing(const unsigned char **at, const unsigned char *end,
                                        size_t count, litryn_vector *out,
                                        litryn_editor_command *command);
/* A visual command borrows the payload. For inserted text its input boundaries
 * are decoded into the fresh vector cuts, destroyed by the caller. */
litryn_result litryn_editor_read_visual(const unsigned char *payload, size_t length,
                                        litryn_vector *typing, litryn_vector *cuts,
                                        litryn_editor_command *c);
litryn_result litryn_editor_read_format(const unsigned char *payload, size_t length,
                                        litryn_editor_command *c);

#endif
