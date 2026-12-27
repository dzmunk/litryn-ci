#ifndef LITRYN_MATH_PARSE_H
#define LITRYN_MATH_PARSE_H
#include "litryn/allocator.h"
#include "litryn/types.h"

/* Maths notation (LANGUAGE §12 "Maths"): the exact payload of `\( … \)` or an `\equation`'s
 * body read as the closed TeX subset into an atom tree, without executing anything. Every node
 * keeps its payload byte range, so every refusal is located inside the maths. A leaf on the
 * caller's allocator: the publishing graph refuses where the maths stands, and shaping lays the
 * tree out (math_layout.h). */

#define LITRYN_MATH_NONE SIZE_MAX
/* Groups, scripts and arguments nest at most this deep; deeper is refused where it opens. A formula
 * this deep compiles whole in under 256 KiB of stack (test litryn.stack_math-48; docs/VALIDATION.md
 * "Stack"). */
#define LITRYN_MATH_DEPTH 48u

/* TeX's atom classes (The TeXbook, chapter 17), which choose the space between atoms. */
typedef enum litryn_math_class
{
    LITRYN_MATH_ORD = 0,
    LITRYN_MATH_OP,
    LITRYN_MATH_BIN,
    LITRYN_MATH_REL,
    LITRYN_MATH_OPEN,
    LITRYN_MATH_CLOSE,
    LITRYN_MATH_PUNCT,
    LITRYN_MATH_INNER
} litryn_math_class;

typedef enum litryn_math_kind
{
    /* A list of atoms: the payload, a `{…}` group, an argument, a matrix cell. items. */
    LITRYN_MATH_LIST = 0,
    /* One character, already the code point it is set as (math italic, bold, upright). */
    LITRYN_MATH_CHAR,
    /* `\text{…}` or a named operator's letters: upright characters of the maths face, its bytes
     * the payload range [text_start, text_start + text_length), spaces kept. */
    LITRYN_MATH_TEXT,
    /* A nucleus with a superscript and a subscript, each LITRYN_MATH_NONE when absent. */
    LITRYN_MATH_SCRIPTS,
    /* `\frac{a}{b}` (a rule) or `\binom{a}{b}` (no rule, in parentheses): a[0] over a[1]. */
    LITRYN_MATH_FRACTION,
    /* `\sqrt[n]{x}`: a[0] the radicand, a[1] the degree or NONE. */
    LITRYN_MATH_RADICAL,
    /* A large operator (`\sum`, `\prod`, `\int`, …): its character; `limits` above and below in
     * display style. A named operator with limits (`\lim`, `\max`) is a TEXT with OP class. */
    LITRYN_MATH_LARGE,
    /* An accent over a[0]: `codepoint` the combining accent. */
    LITRYN_MATH_ACCENT,
    /* `\left` … `\right`: a[0] the list between, `codepoint` the left delimiter and `right` the
     * right one, zero for `.` (none). */
    LITRYN_MATH_FENCED,
    /* `pmatrix` or `bmatrix`: rows of cells, a[0] a LIST of rows, each a LIST of cell LISTs;
     * `codepoint` and `right` its delimiters. */
    LITRYN_MATH_MATRIX,
    /* A space in mu (1/18 em): `\,` 3, `\:` 4, `\;` 5, `\!` -3, `\quad` 18, `\qquad` 36, and an
     * ordinary space for `\ ` and `~` (amount 0: the face's own space). */
    LITRYN_MATH_SPACE,
    /* In an `\equation`'s top level only: `&` aligns its lines, `\\` breaks them. */
    LITRYN_MATH_ALIGN,
    LITRYN_MATH_NEWLINE
} litryn_math_kind;

typedef struct litryn_math_node
{
    litryn_math_kind kind;
    litryn_math_class atom; /* The class it takes among its siblings. */
    size_t start, length;   /* Payload bytes it was written as. */
    litryn_u32 codepoint, right;
    size_t a[2];                    /* Its parts (see the kinds), LITRYN_MATH_NONE when absent. */
    size_t sup, sub;                /* SCRIPTS: the nucleus is a[0]. */
    size_t first, count;            /* LIST: its atoms, items[first .. first + count). */
    size_t text_start, text_length; /* TEXT. */
    int mu;                         /* SPACE. */
    bool limits;                    /* LARGE, or an OP-class TEXT: limits in display style. */
    bool always_limits;             /* `\limits` follows it: limits in a line too. */
    bool binom;                     /* FRACTION: `\binom`. */
} litryn_math_node;

typedef enum litryn_math_problem
{
    LITRYN_MATH_PARSED = 0,
    /* A name maths does not have, or an environment other than pmatrix or bmatrix (3150). */
    LITRYN_MATH_UNKNOWN_NAME,
    /* A missing or unbalanced argument or brace, a lone `\left`, `\right` or `\end`, or a second
     * superscript or subscript (3151). */
    LITRYN_MATH_MALFORMED,
    /* `&` or `\\` outside an `\equation` and a matrix (3152). */
    LITRYN_MATH_ALIGNMENT,
    /* A group, script or argument nested past LITRYN_MATH_DEPTH, where it opens (3202). */
    LITRYN_MATH_NESTED,
    /* Bytes that are not text, the first run of them, wherever they are (3380). */
    LITRYN_MATH_NOT_TEXT
} litryn_math_problem;

typedef struct litryn_math_tree
{
    litryn_allocator allocator;
    litryn_math_node *nodes;
    size_t node_count;
    size_t *items;
    size_t item_count;
    size_t root; /* The payload's LIST. */
} litryn_math_tree;

typedef struct litryn_math_parse_report
{
    litryn_math_problem problem;
    size_t start, length; /* The refused payload bytes. */
    const char *message;  /* Static, for the diagnostic. */
} litryn_math_parse_report;

/* The classes the atoms of a list take among each other (The TeXbook, Appendix G, rules 5 and
 * 6): out[i] for each of items[0 .. count) of `tree` that is no LITRYN_MATH_SPACE (a space's is
 * left as it is). A binary operator with nothing binary-able before it is ordinary, and so is one
 * before a relation, a closing or punctuation, or ending the list. `lead`: the list follows an
 * atom (an alignment's later cell), as if an ordinary atom stood before it. */
void litryn_math_classes(const litryn_math_tree *, const size_t *items, size_t count, bool lead,
                         litryn_math_class *out);

/* Where inline maths may break across lines, as TeX breaks it (tex.web: mlist_to_hlist's "Append
 * any new_hlist entries for q, and any appropriate penalties", with mlist_penalties, which
 * after_math's "Finish math in text" sets in a paragraph; plain.tex's \\relpenalty=500 and
 * \\binoppenalty=700): after a binary operator or a relation of its outermost list, as rules 5
 * and 6 leave them, when the item after it is no relation and some atom follows it (TeX also
 * breaks where only spaces follow; Litryn makes no empty piece). Never in a group, script,
 * fraction, radical, fence or matrix (each set as a list of its own by clean_box, which clears
 * mlist_penalties), never in display maths. The space after the operator ends its line, discarded
 * there, and the operator is not repeated. */
#define LITRYN_MATH_REL_PENALTY 500u
#define LITRYN_MATH_BIN_PENALTY 700u

typedef struct litryn_math_break
{
    size_t item;        /* Its operator's index in the outermost list (the root's items). */
    litryn_u32 penalty; /* LITRYN_MATH_REL_PENALTY or LITRYN_MATH_BIN_PENALTY. */
} litryn_math_break;

/* The breaks of a parsed inline formula, in order: *count of them, and out[0 .. *count) when out
 * is not NULL (as many as a call with NULL counted). None for `display`. */
litryn_result litryn_math_breaks(litryn_allocator, const litryn_math_tree *, bool display,
                                 litryn_math_break *out, size_t *count);

/* Parses payload[0 .. length), `display` for an `\equation` (where `&` and `\\` stand at the top
 * level). A refusal fills *report and leaves *out empty, returning LITRYN_OK; only an operational
 * failure (memory) returns an error. *out is zeroed first; destroy it after a parse. */
litryn_result litryn_math_parse(litryn_allocator, const unsigned char *payload, size_t length,
                                bool display, litryn_math_tree *out,
                                litryn_math_parse_report *report);
void litryn_math_tree_destroy(litryn_math_tree *);

/* The maths name closest to name[0 .. length) (written without its backslash), as close_name.h
 * finds one; NULL when no name is close or `name` is one. */
const char *litryn_math_close_name(const unsigned char *name, size_t length);

#endif
