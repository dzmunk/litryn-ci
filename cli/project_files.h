#ifndef LITRYN_PROJECT_FILES_H
#define LITRYN_PROJECT_FILES_H
#include "held_text.h"
#include "library.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "platform.h"
#include "publishing.h"
#include "raster_image.h"
#include <stdbool.h>
#include <stddef.h>

/* The files a document names, read from a folder: where a project's paths start, the way to a file
 * that no symbolic link turns out of the project, and composing a document with the files it
 * includes and uses, reading each one found missing (LANGUAGE §7). */

/* The folder a project's paths start at: `length` bytes, the '/' after them not counted, so none
 * at the top of the file system. */
typedef struct litryn_project_root
{
    const char *path;
    size_t length;
} litryn_project_root;

/* The folder of the document at the path `document`. */
litryn_project_root litryn_project_root_of(const char *document);

/* A project's file as it was found. Released with litryn_project_file_release, however reading it
 * ended. */
typedef struct litryn_project_file
{
    litryn_spelling path; /* Whole, from the root's. */
    litryn_vector bytes;  /* Of a file that was read. */
    /* How it stands, a link's as the file it leads to, for who waits for it to change; `present`
     * is false when nothing is there. */
    litryn_platform_status status;
    bool present;
} litryn_project_file;

/* Reads the file at `path`, as a declaration spells it (litryn_library_path_valid and its like), in
 * the project. Each part of the way must be a folder and the file a regular one, none of them a
 * symbolic link, so that nothing a folder holds leads a path out of the project:
 * INVALID_ARGUMENT otherwise, and when it cannot be opened. *out stays where it is until
 * released. */
litryn_result litryn_project_file_read(litryn_allocator, litryn_project_root, const char *path,
                                       litryn_project_file *out);
void litryn_project_file_release(litryn_project_file *);
/* What a path can go on with after `folder`, which is "" for the root's own or ends in "/": the
 * names there onto `out`, a vector of bytes, each ended by a NUL, a folder's with "/" at its end.
 * No link is among them and no name that begins with a dot. A folder that no path of the project
 * leads to, or that cannot be read, holds nothing. */
litryn_result litryn_project_folder_list(litryn_allocator, litryn_project_root, const char *folder,
                                         litryn_vector *out);

/* A file's bytes into the bank at `path`: an `asset` (an image, a font, a profile), or a library
 * or an included file. A font file that is no usable font is held with its problem, so each face
 * naming it stands in (LANGUAGE "Problems and their stand-ins"). */
litryn_result litryn_project_supply(litryn_library_bank *, const char *path, const void *bytes,
                                    size_t length, bool asset);

#if LITRYN_NATIVE_RASTER
/* Decodes an image file of a project. When its reader refuses it *problem is why, NONE when that
 * is no problem of its own. */
litryn_result litryn_project_image(litryn_allocator, const void *bytes, size_t length,
                                   litryn_raster_image **out, litryn_publishing_hint *problem);
#endif

/* Reads the file `wanted` names into *out, a vector it makes: INVALID_ARGUMENT when the file cannot
 * be read, and it stays missing; any other failure ends what asked for it. */
typedef litryn_result (*litryn_project_reader)(void *user,
                                               const litryn_publishing_dependency *wanted,
                                               litryn_vector *out);

typedef struct litryn_project_files
{
    litryn_allocator allocator;
    litryn_library_bank *bank;  /* Takes each file read. */
    litryn_project_reader read; /* NULL: the bank holds all there is. */
    void *user;
    litryn_held_names asked; /* The path of each file asked for: each is once. */
    const char *stage;       /* What the last call that failed was doing. Static text. */
} litryn_project_files;

void litryn_project_files_init(litryn_project_files *, litryn_allocator, litryn_library_bank *,
                               litryn_project_reader, void *user);
void litryn_project_files_destroy(litryn_project_files *);

/* Reads each of the files `missing` lists as missing that was not asked for before: *more when one
 * could be. */
litryn_result litryn_project_files_supply(litryn_project_files *,
                                          const litryn_publishing_dependency *missing, size_t count,
                                          bool *more);
/* The same of the files that the \includes of `book` name and that are missing. */
litryn_result litryn_project_files_supply_included(litryn_project_files *,
                                                   const litryn_library_book *book, bool *more);

/* A document to compose with the files it names. */
typedef struct litryn_project_document
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id id;
    const litryn_authored_result *lowered; /* Its source alone. */
    bool trusted; /* The Lua its options call may run (litryn_preview_graph). */
    litryn_publishing_lua_values *lua_values; /* What it gave them, or NULL (the same). */
    /* Not trusted: a value only that Lua gives stands in (litryn_preview_graph_composing), where it
     * would refuse the graph. */
    bool stand_ins;
    /* With them: what the graph is made from (litryn_publishing_build_values), NULL for nothing. */
    const litryn_publishing_derivation *from;
    /* Both NULL when it is the main file; else the main file's path and its own, the bank holding
     * the first (litryn_library_book_compose). */
    const char *main, *own;
} litryn_project_document;

/* Composes `document` with the files it includes into *book, in place of what *book held, and
 * builds its publication graph into *graph, reading what either finds missing and beginning again
 * (a library just read may hold artworks, which compose into the document) until nothing more can
 * be read. With `*composed` false *graph is why the files could not be composed and no graph was
 * built. A failure leaves *graph empty. Where the book has no other file the graph is of its `own`
 * result, if it has one, else of what `document` lowered to. */
litryn_result litryn_project_files_compose(litryn_project_files *, const litryn_project_document *,
                                           litryn_library_book *book, bool *composed,
                                           litryn_publishing_report *graph);
#endif
