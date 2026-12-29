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
    size_t at, turn; /* The next one's place, and which of the command's lists it is in. */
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

/* Which commands may stand where the caret does, in a body or at the root. */
litryn_result litryn_language_standing(const litryn_language_view *, const litryn_language_place *,
                                       litryn_command_place *out);
/* The declared artwork, or the command, whose inputs are names at the caret; none for none. */
litryn_result litryn_language_inside(const litryn_language_view *, const litryn_language_place *,
                                     litryn_language_command *out);

/* The input of that one called as the word at the caret is spelled; NULL for none. */
litryn_result litryn_language_input_at(const litryn_language_view *, const litryn_language_place *,
                                       const litryn_value_row **out);
/* Of the names the view has, those spelled as that word is, as `row` takes one, or any for NULL:
 * the first of them, NULL for none. */
litryn_result litryn_language_name_at(const litryn_language_view *, const litryn_language_place *,
                                      const litryn_value_row *row,
                                      const litryn_language_name **out);

/* The view with what its document declares (litryn_language_host.names). */
litryn_result litryn_language_with_names(const litryn_language_view *, litryn_language_view *out);

/* What a name names, in a word for whoever reads of it. */
const char *litryn_language_said(const litryn_language_name *);
/* What an option takes and what it is when it is left out, as part of a JSON string, its marks
 * those of Markdown where `marked`. */
void litryn_language_put_row(litryn_json_writer *, const litryn_value_row *, bool marked);
/* A text of the language's tables, whose code stands between backticks, so too. */
void litryn_language_put_text(litryn_json_writer *, const char *text, size_t length, bool marked);
#endif
