#ifndef LITRYN_PARSER_RESTART_H
#define LITRYN_PARSER_RESTART_H

#include "syntax_internal.h"

/* Where a parse that an edit makes necessary begins, read from the last tree alone. Parsing the
 * replacement and proving that what follows stays as it was belong to the parser.
 *
 * A body is a Content node, or the source: its children are read one content child at a time (a
 * paragraph, a blank line, a construct on lines of its own), and a restart point stands at each.
 * In a body whose paragraphs have no node of their own (`\\block`, `\\quote`) a paragraph's records
 * are the body's children, and the point is the first one's. A body of one paragraph has none. */
size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e);
/* The first record of the content child that `entry` is a part of; LITRYN_SYNTAX_NONE for a
 * delimiter and for a child of anything else. */
size_t litryn_parser_content_child(const litryn_syntax_tree *t, size_t entry);
/* Whether what follows `entry`, or a record it stands in, was read by looking ahead from
 * `position` or before it. */
bool litryn_parser_successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry,
                                               size_t position);
/* The innermost body that holds the bytes [start, end) between its delimiters, and the one round
 * a body; the source is entry 0. */
size_t litryn_parser_body_around(const litryn_syntax_tree *t, size_t start, size_t end);
size_t litryn_parser_body_outside(const litryn_syntax_tree *t, size_t body);
/* The content child of `body` where a parse for a change at `start`, between its delimiters,
 * begins: the first whose reading the change may alter; LITRYN_SYNTAX_NONE where the body has no
 * such place, as an empty one. */
size_t litryn_parser_island_start(const litryn_syntax_tree *t, size_t body, size_t start);

#endif
