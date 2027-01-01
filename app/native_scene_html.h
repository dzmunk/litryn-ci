/* A built scene as reflowable HTML and EPUB 3 (OUTPUT "HTML and EPUB"): its stories in reading
 * order, read from the one structure the tagged PDF reads (native_scene_structure.h), as XHTML a
 * browser or reading system sets in lines of its own. */
#ifndef LITRYN_NATIVE_SCENE_HTML_H
#define LITRYN_NATIVE_SCENE_HTML_H

#include "litryn/authored.h"
#include "native_scene.h"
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

/* The HTML of a document written while its pages are exact a few at a time, as its PDF is
 * (litryn_native_scene_pdf_file): its text comes from `scene`, whose pages may be pending, and its
 * pictures and the faces embedded from the pages added. Begun from its graph, which says which
 * lists are numbered and which a pending page needs (NULL writes none), and its source's authored
 * result, which names inline formatting (NULL: none), all kept by the caller until it is destroyed,
 * within `limit` bytes of output (LITRYN_ERROR_LIMIT past it). `name` is the document's name, its
 * title where it has none. The caller preflights the scene first, as for PDF. */
typedef struct litryn_native_html_writer litryn_native_html_writer;
litryn_result litryn_native_html_begin(const litryn_native_scene *scene, const litryn_publishing *,
                                       const litryn_authored_result *authored, litryn_allocator,
                                       const char *name, size_t limit,
                                       litryn_native_html_writer **out);
/* The next `count` pages, exact in `scene`, a scene of the same document. */
litryn_result litryn_native_html_add(litryn_native_html_writer *, const litryn_native_scene *scene,
                                     size_t count);
/* After every page: the output, the caller's to release; nothing of `out` is set on failure. */
litryn_result litryn_native_html_end(litryn_native_html_writer *, litryn_native_html *out);
void litryn_native_html_destroy(litryn_native_html_writer *);
void litryn_native_html_release(litryn_native_html *);

/* The EPUB 3 of an HTML output, made at `time` (seconds since 1970-01-01 UTC), appended to `out`
 * (a byte vector, unchanged on failure). */
litryn_result litryn_native_html_epub(const litryn_native_html *, int64_t time, size_t limit,
                                      litryn_vector *out);
/* The HTML output's files as one stored ZIP archive (the editor's download), the document named
 * index.html: appended to `out`, unchanged on failure. */
litryn_result litryn_native_html_zip(const litryn_native_html *, size_t limit, litryn_vector *out);

#endif
