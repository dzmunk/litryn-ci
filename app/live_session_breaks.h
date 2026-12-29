/* Paragraph breaks in text typed or pasted at once (EDITING "Pasted text"). The text is planned as
 * any is, a break the character U+2029 in it; what Enter over each of them makes is then planned
 * with it, before any of it is made: one edit of the source, in one transaction. */
#ifndef LITRYN_LIVE_SESSION_BREAKS_H
#define LITRYN_LIVE_SESSION_BREAKS_H

#include "live_session_internal.h"

/* Where the first break in the text at `at` or after it stands, `length` for none. */
size_t litryn_live_break_next(const unsigned char *text, size_t length, size_t at);

/* Copy the text into a new vector. In prose, coalesce breaks separated by spaces or tabs and
 * drop trailing blanks before each break. With lines, keep every blank and write a line feed
 * for each break. */
litryn_result litryn_live_breaks_copy(litryn_allocator, const unsigned char *text, size_t length,
                                      bool lines, litryn_vector *out);

/* Read the indentation and ending of the line where an edit leaves the caret. */
void litryn_live_post_line(litryn_live_session *);

/* Position the caret after text ending in a break. */
void litryn_live_past_break(litryn_live_session *);

/* The edits that type `text`, ending it at *post, and what Enter over each of its breaks makes, as
 * the one edit *whole, its insert in `bytes`, which it makes, and the caret *post after both.
 * INVALID_ARGUMENT where a break parts nothing. */
litryn_result litryn_live_breaks_part(litryn_live_session *, const unsigned char *text,
                                      size_t length, const litryn_source_edit *edits, size_t count,
                                      litryn_authored_edit_post_selection *post,
                                      litryn_vector *bytes, litryn_source_edit *whole);

#endif
