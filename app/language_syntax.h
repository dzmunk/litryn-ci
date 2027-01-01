#ifndef LITRYN_LANGUAGE_SYNTAX_H
#define LITRYN_LANGUAGE_SYNTAX_H
#include "command_names.h"
#include "held_text.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include <stdbool.h>
#include <stddef.h>

/* The calls of a text, read from its syntax tree as they are written. */

/* Bytes of the text; none when `length` is zero. */
typedef struct litryn_language_bytes
{
    size_t start, length;
} litryn_language_bytes;

typedef struct litryn_language_call
{
    size_t node;
    litryn_language_bytes whole, name; /* The name without its backslash. */
    size_t arguments, body; /* The nodes of its option list and its body, or LITRYN_SYNTAX_NONE. */
    bool script;            /* It is a text raised or lowered, `^{…}` (litryn_language_place). */
} litryn_language_call;

/* The first child of a node and the one after another: LITRYN_SYNTAX_NONE for none, and of none. */
size_t litryn_language_child(const litryn_syntax_tree *, size_t node);
size_t litryn_language_after(const litryn_syntax_tree *, size_t node);
/* The call that `node` is; false when it is none. */
bool litryn_language_call_of(const litryn_syntax_tree *, size_t node, litryn_language_call *out);
/* The call whose bytes begin at `start`; false for none. */
bool litryn_language_call_from(const litryn_syntax_tree *, size_t start, litryn_language_call *out);
/* Whether its options and its body end where they are to, and not with the text. */
bool litryn_language_closed(const litryn_syntax_tree *, const litryn_language_call *);

/* The calls directly in a body or at the root, those of its paragraphs with them. */
typedef struct litryn_language_calls
{
    const litryn_syntax_tree *syntax;
    size_t child, held; /* The next child of the body, and the next one of its paragraph's. */
    size_t end;         /* None is theirs that begins here or behind it. */
} litryn_language_calls;

litryn_language_calls litryn_language_calls_in(const litryn_syntax_tree *, size_t owner);
/* Those of a stretch of it that begins where a paragraph or a call in it does. */
litryn_language_calls litryn_language_calls_within(const litryn_syntax_tree *, size_t owner,
                                                   litryn_language_bytes stretch);
bool litryn_language_next_call(litryn_language_calls *, litryn_language_call *out);
/* The name an entry of an option list gives its value: no bytes for one without. */
litryn_language_bytes litryn_language_label(const litryn_syntax_tree *, size_t entry);
/* The entry called `name` in an option list, or in a record in one, but for one whose name begins
 * at byte `but`: LITRYN_SYNTAX_NONE for none. */
size_t litryn_language_entry(const litryn_source *, const litryn_syntax_tree *, size_t list,
                             const char *name, size_t but);
/* The node of the value an entry gives its name; LITRYN_SYNTAX_NONE for none, and of none. */
size_t litryn_language_given(const litryn_syntax_tree *, size_t entry);
/* The value of a call's option `name`, its quotes with it; NULL: of its subject, written first
 * without a name or under the subject's own (LANGUAGE §2). No bytes when it is not written. */
litryn_language_bytes litryn_language_value(const litryn_source *, const litryn_syntax_tree *,
                                            const litryn_language_call *, const char *name);
/* The layers a call lists, `\document(layers: [front, back])`, one after another: `*at` is
 * LITRYN_SYNTAX_NONE before the first. False when there is none more. */
bool litryn_language_next_layer(const litryn_source *, const litryn_syntax_tree *,
                                const litryn_language_call *, size_t *at,
                                litryn_language_bytes *out);
/* A string without its quotes, and any other value as it is. */
litryn_language_bytes litryn_language_unquoted(const litryn_source *, litryn_language_bytes value);
/* The built-in command those bytes of the text name; NULL for none. */
const litryn_built_in_command *litryn_language_built_in(const litryn_source *,
                                                        litryn_language_bytes name);
/* The path in the string that names a file at the root of a text, `\include("one.litryn")` or
 * `\use(house, file: "house.litryn")`, and which of the two it is; no bytes for any other call. */
litryn_language_bytes litryn_language_path_named(const litryn_source *, const litryn_syntax_tree *,
                                                 const litryn_language_call *, bool *include);
/* `bytes` of the text onto the end of `out`. */
litryn_result litryn_language_spell(const litryn_source *, litryn_language_bytes,
                                    litryn_spelling *out);
/* Whether `bytes` of the text spell `word`. */
bool litryn_language_spells(const litryn_source *, litryn_language_bytes, const char *word);
/* Whether a colon follows them, so that they are an option's name. */
bool litryn_language_labelled(const litryn_source *, litryn_language_bytes);
#endif
