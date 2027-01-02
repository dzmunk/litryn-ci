#ifndef LITRYN_PARSER_CURSOR_H
#define LITRYN_PARSER_CURSOR_H

#include "source_cursor.h"

/* Parse-local source cursor. Copies provide bounded lookahead/restore without
 * allocating or retaining source-node identity beyond the parse operation. */
typedef struct litryn_parser_cursor
{
    litryn_source_cursor source;
    /* The current piece's unread bytes, borrowed until the next seek or piece.
     * The parse and every lookahead copy end before the source may change. */
    const unsigned char *bytes;
    size_t available;
    size_t length;
    size_t position;
    size_t line_start;
    size_t indentation;
    bool line_prefix;
    bool code; /* Parser-set context: the root, options and bodies of parts are code, not text. */
    bool row;  /* Parser-set context: directly in a \\row's body, where a `|` ends a cell. */
    unsigned char previous;
} litryn_parser_cursor;

litryn_result litryn_parser_cursor_init(const litryn_source *source, litryn_u64 revision,
                                        litryn_parser_cursor *out_cursor);
litryn_result litryn_parser_cursor_seek(litryn_parser_cursor *cursor, size_t position);
/* Reads the cursor's line from its beginning up to the cursor again, by which its indentation is
 * known where a restart point does not say it. */
litryn_result litryn_parser_cursor_line(litryn_parser_cursor *cursor);
int litryn_parser_peek(const litryn_parser_cursor *cursor, size_t ahead);
void litryn_parser_advance(litryn_parser_cursor *cursor, size_t length);
/* Past the text from the cursor on, to the first byte that can begin anything else on a line: a
 * line ending or one of `\\ { } ] ^ _ | -`. */
void litryn_parser_text(litryn_parser_cursor *cursor);
bool litryn_parser_matches(litryn_parser_cursor cursor, const char *ascii);
size_t litryn_parser_newline(const litryn_parser_cursor *cursor);

/* Name continuation after a proved name start. Two adjacent hyphens end a name;
 * qualification dots are caller-owned. */
bool litryn_parser_name_continues(int byte, int following);

/* In code (the root, option lists and bodies of parts, litryn_command_holds_parts) -- opens a
 * comment anywhere.
 * In text it opens one only as the first non-horizontal text of a physical line
 * and only when a space, tab, line ending or end of input follows; any other --
 * in text is ordinary punctuation. Every comment ends with its line
 * (LANGUAGE §2: there are no long comments). */
bool litryn_parser_comment_opens(litryn_parser_cursor cursor);

/* Whether two hyphens that are the first text of a line open a comment before `byte`, negative at
 * the end of input. */
bool litryn_parser_comment_before(int byte);

/* Consume a -- document comment through the end of its line; caller first
 * proves its opener. The line ending is not consumed. */
void litryn_parser_comment(litryn_parser_cursor *cursor);
void litryn_parser_comment_stream(void *state, int (*peek)(void *, size_t),
                                  void (*advance)(void *, size_t));

#endif
