#ifndef LITRYN_ZIP_STORE_H
#define LITRYN_ZIP_STORE_H
#include "litryn/vector.h"
#include <stdint.h>

/* A ZIP archive (APPNOTE 6.3) of stored entries, as an EPUB container (OCF) and the editor's
 * download of the reflowable HTML hold them: no compression, each entry's CRC-32 and sizes in
 * its local header (no data descriptor), every date 1980-01-01 00:00, no extra field, comment or
 * attribute but where ZIP64 needs one, entries in the order given. The same entries give the
 * same bytes on every host. An archive past four gigabytes or 65,535 entries takes the ZIP64
 * records for what passes. */
typedef struct litryn_zip_entry
{
    const char *name; /* Its path in the archive, '/'-separated; written as its bytes. */
    const unsigned char *bytes;
    size_t length;
} litryn_zip_entry;

/* CRC-32 (ISO 3309, as ZIP and PNG use it) of `length` bytes, continuing from `crc` (zero to
 * start). */
uint32_t litryn_zip_crc32(uint32_t crc, const unsigned char *bytes, size_t length);

/* The archive of `count` entries appended to `out` (a byte vector), which is unchanged on
 * failure: INVALID_ARGUMENT for an empty name or one longer than 65,535 bytes, OUT_OF_MEMORY,
 * LIMIT when the archive's size would pass SIZE_MAX. */
litryn_result litryn_zip_store(const litryn_zip_entry *entries, size_t count, litryn_vector *out);

#endif
