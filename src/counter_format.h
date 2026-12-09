#ifndef LITRYN_COUNTER_FORMAT_H
#define LITRYN_COUNTER_FORMAT_H
#include <stdbool.h>
#include <stddef.h>

/* Counter numbering (LANGUAGE §8), a leaf every reader of `numbering:` shares: the semantic
 * index, the publishing graph and Content construction. */

/* A counter's `numbering:` (LANGUAGE §8): a style, or a format, the label itself, with `{n}` (or
 * `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}`), `{1}`...`{6}` the heading numbers, `{p}` the
 * parent item's label, `{tab}` a tab, and `{{` and `}}` a literal brace. */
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
/* The placeholder at `at` (its `{`, or the first `}` of `}}`): its length, and what it names,
 * 'n' with a style, '1'...'6', 'p', 't' for `{tab}`, or '{' and '}' for a literal brace; zero
 * when it is none. */
size_t litryn_counter_placeholder(const char *bytes, size_t length, size_t at, char *what,
                                  unsigned char *style);

/* What a format may hold besides its text, by the element it numbers (LANGUAGE §8): `{n}` and
 * the literal braces everywhere; `{1}`...`{6}` and `{tab}` in an element's label; `{p}` in a
 * list's. A page's format takes none of these: only text before one `{n}`. */
#define LITRYN_COUNTER_TAKES_HEADINGS 1u
#define LITRYN_COUNTER_TAKES_TAB 2u
#define LITRYN_COUNTER_TAKES_PARENT 4u
#define LITRYN_COUNTER_TAKES_ELEMENT (LITRYN_COUNTER_TAKES_HEADINGS | LITRYN_COUNTER_TAKES_TAB)
#define LITRYN_COUNTER_TAKES_LIST (LITRYN_COUNTER_TAKES_ELEMENT | LITRYN_COUNTER_TAKES_PARENT)

/* The first fault of a format taking `takes`: its offset and *fault its length, a `{` opening
 * no placeholder this format takes (to its `}`, or the format's end when none closes it), a
 * `}` that is not `}}`, or a control byte; `length` when there is none. */
size_t litryn_counter_format_fault(const char *bytes, size_t length, unsigned takes, size_t *fault);

/* A page's format (LANGUAGE §7): its text, `{{` and `}}` a brace, then one `{n}` (or `{n:i}`,
 * `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}`) last, exactly a PDF page label. Its number's style, its
 * text's bytes with each brace written once copied to `prefix` (room for `length` bytes, or NULL)
 * and their count in *prefix_length; LITRYN_COUNTER_UNSET with the first fault at *fault, its
 * length in *fault_length, as litryn_counter_format_fault finds one. */
/* A caption's `label-separator:` (LANGUAGE §8), the text between its label and its text: at most
 * LITRYN_COUNTER_SEPARATOR_MAX bytes, none a control byte; ". " without one, as in "Figure 3.
 * The river". */
#define LITRYN_COUNTER_SEPARATOR_MAX 15u
#define LITRYN_COUNTER_SEPARATOR_DEFAULT ". "
bool litryn_counter_separator_valid(const char *bytes, size_t length);

unsigned char litryn_counter_page_format(const char *bytes, size_t length, char *prefix,
                                         size_t *prefix_length, size_t *fault,
                                         size_t *fault_length);
#endif
