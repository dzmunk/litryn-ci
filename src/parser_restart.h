#ifndef LITRYN_PARSER_RESTART_H
#define LITRYN_PARSER_RESTART_H

#include "syntax_internal.h"

/* Restart selection reads the last tree only. Parsing the replacement
 * and certifying convergence with the unchanged suffix belong to the parser. */
size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e);
bool litryn_parser_successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry,
                                               size_t position);
size_t litryn_parser_island_start(const litryn_syntax_tree *t, size_t first, size_t end);
size_t litryn_parser_content_island_start(const litryn_syntax_tree *tree, size_t owner,
                                          size_t start, size_t end);
bool litryn_parser_node_has_diagnostic(const litryn_syntax_tree *tree, size_t entry);
bool litryn_parser_can_update_content_islands(const litryn_syntax_tree *tree,
                                              const litryn_text_transition *transition,
                                              size_t *out_owner);

#endif
