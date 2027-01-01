#ifndef LITRYN_LANGUAGE_NOTES_H
#define LITRYN_LANGUAGE_NOTES_H
#include "edit_map.h"
#include "held_text.h"
#include "language_files.h"

/* What the places of a document's problems add to what those say (litryn_problem_beside), kept
 * while its files are edited: a place is looked at once, and again after the syntax there was read
 * again. All of it goes when a name changes that a text of the document can use. */
typedef struct litryn_language_notes
{
    litryn_held_names texts; /* Each once. */
    litryn_vector all;       /* litryn_language_note, */
    size_t ordered;          /* the first so many in order: what was kept since stands behind. */
    size_t looked;           /* The places looked at so far, for a measurement. */
} litryn_language_notes;

litryn_result litryn_language_notes_init(litryn_language_notes *, litryn_allocator);
void litryn_language_notes_destroy(litryn_language_notes *);
void litryn_language_notes_clear(litryn_language_notes *);
/* What was kept since goes among what is found. */
void litryn_language_notes_settle(litryn_language_notes *);
/* What the place of the problem `code` at byte `start` of a file adds, "" for nothing; NULL where
 * it is to be looked at. */
const char *litryn_language_notes_find(const litryn_language_notes *, const litryn_language_file *,
                                       size_t start, unsigned code);
litryn_result litryn_language_notes_keep(litryn_language_notes *, const litryn_language_file *,
                                         size_t start, unsigned code, const char *beside);
/* A file was edited, and its syntax read again from `reread` (litryn_language_document.reread):
 * what is kept of places there goes, and the others stand where the edit left them. */
void litryn_language_notes_follow(litryn_language_notes *, const litryn_language_file *,
                                  const litryn_edit_range *reread, size_t count);
#endif
