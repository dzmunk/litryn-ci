#ifndef LITRYN_PARSER_RESTART_H
#define LITRYN_PARSER_RESTART_H

#include "syntax_internal.h"

/* Where a parse that an edit makes necessary begins, read from the last tree alone. Parsing the
 * replacement and proving that what follows stays as it was belong to the parser.
 *
 * A body is a Content node, or the source: its children are read one content child at a time (a
 * paragraph, a blank line, a construct on lines of its own), and a restart point stands at each.
 * In a body whose paragraphs have no node of their own (`\\block`, `\\quote`, `\\format`) a
 * paragraph's records are the body's children, and a child of it ends wherever a command, maths or
 * a script begins: the point is the first record's.
 *
 * A paragraph with a node of its own, in any other body, is read whole, but one of its children is
 * a restart point too wherever a command, maths or a script begins: there an edit elsewhere in it
 * takes over what stands (litryn_parser_run_end), so that a long paragraph is not read again.
 *
 * The body of a mark (`\\strong`, a script) is no node: it is read with the mark, its children
 * those of a body without paragraphs of its own, and but for the first of them restart points as a
 * paragraph's are. */
size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e);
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
/* Where children of `body`, or of a paragraph or a mark, that stand as they stood end, the first
 * change after them being at byte `change` (SIZE_MAX for none): at the one a parse for it begins
 * at, or, where the body ends before it, at the last. LITRYN_SYNTAX_NONE where it has no such
 * child. */
size_t litryn_parser_run_end(const litryn_syntax_tree *t, size_t body, size_t change);

#endif
