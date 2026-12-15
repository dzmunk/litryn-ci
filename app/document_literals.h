#ifndef LITRYN_DOCUMENT_LITERALS_H
#define LITRYN_DOCUMENT_LITERALS_H

#include "library.h"
#include "litryn/authored.h"
#include "presentation_value.h"

/* The source an origin of a document's authored result lies in, and its id: the document's own, or
 * an included file's in the project's bank. NULL: no such origin. */
const litryn_source *litryn_document_origin_source(const litryn_source *document,
                                                   const litryn_library_bank *bank,
                                                   const litryn_authored_result *authored,
                                                   const litryn_authored_origin *origin,
                                                   litryn_source_id *id);

/* A presentation property the hosts read from source before composing: its written name and its
 * typed kind in a library's styles. */
typedef struct litryn_document_literal_kind
{
    const char *name;
    litryn_presentation_property kind;
} litryn_document_literal_kind;

/* Called once for every literal value found, with the index of its kind; a result other than
 * LITRYN_OK stops the walk and is returned. */
typedef litryn_result (*litryn_document_literal_fn)(void *user, size_t kind,
                                                    const unsigned char *bytes, size_t length);

/* Every literal value a document writes for one of `kinds`: each binding of that name in its
 * authored tree (on a style, \document, \format, \block or element, in its own file or an
 * included one) whose value is a string without escapes or a name, or a list's such entries joined
 * by LITRYN_FONT_FAMILY_SEPARATOR, and each project library's style values of that kind (a
 * `font-family` list as typography keeps it). Values only Lua computes are not seen. */
litryn_result litryn_document_literals(litryn_allocator, const litryn_authored_result *,
                                       const litryn_source *document, const litryn_library_bank *,
                                       const litryn_document_literal_kind *kinds, size_t count,
                                       litryn_document_literal_fn found, void *user);
/* Whether the subtrees at `roots` may hold a value litryn_document_literals finds for one of
 * `kinds`: a binding whose name is one segment as long as a kind's name. No byte is read, so the
 * subtrees may be of a revision the source no longer is (those an edit removed). */
litryn_result litryn_document_literals_may_hold(const litryn_authored_result *,
                                                const litryn_document_literal_kind *kinds,
                                                size_t count, const litryn_authored_handle *roots,
                                                size_t root_count, litryn_vector *stack, bool *may);
#endif
