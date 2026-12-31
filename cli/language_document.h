#ifndef LITRYN_LANGUAGE_DOCUMENT_H
#define LITRYN_LANGUAGE_DOCUMENT_H
#include "authored_update.h"
#include "edit_map.h"
#include "line_index.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"

/* A text an editor has open, kept by its edits: its bytes, all that is read from them alone, and
 * where its lines begin. */
typedef struct litryn_language_document
{
    litryn_allocator allocator;
    litryn_source *source;
    litryn_token_stream *tokens;
    /* NULL, as all below, while there was no memory for them: the next edit makes them again. */
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* Its source alone, lowered under LITRYN_LANGUAGE_SOURCE. */
    litryn_authored_sidecar *sidecar;
    litryn_line_index lines;
    litryn_vector changes;         /* litryn_text_change: `edited`'s. */
    litryn_text_transition edited; /* What the last edit was, */
    litryn_vector reread;          /* litryn_edit_range: and what of the text before it the syntax
                                    * was read again from (litryn_syntax_evidence_reread). */
} litryn_language_document;

#define LITRYN_LANGUAGE_SOURCE ((litryn_source_id){11103})

/* A failure leaves nothing to close. */
litryn_result litryn_language_document_open(litryn_allocator, const void *bytes, size_t length,
                                            litryn_language_document *out);
void litryn_language_document_close(litryn_language_document *);
/* Makes the edits, of the text as it stands, as one (litryn_source_apply). When it fails with
 * `*made` false the text is as it was. */
litryn_result litryn_language_document_edit(litryn_language_document *, const litryn_source_edit *,
                                            size_t count, bool *made);
#endif
