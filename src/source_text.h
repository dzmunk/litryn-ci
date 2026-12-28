#ifndef LITRYN_SOURCE_TEXT_H
#define LITRYN_SOURCE_TEXT_H

#include "litryn/source.h"

/* One revision's bytes in one piece, which never change once shared: held by the source while it
 * stands at that revision and by whatever reads them past it (a publication, a story's key, an
 * editor's checkpoint). Made by its allocator, which every holder must be outlived by. A zero
 * byte not counted in `length` follows the last. */
typedef struct litryn_source_text
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 revision;
    size_t length;
    bool superseded; /* Its source committed other bytes since, or is gone. */
    unsigned char bytes[];
} litryn_source_text;

/* A text of `length` bytes its maker writes before sharing it; one reference. */
litryn_result litryn_source_text_make(litryn_allocator, size_t length, litryn_u64 revision,
                                      litryn_source_text **out);
const litryn_source_text *litryn_source_text_hold(const litryn_source_text *);
/* NULL is a no-op. */
void litryn_source_text_drop(const litryn_source_text *);

/* The source's text at `expected_revision`, borrowed until its next byte-changing commit or its
 * destruction: made the first time a revision's is asked for, and the same one after. */
litryn_result litryn_source_text_of(const litryn_source *, litryn_u64 expected_revision,
                                    const litryn_source_text **out);
/* The source lets its text go: it commits other bytes, or is destroyed. */
void litryn_source_text_supersede(litryn_source *);
/* A text its source let go of as it committed other bytes, dropped. NULL is a no-op. */
void litryn_source_text_outdate(const litryn_source_text *);
/* Gives the source, just committed, the text its committer made for that revision: the bytes the
 * same edits gave. Holds it unless the source has one or stands at another revision or length. */
void litryn_source_text_adopt(litryn_source *, const litryn_source_text *);
/* Oracle: whether the text is what the source's own bytes are. */
bool litryn_source_text_is(const litryn_source *, const litryn_source_text *);

#endif
