#ifndef LITRYN_LANGUAGE_FILES_H
#define LITRYN_LANGUAGE_FILES_H
#include "held_text.h"
#include "language_document.h"
#include <stdbool.h>
#include <stddef.h>

/* The files a language server knows: those its client has open, and those their documents name. */

typedef struct litryn_language_file
{
    const char *uri;  /* As the client spells it, once it has opened it. */
    const char *path; /* From the top of the file system, '/' between its parts; "" for a text that
                       * is no file. */
    bool open;
    size_t version;
    litryn_language_document text; /* What the client has, while it is open. */
    /* What an open text says of the document it is part of: whether it declares one, `\document`,
     * and is one by itself; whether it includes or uses other files; and a mark of all that, which
     * differs from the last when that does. */
    bool whole, names_files;
    litryn_u64 naming;
    /* The main file of the document it was found to be part of, while it is open. */
    struct litryn_language_file *main;
    /* What the client was last told is wrong in it, as sent, and at which version; none yet when it
     * is empty. */
    litryn_vector told;
    size_t told_version;
    bool noted; /* The client was told that names it uses may be declared elsewhere. */
} litryn_language_file;

typedef struct litryn_language_files
{
    litryn_allocator allocator;
    litryn_held_names names;
    litryn_vector all; /* litryn_language_file *, each where it stays. */
} litryn_language_files;

litryn_result litryn_language_files_init(litryn_language_files *, litryn_allocator);
void litryn_language_files_destroy(litryn_language_files *);
/* The file a client names `uri`, or the one at `path`: *out it, made known when it was not. */
litryn_result litryn_language_file_named(litryn_language_files *, const char *uri,
                                         litryn_language_file **out);
litryn_result litryn_language_file_at(litryn_language_files *, const char *path,
                                      litryn_language_file **out);
/* The client opened it, spelling it `uri`, with these bytes. A failure leaves it closed. */
litryn_result litryn_language_file_open(litryn_language_files *, litryn_language_file *,
                                        const char *uri, const void *bytes, size_t length);
/* Makes edits of an open one (litryn_language_document_edit). */
litryn_result litryn_language_file_edit(litryn_language_file *, const litryn_source_edit *,
                                        size_t count, bool *made);
void litryn_language_file_close(litryn_language_file *);
/* The path a `file:` URI names, onto the end of `out`: false for any other. */
bool litryn_language_uri_path(const char *uri, litryn_spelling *out, litryn_result *status);
#endif
