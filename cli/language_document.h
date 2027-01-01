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
    /* Its source alone, lowered under LITRYN_LANGUAGE_SOURCE; it may carry a book's other files
     * (litryn_library_book.own), which it says nothing of. */
    litryn_authored_result *authored;
    size_t carried; /* How often another took its place that says the same. */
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
/* Takes `own`, the text's result as a book it is in left it, in the place of `authored`. */
void litryn_language_document_carry(litryn_language_document *, litryn_authored_result *own);
#endif
