#ifndef LITRYN_EPUB_PACKAGE_H
#define LITRYN_EPUB_PACKAGE_H
#include "litryn/vector.h"
#include <stdbool.h>
#include <stdint.h>

/* An EPUB 3 publication (OUTPUT "HTML and EPUB") of files the reflowable HTML writer made: its
 * container (OCF), package document (OPF) and navigation document, packed with the files by
 * litryn_zip_store. Every name a file has is the caller's, under OEBPS/ in the archive. */

/* The publication's metadata, UTF-8 (title, author, description) and ASCII (language, the
 * identifier). `title` must not be empty; `language` empty is `und`. `modified` is when it was
 * made, whole seconds since 1970-01-01 UTC, from 0 to the end of 9999. */
typedef struct litryn_epub_metadata
{
    const unsigned char *title, *author, *description;
    size_t title_length, author_length, description_length;
    const char *language;
    const char *identifier; /* Its unique identifier, `urn:uuid:` and the UUID. */
    int64_t modified;
} litryn_epub_metadata;

/* A navigation entry: a heading at `level` (1 to 6) going to `href` (a file and its fragment). */
typedef struct litryn_epub_heading
{
    unsigned level;
    const char *href;
    const unsigned char *title;
    size_t title_length;
} litryn_epub_heading;

enum
{
    LITRYN_EPUB_MATHML = 1u, /* An XHTML file holding MathML. */
    LITRYN_EPUB_SVG = 2u     /* An XHTML file holding SVG. */
};

typedef struct litryn_epub_file
{
    /* Relative to the package document: letters, digits, '.', '-', '_' and '/' between names,
     * never starting with '/' or naming "." or "..". */
    const char *path;
    const char *media_type;
    const unsigned char *bytes;
    size_t length;
    unsigned properties;
    bool spine; /* A content document read in the spine, in the order given. */
} litryn_epub_file;

/* The publication appended to `out` (a byte vector, unchanged on failure), its own documents made
 * with `allocator`: INVALID_ARGUMENT for an empty title, a path not as above or used twice, a
 * time out of range or no file in the spine; LIMIT when the archive would pass `limit` bytes. */
litryn_result litryn_epub_write(litryn_allocator allocator, const litryn_epub_metadata *metadata,
                                const litryn_epub_heading *headings, size_t heading_count,
                                const litryn_epub_file *files, size_t count, size_t limit,
                                litryn_vector *out);

/* The navigation document alone (an XHTML file), for a test or a reader of it. */
litryn_result litryn_epub_nav(const litryn_epub_metadata *metadata,
                              const litryn_epub_heading *headings, size_t heading_count,
                              litryn_vector *out);
/* The package document alone. */
litryn_result litryn_epub_opf(const litryn_epub_metadata *metadata, const litryn_epub_file *files,
                              size_t count, litryn_vector *out);

/* `time` (seconds since 1970-01-01 UTC, 0 to the end of 9999) as `YYYY-MM-DDThh:mm:ssZ` in
 * `out[21]`, NUL-ended; false out of range. */
bool litryn_epub_timestamp(int64_t time, char out[21]);

#endif
