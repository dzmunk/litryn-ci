#ifndef LITRYN_SOURCE_EXCERPT_H
#define LITRYN_SOURCE_EXCERPT_H
#include <stddef.h>
#include <stdio.h>

/* A located problem's source line as `litryn compile` shows it under the message: the line of
 * bytes[0 .. length) holding `start`, numbered `line`, and under it a caret at `start` and tildes
 * along the rest of [start, end) on that line. Lines end at LF, CR or CRLF. The marks line up
 * however the line is written: a tab is kept in both lines, a character takes its display width
 * (two for a wide one, none for a combining mark), and a byte that is not UTF-8, or a control
 * character, shows as U+FFFD, one column wide. A long line shows 120 bytes before `start` and 240
 * from it, an ellipsis where it is cut. Columns in the message itself count bytes. */
void litryn_source_excerpt(FILE *out, const unsigned char *bytes, size_t length, size_t line,
                           size_t start, size_t end);
#endif
