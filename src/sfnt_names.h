#ifndef LITRYN_SFNT_NAMES_H
#define LITRYN_SFNT_NAMES_H
#include "litryn/vector.h"
#include <stdbool.h>

/* What an OpenType font's own bytes say about embedding it in a document a reader sets text in
 * (OUTPUT "HTML and EPUB"): its licence, as its name table names it, and its OS/2 permissions. Read
 * from the bytes alone, the same on every host. */
typedef struct litryn_sfnt_licence
{
    /* Name 13 (licence) or 14 (licence URL) names the SIL Open Font License. */
    bool open_font_licence;
    /* OS/2 fsType lets a document embed it (not restricted, not bitmap-only) and subset it. A
     * font with no OS/2 table permits both. */
    bool embeddable, subsettable;
    /* OS/2 usWeightClass (400 without OS/2), and fsSelection's italic bit or head's macStyle's. */
    unsigned weight;
    bool italic;
    bool variable; /* It has font variations (an fvar table): its OS/2 weight is its default's. */
} litryn_sfnt_licence;

/* The licence of the sfnt (TrueType or CFF outlines) `font`: INVALID_ARGUMENT for bytes that are
 * no sfnt or whose table directory or name table lies outside them. */
litryn_result litryn_sfnt_licence_read(const unsigned char *font, size_t length,
                                       litryn_sfnt_licence *out);

/* Whether the font's family (name 16, else name 1, the Windows English record, else the Mac
 * Roman one) is `family` (UTF-8), ASCII letters compared without case. */
bool litryn_sfnt_family_is(const unsigned char *font, size_t length, const char *family,
                           size_t family_length);

/* The font with the names that say what it is replaced (OFL "Modified Version": a subset or a
 * pinned instance is one, and takes no Reserved Font Name): names 1, 2, 3, 4 and 6 are `family`
 * (printable ASCII: letters, digits, space and hyphen) and `style` ("Regular", "Italic", "Bold" or
 * "Bold Italic") as Windows English records, and every other family, style, full or PostScript
 * name (16, 17, 18, 21, 22, 25) is gone, on every platform; every other record (copyright,
 * trademark, licence and the rest) is kept as it was. Appended to `out` (a byte vector), unchanged
 * on failure; the tables keep their order, each checksum and head's checksum adjustment written
 * anew. `font` lies outside `out`. INVALID_ARGUMENT for bytes that are no sfnt with a name
 * table of format 0 and a head table, or for a name past those bytes; LIMIT past SIZE_MAX or the
 * format's offsets. */
litryn_result litryn_sfnt_rename(const unsigned char *font, size_t length, const char *family,
                                 const char *style, litryn_vector *out);

#endif
