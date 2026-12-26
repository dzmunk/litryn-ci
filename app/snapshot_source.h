#ifndef LITRYN_SNAPSHOT_SOURCE_H
#define LITRYN_SNAPSHOT_SOURCE_H
#include "document_evaluate.h"
#include "litryn/vector.h"
#include "section_units.h"

/* Owned by one session's retention. A successful write keeps the cuts
 * and each unit's encoded bytes. The last cut is the source length. */
typedef struct litryn_snapshot_source
{
    litryn_u64 revision;
    size_t *cuts;
    litryn_section_unit **units;
    size_t count;
} litryn_snapshot_source;

/* Emit a cut per unit and a final end. A borrowed unit at that index
 * supplies the exact bytes, NULL means the writer must encode them.
 * Both initialized output vectors belong to the caller even on failure. */
litryn_result litryn_snapshot_source_cuts(const litryn_snapshot_source *last,
                                          const litryn_document_change *change, litryn_u64 revision,
                                          const unsigned char *source, size_t length,
                                          litryn_vector *cuts, litryn_vector *units);

/* Keep the encoded units for the next publication. Only fresh chunks
 * name byte ranges in html. Failure leaves last and made untouched. */
void litryn_snapshot_source_keep(litryn_allocator a, litryn_snapshot_source *last,
                                 litryn_u64 revision, const size_t *cuts,
                                 litryn_section_unit *const *kept, size_t count,
                                 const litryn_vector *fresh, const litryn_vector *html,
                                 litryn_vector *made);
void litryn_snapshot_source_drop(litryn_allocator a, litryn_snapshot_source *source);
#endif
