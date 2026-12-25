/* A built scene as reflowable HTML and EPUB 3 (OUTPUT "HTML and EPUB"): its stories in reading
 * order, read from the one structure the tagged PDF reads (native_scene_structure.h), as XHTML a
 * browser or reading system sets in lines of its own. */
#ifndef LITRYN_NATIVE_SCENE_HTML_H
#define LITRYN_NATIVE_SCENE_HTML_H

#include "litryn/authored.h"
#include "native_scene.h"
#include "semantic_index.h"
#include <stdint.h>

/* One file of the output, its path relative to the content document's folder. */
typedef struct litryn_native_html_file
{
    char path[80];
    const char *media_type;
    litryn_vector bytes; /* Its own. */
} litryn_native_html_file;

/* A heading as the EPUB's navigation lists it: its level, and its link and title in the output's
 * names (the link NUL-ended). */
typedef struct litryn_native_html_heading
{
    unsigned level;
    size_t href_at, title_at, title_length;
} litryn_native_html_heading;

/* The reflowable output: the content document (polyglot XHTML), its style sheet and its pictures,
 * in that order, and what an EPUB's package needs beside them. Everything is its own, made with
 * `allocator`; `bytes` is what it holds, within the limit it was made with. */
typedef struct litryn_native_html
{
    litryn_allocator allocator;
    litryn_vector files;    /* litryn_native_html_file: [0] the document, [1] the style sheet. */
    litryn_vector headings; /* litryn_native_html_heading */
    litryn_vector names;    /* Bytes the headings and identity are, by offset. */
    /* The document's identity (title, author, description) and language, UTF-8 in `names`. */
    size_t identity_at[3], identity_length[3], language_at, language_length;
    bool mathml;
    size_t bytes;
    /* What it held back (OUTPUT "HTML and EPUB"): figures whose picture is no image file, shown
     * as their alternative text, and pictures of the page tree. */
    size_t pictures_as_text, page_pictures;
} litryn_native_html;

/* The HTML of scene `s`, whose source's authored result is `authored` (it names inline formatting)
 * and whose graph's semantic index is `semantics` (it says which lists are numbered; either NULL
 * writes none), into `out` within `limit` bytes of storage (LITRYN_ERROR_LIMIT past it). The
 * caller preflights the scene first, as for PDF. Failure leaves `out` holding nothing. `name` is
 * the document's name, its title where it has none. */
litryn_result litryn_native_scene_html(const litryn_native_scene *s,
                                       const litryn_authored_result *authored,
                                       const litryn_semantic_index *semantics,
                                       litryn_allocator allocator, const char *name, size_t limit,
                                       litryn_native_html *out);
void litryn_native_html_release(litryn_native_html *);

/* The EPUB 3 of an HTML output, made at `time` (seconds since 1970-01-01 UTC), appended to `out`
 * (a byte vector, unchanged on failure). */
litryn_result litryn_native_html_epub(const litryn_native_html *, int64_t time, size_t limit,
                                      litryn_vector *out);
/* The HTML output's files as one stored ZIP archive (the editor's download), the document named
 * index.html: appended to `out`, unchanged on failure. */
litryn_result litryn_native_html_zip(const litryn_native_html *, size_t limit, litryn_vector *out);

#endif
