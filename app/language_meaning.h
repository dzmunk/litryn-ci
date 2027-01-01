#ifndef LITRYN_LANGUAGE_MEANING_H
#define LITRYN_LANGUAGE_MEANING_H
#include "language_place.h"
#include "language_service.h"

/* What the names at a place of a text are: the commands, options and words the language has, and
 * what the text's document declares. */

/* A command as it is called: a built-in one, or one of the document's, of the list it is in; none
 * of them for a name that calls nothing. */
typedef struct litryn_language_command
{
    const litryn_built_in_command *built_in;
    const litryn_language_names *names;
    const litryn_language_name *declared;
    bool valued; /* The call is an option's value, where a built-in one takes other options. */
} litryn_language_command;

/* What the document's lists say of a name, one after another, as it is now before as it was. */
typedef struct litryn_language_search
{
    size_t list, next;                  /* Zero at first. */
    const litryn_language_names *names; /* The list the last one found is in. */
} litryn_language_search;

/* The next one spelled so; NULL after the last. */
const litryn_language_name *litryn_language_next_named(const litryn_language_view *,
                                                       const char *name, litryn_language_search *);

/* The next name of the lists, each spelling of a thing once: one that a list before its own has too
 * is passed over. Both count from zero: the lists, and the names in one. NULL after the last. */
const litryn_language_name *litryn_language_each_name(const litryn_language_view *, size_t *list,
                                                      size_t *at);

/* The command spelled by these bytes of the text. */
litryn_result litryn_language_command_named(const litryn_language_view *,
                                            litryn_language_bytes name,
                                            litryn_language_command *out);
/* The one in whose option list the caret stands. */
litryn_result litryn_language_command_at(const litryn_language_view *,
                                         const litryn_language_place *,
                                         litryn_language_command *out);

/* The option its first value is of without the name, "" where it has none. */
const char *litryn_language_subject(litryn_language_command);

/* The options a command takes, one after another: its own before those it shares with others, a
 * record's parts among them (`margin.top`). */
typedef struct litryn_language_options
{
    litryn_language_command command;
    size_t input;                /* The next of the inputs it declares. */
    litryn_command_options rows; /* Its rows after them, their `command` NULL until then. */
} litryn_language_options;

const litryn_value_row *litryn_language_next_option(litryn_language_options *);
/* The one called `option`, a record's part after a dot (litryn_language_place.option); NULL when it
 * takes none. */
const litryn_value_row *litryn_language_option_at(litryn_language_command, const char *option);
/* What its value may be: that row, but for the edges of a record that is given a name, which may be
 * lengths or lines, what any name may be given. */
const litryn_value_row *litryn_language_value_at(litryn_language_command, const char *option);
/* Whether the value of `row` can be the name of a thing of those kinds (litryn_language_name),
 * where the caret stands in it. */
bool litryn_language_takes(const litryn_language_place *, const litryn_value_row *row,
                           const char *thing, unsigned kinds);

/* Whether each option of a command is a name it gives. */
bool litryn_language_gives_names(litryn_language_command);
/* How much of `option` is the name that a value is given there, in a `\let` or, with `inputs`, as
 * an input's default; 0 where none is. */
size_t litryn_language_name_given(litryn_language_command, const char *option);
/* Whether `option` is an input, whose value may be its type: `angle` of `inputs: (turn: angle)`. */
bool litryn_language_typed(litryn_language_command, const char *option);
/* The types there are, one after another from `*at` 0; NULL after the last. */
const char *litryn_language_next_type(unsigned *at);

/* Which commands may stand where the caret does, in a body or at the root, by the calls round it;
 * with `beside`, but for those that stand there once and are there beside the caret's own: a
 * figure's picture, and its caption or a table's. */
litryn_result litryn_language_standing(const litryn_language_view *, const litryn_language_place *,
                                       bool beside, litryn_command_place *out);
/* The innermost of those calls whose body holds no command of `kind` (litryn_stands), NULL where
 * the body of each does. */
litryn_result litryn_language_refuser(const litryn_language_view *, const litryn_language_place *,
                                      unsigned kind, const litryn_language_call **out);
/* The call that declares the artwork in whose body the caret stands, or the command in whose
 * `value` or `subject`: there its inputs are names. False for none. */
bool litryn_language_declaring(const litryn_language_view *, const litryn_language_place *,
                               litryn_language_call *out);
/* That artwork, or that command; none for none. */
litryn_result litryn_language_inside(const litryn_language_view *, const litryn_language_place *,
                                     litryn_language_command *out);

/* Of the names the view has, those spelled as the word at the caret is, as `row` takes one, or any
 * for NULL: the first of them, NULL for none. */
litryn_result litryn_language_name_at(const litryn_language_view *, const litryn_language_place *,
                                      const litryn_value_row *row,
                                      const litryn_language_name **out);

/* The view with what its document declares (litryn_language_host.names). */
litryn_result litryn_language_with_names(const litryn_language_view *, litryn_language_view *out);

/* What the place of a request stands in. */
typedef struct litryn_language_caret
{
    litryn_language_view view; /* With what the document declares. */
    size_t at;                 /* The byte. */
    litryn_language_place place;
    litryn_language_command command; /* The one in whose option list it stands, */
    litryn_spelling option;          /* and the option there whose name or value it is in; "". */
    bool labelled;                   /* The word there is an option's name. */
} litryn_language_caret;

/* Reads what a byte stands in, or a request's position, for the caller to give back; a failure
 * leaves nothing to. */
litryn_result litryn_language_caret_at(const litryn_language_view *, size_t at,
                                       litryn_language_caret *out);
litryn_result litryn_language_caret_read(const litryn_language_view *, const litryn_json *,
                                         size_t params, litryn_language_caret *out);
void litryn_language_caret_release(litryn_language_caret *);
/* The option whose name or value it is in; NULL for none. */
const litryn_value_row *litryn_language_caret_row(const litryn_language_caret *);

/* What the word at a caret is: a command, a name the document declares or, with what it is called,
 * an option or an input of the declaration it stands in. */
typedef struct litryn_language_word
{
    litryn_language_command command;
    const litryn_language_name *name;
    const litryn_value_row *row;
    const char *option;
    bool input;
    bool own; /* It is one of the option's own words or a type, which go before a name. */
} litryn_language_word;

litryn_result litryn_language_caret_word(const litryn_language_caret *, litryn_language_word *out);

/* What a name names, in a word for whoever reads of it. */
const char *litryn_language_said(const litryn_language_name *);
/* What an option takes and what it is when it is left out, as part of a JSON string, its marks
 * those of Markdown where `marked`. */
void litryn_language_put_row(litryn_json_writer *, const litryn_value_row *, bool marked);
/* A text of the language's tables, whose code stands between backticks, so too. */
void litryn_language_put_text(litryn_json_writer *, const char *text, size_t length, bool marked);
#endif
