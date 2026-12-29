#ifndef LITRYN_LANGUAGE_WORKSPACE_H
#define LITRYN_LANGUAGE_WORKSPACE_H
#include "language_project.h"

/* What a client works on: the files it has open and the documents they are part of. A chapter
 * opened by itself is read as part of the document that includes it. */
typedef struct litryn_language_workspace
{
    litryn_allocator allocator;
    litryn_language_files files;
    litryn_vector folders;  /* const char *: the paths of the folders the client has open, held. */
    const char *main;       /* The main file the client's settings name, a path, held; "" none. */
    litryn_vector projects; /* litryn_language_project * */
    bool unsettled;         /* Which document each open file is part of has to be found. */
} litryn_language_workspace;

litryn_result litryn_language_workspace_init(litryn_language_workspace *, litryn_allocator);
void litryn_language_workspace_destroy(litryn_language_workspace *);

/* A folder the client opened, by its URI, or no longer has open. */
litryn_result litryn_language_workspace_folder(litryn_language_workspace *, const char *uri,
                                               bool open);
/* The main file its settings name, "" for none: a path, from the first folder when it does not
 * begin at the top of the file system. */
litryn_result litryn_language_workspace_set_main(litryn_language_workspace *, const char *path);

litryn_result litryn_language_workspace_open(litryn_language_workspace *, const char *uri,
                                             const void *bytes, size_t length, size_t version);
void litryn_language_workspace_close(litryn_language_workspace *, litryn_language_file *);
/* Makes edits of an open file, in one step. When it fails with `*made` false its text is as it
 * was. */
litryn_result litryn_language_workspace_edit(litryn_language_workspace *, litryn_language_file *,
                                             const litryn_source_edit *, size_t count, bool *made);
/* Files may have changed on the disk. */
void litryn_language_workspace_look(litryn_language_workspace *);

/* The document an open file is part of, read as the file is now; NULL for a file of none. *news
 * when it had to be read, so what is wrong with it may be other than before. */
litryn_result litryn_language_workspace_document(litryn_language_workspace *,
                                                 const litryn_language_file *,
                                                 litryn_language_project **out, bool *news);

/* What is still to be found out about the documents takes many steps. */
typedef enum litryn_language_step
{
    LITRYN_LANGUAGE_DONE, /* There was none left. */
    LITRYN_LANGUAGE_STEP,
    LITRYN_LANGUAGE_NEWS /* What is wrong with a document may be other than before. */
} litryn_language_step;

/* Takes one step. A failure leaves that one to do again. */
litryn_result litryn_language_workspace_go_on(litryn_language_workspace *, litryn_language_step *);
/* The next open file, from the one at `*at` on, that may be part of a document that is not found:
 * it declares none itself, and uses names declared nowhere. Each is given once; NULL for none. */
litryn_language_file *litryn_language_workspace_loose(litryn_language_workspace *, size_t *at);

/* Sends what is wrong with a file, an array of the protocol's Diagnostic. */
typedef litryn_result (*litryn_language_teller)(void *user, const litryn_language_file *,
                                                const void *list, size_t length);
/* Has every file told whose problems are not what was last told, or of which they were told of an
 * earlier version, as far as the documents are read. */
litryn_result litryn_language_workspace_tell(litryn_language_workspace *, litryn_line_unit,
                                             litryn_language_teller, void *user);
#endif
