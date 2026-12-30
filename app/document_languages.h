#ifndef LITRYN_DOCUMENT_LANGUAGES_H
#define LITRYN_DOCUMENT_LANGUAGES_H

#include "library.h"
#include "litryn/authored.h"

/* Called once for every language found. A result other than LITRYN_OK stops the reading and is
 * returned. */
typedef litryn_result (*litryn_document_language_fn)(void *user, const unsigned char *bytes,
                                                     size_t length);

/* Every language a document writes, before its graph is built: each `language` in its authored tree
 * (on a style, \document, \format, \block or element, in its own file or an included one) whose
 * value is a string or a name, and that of each project library's styles. Values only Lua computes
 * are not seen. */
litryn_result litryn_document_languages(litryn_allocator, const litryn_authored_result *,
                                        const litryn_source *document, const litryn_library_bank *,
                                        litryn_document_language_fn found, void *user);
#endif
