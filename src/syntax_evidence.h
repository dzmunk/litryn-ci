#ifndef LITRYN_SYNTAX_EVIDENCE_H
#define LITRYN_SYNTAX_EVIDENCE_H

#include "litryn/syntax.h"
#include "litryn/vector.h"

/* Owned transition evidence. Readers borrow it only while its exact syntax
 * publication and source transition remain current; no old tree is retained. */
typedef struct litryn_syntax_evidence litryn_syntax_evidence;

litryn_result litryn_syntax_tree_update_evidenced(litryn_syntax_tree *tree,
                                                  const litryn_source *source,
                                                  const litryn_token_stream *tokens,
                                                  const litryn_text_transition *transition,
                                                  litryn_syntax_evidence **out_evidence);
void litryn_syntax_evidence_destroy(litryn_syntax_evidence *evidence);
litryn_result litryn_syntax_evidence_validate(const litryn_syntax_evidence *evidence,
                                              const litryn_syntax_tree *tree,
                                              const litryn_text_transition *transition);
/* What of the source was read again, into `out` in place of what it holds: litryn_edit_range, in
 * order and apart, over the bytes before; all of them where the tree was made whole. A node that
 * begins outside them is the one it was but for where it stands, and so are the nodes it is in,
 * each of the name it had. */
litryn_result litryn_syntax_evidence_reread(const litryn_syntax_evidence *evidence,
                                            litryn_vector *out);

#endif
