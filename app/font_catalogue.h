#ifndef LITRYN_FONT_CATALOGUE_H
#define LITRYN_FONT_CATALOGUE_H

#include "font_opentype.h"
#include "library.h"
#include "litryn/authored.h"
#include "litryn/vector.h"
#include "publishing.h"

/* The release's faces (docs/LANGUAGE.md "Font catalogue" and "Selection"): the catalogue's
 * families a document uses by name alone, then the release fallback's, which text takes after its
 * `font-family` list and which a document may also name; a host reads (a browser fetches) a
 * family's pinned files the first time a document needs it. tools/font_catalogue.py writes the
 * table from dependencies/fonts/catalogue.json and fallback.json. */
typedef enum litryn_font_catalogue_kind
{
    LITRYN_FONT_CATALOGUE_TEXT,
    LITRYN_FONT_CATALOGUE_SANS,
    LITRYN_FONT_CATALOGUE_MONO,
    LITRYN_FONT_CATALOGUE_MATHS,
    /* A release fallback family: its files are the font bundle's, not the catalogue directory's. */
    LITRYN_FONT_CATALOGUE_FALLBACK
} litryn_font_catalogue_kind;

typedef struct litryn_font_catalogue_face
{
    const char *path; /* DIRECTORY/FILE under the catalogue's (or the bundle's) directory. */
    unsigned weight;  /* A static face's; zero for a variable face, which covers its axis. */
    bool italic;
    size_t bytes;
    const char *sha256; /* Lowercase hex digest of the release's bytes. */
    unsigned index;     /* Its face in a collection file; zero otherwise. */
    /* A collection's regional face: the language it stands for (litryn_font_opentype_face). */
    const char *language;
} litryn_font_catalogue_face;

/* A run of scalars a family's faces hold, first to last inclusive. */
typedef struct litryn_font_catalogue_span
{
    litryn_u32 first, last;
} litryn_font_catalogue_span;

typedef struct litryn_font_catalogue_family
{
    const char *name, *version;
    litryn_font_catalogue_kind kind;
    size_t first, count;           /* Its faces, in catalogue order. */
    size_t span_first, span_count; /* The scalars its faces hold, in order. */
} litryn_font_catalogue_family;

size_t litryn_font_catalogue_family_count(void);
const litryn_font_catalogue_family *litryn_font_catalogue_family_at(size_t index);
/* A face by its place in the whole catalogue, below litryn_font_catalogue_face_count(). */
size_t litryn_font_catalogue_face_count(void);
const litryn_font_catalogue_face *litryn_font_catalogue_face_at(size_t index);
/* The family of exactly this name (bytes compared as `font-family` selects), else SIZE_MAX. */
size_t litryn_font_catalogue_find(const unsigned char *name, size_t length);

/* Marks named[f] (one entry a family, cleared first) for each catalogue family the document
 * names in a literal `font-family` or `math-font` (litryn_document_literals) that none of its
 * `\font`s declares (`declared` may be NULL: none), and the code family (`code`, NULL: none) where
 * the document has code: a `\verb` or `\verbatim`, its own or a library's, or Lua that writes
 * `verb`. *any is whether one was marked. */
litryn_result litryn_font_catalogue_named(litryn_allocator, const litryn_authored_result *,
                                          const litryn_source *document,
                                          const litryn_library_bank *,
                                          const litryn_publishing_view *declared, const char *code,
                                          bool *named, bool *any);

/* The literals litryn_font_catalogue_named and litryn_font_catalogue_lists read, held in `held`
 * (made here; the caller destroys it) in the order litryn_document_literals finds them. */
litryn_result litryn_font_catalogue_literals(litryn_allocator, const litryn_authored_result *,
                                             const litryn_source *document,
                                             const litryn_library_bank *, litryn_vector *held);
/* Whether the subtrees at `roots` may hold one of those literals
 * (litryn_document_literals_may_hold): when neither the subtrees an edit removed nor those it made
 * may, the held literals stay the document's. `stack` is a vector of handles to work in. */
litryn_result litryn_font_catalogue_literals_may_hold(const litryn_authored_result *,
                                                      const litryn_authored_handle *roots,
                                                      size_t root_count, litryn_vector *stack,
                                                      bool *may);
/* Whether the document has code (litryn_font_catalogue_named): a `\verb` or `\verbatim` with a
 * body, its own or a library's, or Lua that writes `verb`. */
litryn_result litryn_font_catalogue_code(const litryn_authored_result *,
                                         const litryn_source *document, const litryn_library_bank *,
                                         bool *written);
/* litryn_font_catalogue_named from held literals and whether the document has code. */
void litryn_font_catalogue_named_from(const litryn_vector *held, bool written,
                                      const litryn_publishing_view *declared, const char *code,
                                      bool *named, bool *any);

/* The characters a release fallback family sets (LANGUAGE "Selection"): how many distinct ones,
 * and the first of them in code point order. */
#define LITRYN_FONT_CATALOGUE_SAMPLE 8u

typedef struct litryn_font_catalogue_set
{
    size_t count;
    litryn_u32 first[LITRYN_FONT_CATALOGUE_SAMPLE];
} litryn_font_catalogue_set;

/* Marks named[f], adding to what litryn_font_catalogue_named marked, for each release fallback
 * family the document's text needs (LANGUAGE "Selection"): for each character of its files (the
 * document's, each file in the bank's) that a `font-family` list it writes, or the default
 * `family`, lacks (no family of it, in `base` or else the catalogue, holds it), the first fallback
 * family holding it. A Common or Inherited character a family already chosen holds needs no
 * other. Text only Lua computes is not seen. *any is whether one was marked; sets (NULL: not
 * wanted), one per family, says what characters each fallback family is marked for. */
litryn_result litryn_font_catalogue_fallback(litryn_allocator, const litryn_authored_result *,
                                             const litryn_font_opentype *base, const char *family,
                                             size_t family_length, const litryn_source *document,
                                             const litryn_library_bank *, bool *named,
                                             litryn_font_catalogue_set *sets, bool *any);

/* The `font-family` lists litryn_font_catalogue_fallback reads: the default `family`, then each
 * distinct literal list the document writes, as bytes, length first. The caller destroys them. */
litryn_result litryn_font_catalogue_lists(litryn_allocator, const litryn_authored_result *,
                                          const char *family, size_t family_length,
                                          const litryn_source *document,
                                          const litryn_library_bank *, litryn_vector *lists);
/* litryn_font_catalogue_lists from held literals. */
litryn_result litryn_font_catalogue_lists_from(litryn_allocator, const litryn_vector *held,
                                               const char *family, size_t family_length,
                                               litryn_vector *lists);
/* litryn_font_catalogue_fallback with the lists made. */
litryn_result litryn_font_catalogue_fallback_of(litryn_allocator, const litryn_font_opentype *base,
                                                const litryn_vector *lists,
                                                const litryn_source *document,
                                                const litryn_library_bank *, bool *named,
                                                litryn_font_catalogue_set *sets, bool *any);
/* Whether text holding `scalar` needs the release fallback under these lists: false for a control,
 * and for a character every list holds, which adds or removes nothing the fallback marks. */
bool litryn_font_catalogue_lacked(const litryn_font_opentype *base, const litryn_vector *lists,
                                  litryn_u32 scalar);

/* The directory a family's files are read from: the bundle's for a release fallback family,
 * else the catalogue's. */
const char *litryn_font_catalogue_directory(size_t family, const char *catalogue,
                                            const char *bundle);

/* Reads family's faces from DIRECTORY/path into faces[first…first+count), each checked against
 * the release's digest, as allocator-owned bytes, a file several faces share read once and given
 * to each (the same bytes). INVALID_ARGUMENT when a file is missing, unreadable or differs
 * (*failed its face index, its slots left empty); OUT_OF_MEMORY likewise leaves them empty. */
litryn_result litryn_font_catalogue_read(litryn_allocator, const char *directory, size_t family,
                                         litryn_font_resource *faces, size_t *failed);
/* Frees the bytes litryn_font_catalogue_read gave, all face_count slots, and empties them. */
void litryn_font_catalogue_release(litryn_allocator, litryn_font_resource *faces);

/* A provider of base's faces, in their order; then each named family whose faces are all loaded
 * (faces, one slot a catalogue face), in catalogue order, the maths families' faces for maths and
 * the release fallback's for fallback; then, when math.length, the release's maths face
 * (LITRYN_MATH_RELEASE_FAMILY). Face identities follow from that order alone, so the
 * same source and release give the same output on every host. Copies every face's bytes. */
litryn_result litryn_font_catalogue_provider(litryn_allocator, litryn_u64 identity,
                                             const litryn_font_opentype *base, const bool *named,
                                             const litryn_font_resource *faces,
                                             litryn_font_resource math, litryn_font_opentype **out);
#endif
