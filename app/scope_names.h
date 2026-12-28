#ifndef LITRYN_SCOPE_NAMES_H
#define LITRYN_SCOPE_NAMES_H
#include "close_name.h"
#include <stdbool.h>
#include <stddef.h>

struct litryn_value_row;

/* The names in scope from which `litryn compile` suggests a close one for a name that names
 * nothing (LANGUAGE "Problems and their stand-ins"), as the editor's Problems list does
 * (apps/editor/src/edits/problem_fixes.ts): only names the document can use now. */
typedef enum litryn_scope_kind
{
    LITRYN_SCOPE_NONE,
    LITRYN_SCOPE_COMMAND, /* A call to no command (2005, 3036). */
    LITRYN_SCOPE_OPTION,  /* An option its command does not take (3018). */
    LITRYN_SCOPE_STYLE,   /* A style no `\style` declares (3170). */
    LITRYN_SCOPE_VALUE,   /* A name no `\let` declares (3029). */
    LITRYN_SCOPE_PAINT,   /* A paint option's value that is a name naming no paint (3035). */
    LITRYN_SCOPE_MATH     /* A name maths has not (3150). */
} litryn_scope_kind;

/* The kind of name a problem of `code` names nothing by (protocol/problems.txt); NONE for any
 * other problem. */
litryn_scope_kind litryn_scope_kind_of(unsigned code);

/* The name written at bytes[start ..]: a command's or maths name after its backslash, any other
 * name where it starts; for a paint, a bare name as the whole value of `color:`, `fill:`,
 * `stroke:`, `paint:` or a `…-color:` option. False when none is written there. */
bool litryn_scope_written(litryn_scope_kind kind, const unsigned char *bytes, size_t length,
                          size_t start, size_t *from, size_t *to);

/* The command whose option group holds bytes[start]: its name, bytes[*from, *to), after its
 * backslash; false when `start` stands in no `\\name(...)`. */
bool litryn_scope_option_owner(const unsigned char *bytes, size_t length, size_t start,
                               size_t *from, size_t *to);

/* The built-in commands other than bytes[owner, owner + owner_length) that take the option
 * name[0 .. length), in byte order: how many, the first `capacity` of them in `out`. */
size_t litryn_scope_option_takers(const unsigned char *name, size_t length,
                                  const unsigned char *owner, size_t owner_length, const char **out,
                                  size_t capacity);

/* The bytes a note of litryn_scope_option_takes needs, its NUL with them: the value matrix's
 * longest Expected and the two names before it (tests/test_value_matrix.c checks every row). */
#define LITRYN_SCOPE_NOTE_BYTES 1024

/* What the option whose value is written at bytes[start] takes, said into `note` as "`space-before`
 * takes a nonnegative Length, …" (or "`min` in `word-spacing` takes …" for a record's field): the
 * Expected of the row its built-in command reads it by (litryn_command_option), as the editor's
 * Problems list says it. False when the value is written as no `name:` option such a command
 * takes. */
bool litryn_scope_option_takes(const unsigned char *bytes, size_t length, size_t start, char *note,
                               size_t capacity);
/* The same of the option whose row is known. */
void litryn_scope_row_takes(const struct litryn_value_row *row, char *note, size_t capacity);

/* Offers `search` the names in scope that the language and the document's own text give for a
 * name of `kind` written at `start`: every built-in command; the options of the built-in command
 * whose parentheses hold `start` (src/value_matrix.h); each style a `\style` declares; each
 * shared value a `\let` declares, and for a paint those and the built-in colours.
 * The commands a `\command` declares, in the document or a library, and
 * their inputs, and the maths names, the caller offers. */
void litryn_scope_offer(litryn_close_name *search, litryn_scope_kind kind,
                        const unsigned char *bytes, size_t length, size_t start);

#endif
