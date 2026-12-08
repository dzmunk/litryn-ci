#ifndef LITRYN_COUNTER_FORMAT_H
#define LITRYN_COUNTER_FORMAT_H
#include <stdbool.h>
#include <stddef.h>

/* Counter numbering (LANGUAGE §8), a leaf every reader of `numbering:` shares: the semantic
 * index, the publishing graph and Content construction. */

/* A counter's `numbering:` (LANGUAGE §8): a style, or a format, the label itself, with `{n}` (or
 * `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}`), `{1}`...`{6}` the heading numbers and `{p}` the
 * parent item's label. */
typedef enum litryn_counter_style
{
    LITRYN_COUNTER_UNSET,
    LITRYN_COUNTER_ARABIC,
    LITRYN_COUNTER_ROMAN,
    LITRYN_COUNTER_UPPER_ROMAN,
    LITRYN_COUNTER_ALPHA,
    LITRYN_COUNTER_UPPER_ALPHA,
    LITRYN_COUNTER_SYMBOLS,
    LITRYN_COUNTER_NONE /* The counter is off. */
} litryn_counter_style;

/* `reset-at: none` (LANGUAGE §8): the counter never restarts by itself. */
#define LITRYN_SEMANTIC_RESET_NONE 255u

typedef struct litryn_semantic_numbering
{
    unsigned char style; /* litryn_counter_style: of `{n}`, or the style named. */
    /* `reset-at:` (LANGUAGE §8): zero for the kind's own rule, 1 to 6 to restart at every
     * heading of that level or a lower one, LITRYN_SEMANTIC_RESET_NONE never. */
    unsigned char reset;
    /* A format's `length` bytes, however long (DEVELOPMENT "No artificial limits"), none of them
     * a control byte, so none NUL: held by the record's owner, in its own held text, for as long
     * as it holds the record (a record copied into another owner holds them again there). Zero
     * bytes, `format` NULL or "", for a style's name. */
    const char *format;
    size_t length;
} litryn_semantic_numbering;

/* Read `numbering:` written as a name (`string` false: arabic, roman, upper-roman, alpha,
 * upper-alpha, symbols, none) or a format string; false when it is neither. A format's record
 * points into `bytes`, which its reader holds again where the record is kept. */
bool litryn_semantic_numbering_read(const char *bytes, size_t length, bool string,
                                    litryn_semantic_numbering *out);
/* `value` in a counter style, NUL-terminated: letters and symbols repeat past their alphabet as a
 * PDF page label does (27 is `aa`, 7 is `**`); false when it does not fit. */
bool litryn_counter_text(unsigned style, unsigned value, char *out, size_t capacity);
/* The room litryn_counter_text needs for `value` in `style`, its NUL included: a roman numeral
 * takes a letter for each thousand and at most fifteen more; letters and symbols repeat once for
 * each turn of their alphabet, a symbol in at most three bytes. */
size_t litryn_counter_capacity(unsigned style, unsigned value);
/* The placeholder at `at` (its `{`): its length, and what it names, 'n' with a style, '1'...'6'
 * or 'p'; zero when it is none. */
size_t litryn_counter_placeholder(const char *bytes, size_t length, size_t at, char *what,
                                  unsigned char *style);
#endif
