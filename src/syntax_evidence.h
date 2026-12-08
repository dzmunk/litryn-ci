#ifndef LITRYN_SYNTAX_EVIDENCE_H
#define LITRYN_SYNTAX_EVIDENCE_H

#include "litryn/syntax.h"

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

#endif
