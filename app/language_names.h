#ifndef LITRYN_LANGUAGE_NAMES_H
#define LITRYN_LANGUAGE_NAMES_H
#include "command_names.h"
#include "held_text.h"
#include "publishing.h"
#include "value_matrix.h"

/* The names a document declares, or a library by itself: what a caret in it can be offered, and
 * what a name written in it is. A list holds words alone and no places, so one made of a text as it
 * stood is of use while the text is edited and cannot be read as a whole. */

typedef struct litryn_language_name
{
    const char *name;  /* As it is written: `rust`, `house.rust`, a font's family, a layer. */
    const char *thing; /* What it names, a word of litryn_value_row.names, `string`, or "" for a
                        * command whose call gives no value. */
    unsigned kinds;    /* A number's: the litryn_value_kind it is of, as `1 << kind`. */
    const char *says;  /* What stands for it, as written, or a heading's words; "" for none. */
    /* How it is written: as a name alone, and as a call, `\\name`, which stands where these
     * stand, or for a value where it stands nowhere, and whose body holds this. */
    bool named, called;
    litryn_stands stands;
    litryn_holds holds;
    const char *subject;       /* Its input written first without a name; "" for none. */
    size_t first, input_count; /* Its inputs, among the list's. */
} litryn_language_name;

typedef struct litryn_language_names
{
    litryn_held_text texts;
    litryn_vector all;    /* litryn_language_name, in the order of their bytes. */
    litryn_vector inputs; /* litryn_value_row: each input as the option it is where it is given. */
} litryn_language_names;

/* The lists a text is answered from, each made where the ones before it may lack a name: */
enum
{
    LITRYN_LANGUAGE_NOW,     /* its document's as it could last be read, */
    LITRYN_LANGUAGE_WHOLE,   /* that when it last lacked nothing, */
    LITRYN_LANGUAGE_WRITTEN, /* and what the texts themselves name (litryn_language_names_write). */
    LITRYN_LANGUAGE_LISTS
};

/* The names a text can use, kept while it is edited. All zero at first. */
typedef struct litryn_language_scope
{
    litryn_language_names lists[LITRYN_LANGUAGE_LISTS];
} litryn_language_scope;

/* What `graph` declares, which is of `authored`, `source` read under `id` as what it was made of.
 */
litryn_result litryn_language_names_make(litryn_allocator, const litryn_source *source,
                                         litryn_source_id id,
                                         const litryn_authored_result *authored,
                                         const litryn_publishing *graph,
                                         litryn_language_names *out);
/* Adds to `names`, empty or not, what a file names in its declarations, as it is written: styles,
 * families, pages, frames, stories, and commands with their inputs. A graph has none
 * of what it leaves out for a problem in it, as a frame no story runs through yet or a command
 * whose value is still half a name. Nothing in a text's own words names any: `texts` lists where
 * there is anything else in those of the graph (litryn_publishing_text_origins), whose file `entry`
 * this is; NULL: not known, and all are looked through. */
litryn_result litryn_language_names_write(litryn_allocator, const litryn_source *source,
                                          const litryn_syntax_tree *syntax,
                                          const litryn_vector *texts, litryn_u32 entry,
                                          litryn_language_names *names);
/* What a document's own file does and the other files of its book, NULL for none; `graph`, NULL for
 * none, is made of `authored`, what they all lower to. */
litryn_result litryn_language_names_write_book(litryn_allocator, const litryn_source *source,
                                               const litryn_syntax_tree *syntax,
                                               const litryn_library_book *,
                                               const litryn_authored_result *authored,
                                               const litryn_publishing *graph,
                                               litryn_language_names *names);
void litryn_language_names_destroy(litryn_language_names *);
/* Whether two lists have the same names, of the same things and written alike, each command's with
 * the same inputs, in the order the document declares them: they may differ in what is written for
 * one, what it stands for (`says`) and what an input is when it is left out. */
bool litryn_language_names_same(const litryn_language_names *, const litryn_language_names *);
/* Takes over what was read now: what the document declares, `whole` when no problem of a text was
 * in the way of reading it, and what the texts name. Of names that are not whole, those of before
 * stay beside them unless each of these is among them: a body still open keeps what follows it from
 * being read. */
void litryn_language_scope_read(litryn_language_scope *, litryn_language_names *declared,
                                bool whole);
void litryn_language_scope_written(litryn_language_scope *, litryn_language_names *written);
void litryn_language_scope_destroy(litryn_language_scope *);
/* What it was given last alone, which none of the edits before can change, borrowed: `read`, what
 * the document declares too, else only what its texts name. */
litryn_language_scope litryn_language_scope_now(const litryn_language_scope *, bool read);
/* The names spelled `name`, `*count` of them, each another thing; NULL for none. */
const litryn_language_name *litryn_language_names_find(const litryn_language_names *,
                                                       const char *name, size_t *count);
/* The inputs of one of its names, `input_count` of them. */
const litryn_value_row *litryn_language_inputs(const litryn_language_names *,
                                               const litryn_language_name *);
#endif
