#ifndef LITRYN_HELD_TEXT_H
#define LITRYN_HELD_TEXT_H

#include "litryn/allocator.h"
#include "litryn/result.h"
#include <stdbool.h>

/* Names and other text an owner holds whole (DEVELOPMENT "No artificial limits"): each held as
 * its bytes and a NUL, in blocks of its owner's that never move, so a record holds a `const
 * char *` to one for as long as that owner lives, however long it is. Held text only grows; a
 * failure holds nothing and leaves every pointer as it was. A record copied into another owner
 * holds its text again there. */
typedef struct litryn_held_text
{
    litryn_allocator allocator;
    void *last; /* The newest block, each linking to the one before; NULL for none. */
} litryn_held_text;

void litryn_held_text_init(litryn_held_text *, litryn_allocator);
void litryn_held_text_destroy(litryn_held_text *);
/* `length` bytes, NUL-ended, where they never move: *out them, or "" (static) for none. */
litryn_result litryn_held_text_hold(litryn_held_text *, const void *bytes, size_t length,
                                    const char **out);
/* Room for `length` bytes and their NUL, held as hold holds them, for the caller to write the
 * bytes into: *out it (NUL-ended already). A length of zero is refused: hold "" instead. */
litryn_result litryn_held_text_make(litryn_held_text *, size_t length, char **out);
/* A NUL-ended string held again: "" for NULL or empty. */
litryn_result litryn_held_text_copy(litryn_held_text *, const char *from, const char **out);
/* The bytes its blocks take. */
size_t litryn_held_text_bytes(const litryn_held_text *);

/* Names held once each (DEVELOPMENT "No artificial limits"): held text whose equal names share
 * one pointer, so records holding them compare and hash their names as they compare pointers.
 * Several may share one store (litryn_held_names_share): a name any of them holds stays where it
 * is until the last of them is destroyed. One of them at a time holds more.
 * A failure holds nothing and leaves every name and the table as they were. */
typedef struct litryn_held_names
{
    litryn_allocator allocator;
    struct litryn_held_store *store; /* NULL until a name is held. */
} litryn_held_names;

void litryn_held_names_init(litryn_held_names *, litryn_allocator);
void litryn_held_names_destroy(litryn_held_names *);
/* Initialized holding all that `from` holds, in the same store and with its allocator. */
void litryn_held_names_share(litryn_held_names *, const litryn_held_names *from);
/* The store's own text, for bytes that are no names and go with them. */
litryn_result litryn_held_names_text(litryn_held_names *, litryn_held_text **out);
/* `length` bytes held once: *out the name already held with them, else them held, NUL-ended;
 * "" (static) for none. */
litryn_result litryn_held_names_hold(litryn_held_names *, const void *bytes, size_t length,
                                     const char **out);
/* A NUL-ended string held once: "" for NULL or empty. */
litryn_result litryn_held_names_copy(litryn_held_names *, const char *from, const char **out);
/* The name already held with a NUL-ended string's bytes; NULL when none is. */
const char *litryn_held_names_find(const litryn_held_names *, const char *text);
/* The bytes its text and table take. */
size_t litryn_held_names_bytes(const litryn_held_names *);
/* Whether every spelling the first holds is held by the second too. */
bool litryn_held_names_within(const litryn_held_names *, const litryn_held_names *);

/* A name being spelled, for as long as its reader reads it: its bytes, NUL-ended, in `small` while
 * they fit and allocated past that, however long (DEVELOPMENT "No artificial limits"). It points
 * into itself, so it stays where it was initialized. A failure leaves its text as it was. */
typedef struct litryn_spelling
{
    litryn_allocator allocator;
    char *bytes; /* NUL-ended. */
    size_t length, capacity;
    char small[128];
} litryn_spelling;

void litryn_spelling_init(litryn_spelling *, litryn_allocator);
/* Gives back what it took and leaves it empty, as initialized. */
void litryn_spelling_destroy(litryn_spelling *);
/* Room for `length` more bytes at its end, NUL-ended after them: *out where to write them. */
litryn_result litryn_spelling_extend(litryn_spelling *, size_t length, char **out);
litryn_result litryn_spelling_append(litryn_spelling *, const void *bytes, size_t length);
/* A NUL-ended string appended. */
litryn_result litryn_spelling_add(litryn_spelling *, const char *text);
/* Its text cut back to its first `length` bytes. */
void litryn_spelling_cut(litryn_spelling *, size_t length);

#endif
