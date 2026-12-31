#ifndef LITRYN_PROGRAM_FILES_H
#define LITRYN_PROGRAM_FILES_H

#include "held_text.h"

/* Where the files are that a program reads when nobody names others: the release's fonts and
 * hyphenation packs, and the starters (DEVELOPMENT "The programs' files"). Each folder is taken
 * from `litryn-data` beside the program, where the build puts them, so the two moved together
 * need nothing else; one that is not there, from where this build has it. */
typedef struct litryn_program_files
{
    litryn_held_text text;   /* What the paths beside the program are held in. */
    const char *fonts;       /* The font catalogue: a folder for each family. */
    const char *font_bundle; /* The release fallback's families. */
    const char *hyphenation; /* The packs. */
    const char *starters;
    const char *family;    /* The default family's folder, in `fonts`. */
    const char *math_font; /* The maths face, in `fonts`. */
} litryn_program_files;

/* Finds them. Release the result also after a failure. */
litryn_result litryn_program_files_find(litryn_allocator allocator, litryn_program_files *out);
/* Also of one that is all zero. */
void litryn_program_files_release(litryn_program_files *files);

#endif
