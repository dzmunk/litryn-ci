#ifndef LITRYN_SOURCE_PROJECTION_H
#define LITRYN_SOURCE_PROJECTION_H

#include "litryn/source.h"

/* Private source-widget adapter. No semantic/visual permission is implied.
 * UTF-16 positions address LF-normalized text, excluding an initial UTF-8 BOM.
 * Maps contain only complete scalar/EOL/atom boundaries. Owners are immutable.
 * An atom is bytes no text holds, kept exactly: each maximal run of bytes that are not
 * well-formed UTF-8 (truncated or overlong sequences, surrogates, stray continuation
 * bytes) and each NUL. It projects to one UTF-16 unit, shown as U+FFFD; positions inside
 * it do not exist. A genuine U+FFFD is ordinary text: only the atom table tells them apart. */
typedef enum litryn_source_eol
{
    LITRYN_SOURCE_EOL_LF,
    LITRYN_SOURCE_EOL_CRLF,
    LITRYN_SOURCE_EOL_CR
} litryn_source_eol;

typedef struct litryn_source_projection litryn_source_projection;

typedef struct litryn_source_projection_info
{
    litryn_u64 revision;
    const unsigned char *text;
    size_t text_bytes;
    size_t utf16_length;
    size_t source_bytes;
    size_t boundaries;
    size_t storage_bytes;
    size_t visited_bytes;
    size_t copied_bytes; /* Text copied from the previous projection, excluding rescanned bytes. */
    size_t atoms;
    bool bom;
    litryn_source_eol first_eol;
} litryn_source_projection_info;

typedef enum litryn_projection_lifetime
{
    LITRYN_PROJECTION_COPY, /* The input may go away on return. */
    /* The caller holds length+1 immutable bytes through destruction, the last zero.
     * With no normalization, text can read the snapshot after any BOM. */
    LITRYN_PROJECTION_SNAPSHOT
} litryn_projection_lifetime;

/* Check the length before allocating the backing snapshot. */
bool litryn_source_projection_fits(size_t length);

/* Any bytes below 1 TiB are admitted, the atoms
 * among them tabled in order, eight bytes each (a run over 16 MiB is consecutive atoms).
 * storage_limit charges all text, shared or owned, plus descriptor, map and atom table.
 * All fallible calls preserve outputs on failure. */
litryn_result litryn_source_projection_create(litryn_allocator, const void *bytes, size_t length,
                                              litryn_u64 revision, size_t storage_limit,
                                              litryn_projection_lifetime lifetime,
                                              litryn_source_projection **);
void litryn_source_projection_destroy(litryn_source_projection *);
litryn_source_projection_info litryn_source_projection_get(const litryn_source_projection *);
litryn_result litryn_source_projection_to_byte(const litryn_source_projection *,
                                               litryn_u64 revision, size_t utf16, size_t *);
litryn_result litryn_source_projection_to_utf16(const litryn_source_projection *,
                                                litryn_u64 revision, size_t byte, size_t *);
/* The least text [*from, *to) that shows bytes [byte, byte + length) of the source, whatever they
 * begin and end inside: every place in the source has one. */
litryn_result litryn_source_projection_shows(const litryn_source_projection *, litryn_u64 revision,
                                             size_t byte, size_t length, size_t *from, size_t *to);

/* How many units the text's first `text` bytes make, whole characters. */
size_t litryn_source_projection_text_units(const litryn_source_projection *, size_t text);

typedef struct litryn_source_projection_atom
{
    size_t utf16;        /* Its one unit. */
    size_t byte, length; /* Its exact source bytes [byte, byte + length), which the source holds. */
} litryn_source_projection_atom;

/* Atoms [first, first + count) in source order (below info.atoms), each with its unit: one binary
 * search of the boundary map, then a walk along it. No allocation; *out untouched on failure. */
litryn_result litryn_source_projection_atoms(const litryn_source_projection *, litryn_u64 revision,
                                             size_t first, size_t count,
                                             litryn_source_projection_atom *out);

typedef struct litryn_source_projection_patch
{
    size_t from, to, inserted; /* UTF-16: replace old [from,to) by new [from,from+inserted). */
    size_t visited_bytes;
} litryn_source_projection_patch;

/* Presentation patch derived from the actual prospective source batch's old/new
 * projections, each with the source bytes it was made from. Scalar-safe common exterior, an
 * atom one unit compared by its exact bytes (two shown alike differ when their bytes or a
 * genuine U+FFFD do), O(N), no allocation or source edits. */
litryn_result litryn_source_projection_difference(const litryn_source_projection *,
                                                  const void *before_bytes,
                                                  const litryn_source_projection *,
                                                  const void *after_bytes,
                                                  litryn_source_projection_patch *);

/* The projection of `bytes`, whose [0, from) and [end, length) are the bytes `before` was made
 * from, `before_bytes`, at [0, from) and [to, before's length): `before`'s text, map and atoms
 * but for a span about the change, scanned again from the nearest boundary before it to the
 * nearest after it that a whole one-byte scalar ends, the map's runs after it moved once a run
 * starts where it did; equal to litryn_source_projection_create's, and the patch
 * litryn_source_projection_difference's, its comparisons from the span on. Work and storage
 * written follow the span, except for moving later map entries and copying unshared text.
 * The lifetime applies to the new bytes only. */
litryn_result
litryn_source_projection_derive(litryn_allocator, const litryn_source_projection *before,
                                const void *before_bytes, const void *bytes, size_t length,
                                size_t from, size_t to, size_t end, litryn_u64 revision,
                                size_t storage_limit, litryn_projection_lifetime lifetime,
                                litryn_source_projection **, litryn_source_projection_patch *);

/* Whether two projections hold the same text, map, atoms and counts (work aside). */
bool litryn_source_projection_equal(const litryn_source_projection *,
                                    const litryn_source_projection *);

/* Newly inserted source text is well-formed LF-normalized UTF-8. CR/NUL refuse, so an
 * insertion never makes an atom.
 * No normalization except inserted LF -> chosen immutable insertion policy.
 * Caller owns returned allocation; NULL/zero describes empty insertion. */
litryn_result litryn_source_projection_insert(litryn_allocator, const void *, size_t,
                                              litryn_source_eol, size_t byte_limit,
                                              unsigned char **, size_t *);

#endif
