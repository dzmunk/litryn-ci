#ifndef LITRYN_PDF_H
#define LITRYN_PDF_H

#include "litryn/allocator.h"
#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A page of a PDF (ISO 32000-1, through version 1.7) as an image's file: a bounded reader of the
 * file's structure that never renders, never repairs and never runs anything. Admitted: a header
 * at the first byte, classic cross-reference tables and cross-reference streams (with hybrid
 * /XRefStm sections and /Prev chains of incremental updates), object streams, and
 * FlateDecode with PNG predictors where the reader itself decodes (an in-tree inflater, RFC 1950
 * and 1951, held to zlib by a differential test). The page's content streams and every object
 * its resources reach are kept with their filters untouched, ready to be renumbered into another
 * PDF as one form XObject. */

/* Why bytes are refused (the `why` of litryn_pdf_page_read). */
typedef enum litryn_pdf_refusal
{
    LITRYN_PDF_ADMITTED,
    LITRYN_PDF_MALFORMED,        /* Not a PDF this reads: header, syntax, a damaged or missing
                                  * cross-reference section, a missing object or page tree. */
    LITRYN_PDF_ENCRYPTED,        /* A trailer with /Encrypt. */
    LITRYN_PDF_FILTER,           /* A filter other than Flate (or a predictor other than PNG's)
                                  * where the reader decodes: a cross-reference or object stream,
                                  * or one of several content streams. */
    LITRYN_PDF_ANNOTATIONS,      /* The page has annotations, which a placed page would not show. */
    LITRYN_PDF_OPTIONAL_CONTENT, /* Optional content the page reaches (/OC, an OCG or OCMD). */
    LITRYN_PDF_FONT,             /* A font the page reaches whose program is not embedded. */
    LITRYN_PDF_PAGE,             /* The page asked for is past the document's pages. */
    LITRYN_PDF_BOUND,            /* Past the reader's bounds: memory, nesting, sections. */
    LITRYN_PDF_UNSUPPORTED       /* A version after 1.7, a user unit other than 1, a rotation not
                                  * a multiple of 90, an external stream, a box number with more
                                  * than nine decimals, or resources reaching the page tree. */
} litryn_pdf_refusal;

/* The page's box an image shows (LANGUAGE_12 `pdf-box:`). Each is intersected with the media
 * box; a crop box absent is the media box, the others absent the crop box. */
typedef enum litryn_pdf_box
{
    LITRYN_PDF_CROP,
    LITRYN_PDF_ART,
    LITRYN_PDF_TRIM,
    LITRYN_PDF_BLEED,
    LITRYN_PDF_MEDIA
} litryn_pdf_box;

/* Box coordinates are exact: PDF numbers with at most nine decimals, in billionths of a point. */
#define LITRYN_PDF_UNIT INT64_C(1000000000)

/* Within litryn_pdf_page.text, bytes [at, at + length) are a reference `N G R` to the file's
 * object that is `object` in litryn_pdf_page.objects, or SIZE_MAX for a reference to no object
 * (a free or absent one, or another generation), which a writer replaces by `null`. */
typedef struct litryn_pdf_patch
{
    size_t at, length, object;
} litryn_pdf_patch;

/* Bytes [start, start + length) of litryn_pdf_page.text with their patches, patch_count of them
 * from first_patch, in order. Length zero: absent. */
typedef struct litryn_pdf_part
{
    size_t start, length, first_patch, patch_count;
} litryn_pdf_part;

/* An object the page reaches, written as `head` (its value, or a stream's dictionary) and for a
 * stream `data`, its exact encoded bytes inside the file. */
typedef struct litryn_pdf_object
{
    litryn_pdf_part head;
    const unsigned char *data;
    size_t data_length;
    bool stream;
} litryn_pdf_object;

typedef struct litryn_pdf_page
{
    size_t pages;     /* The document's pages. */
    size_t page;      /* This one, from 1. */
    unsigned rotate;  /* Clockwise, 0, 90, 180 or 270. */
    int64_t box[4];   /* The box shown, llx lly urx ury, normalized: lower left first. */
    int64_t size[2];  /* Its width and height as shown, after the rotation. */
    unsigned version; /* Ten times the version: 14 for 1.4. */
    /* What the form's dictionary takes from the page: its resources (a reference or a
     * dictionary, absent for none), transparency group, and for one content stream its filter and
     * decode parameters, copied as written. */
    litryn_pdf_part resources, group, filter, parms;
    /* The form's stream: the one content stream's encoded bytes inside the file, or several
     * decoded and joined by newlines (then no filter), or empty. */
    const unsigned char *content;
    size_t content_length;
    /* Read with a package only (litryn_pdf_page_read): the objects reached, in the order a
     * writer numbers them, and the bytes and patches their parts index. */
    const litryn_pdf_object *objects;
    size_t object_count;
    const unsigned char *text;
    size_t text_length;
    const litryn_pdf_patch *patches;
    size_t patch_count;
    size_t peak_bytes; /* The most the read held at once. */
    /* Private: what litryn_pdf_page_release returns. */
    unsigned char *owned_text, *owned_content;
    litryn_pdf_object *owned_objects;
    litryn_pdf_patch *owned_patches;
    size_t text_capacity, content_capacity, object_capacity, patch_capacity;
} litryn_pdf_page;

/* Whether bytes begin as a PDF: `%PDF-` at the first byte. */
bool litryn_pdf_signature(const unsigned char *bytes, size_t count);

/* Reads page `page` (from 1) of the PDF in `bytes` with its box `box`: the whole structure, the
 * page tree and every object the page's resources and contents reach, checked as this profile
 * admits them. All memory the read takes, at once, stays within `memory_bytes`. With `package`
 * the parts, objects and content are kept in *out for a writer (borrowing `bytes`, which must
 * outlive them) until litryn_pdf_page_release; without it only the sizes are (no content either),
 * and nothing needs releasing. Refused bytes return INVALID_ARGUMENT (LIMIT for BOUND) with *why
 * saying why, *out zeroed; allocation failure returns OUT_OF_MEMORY. */
litryn_result litryn_pdf_page_read(litryn_allocator allocator, const unsigned char *bytes,
                                   size_t count, size_t page, litryn_pdf_box box,
                                   size_t memory_bytes, bool package, litryn_pdf_page *out,
                                   litryn_pdf_refusal *why);
void litryn_pdf_page_release(litryn_allocator allocator, litryn_pdf_page *page);

/* What PDF/X-4 output (ISO 15930-7) cannot take from a page, as bits of litryn_pdf_page_pdfx's
 * *flags: DeviceRGB, uncharacterised (a /DeviceRGB anywhere the page reaches but an ICC profile's
 * /Alternate, rg or RG, an inline image's /RGB), unless every resource dictionary (the page's,
 * its forms', tiling patterns' and Type 3 fonts') holds a CIE-based DefaultRGB, [/ICCBased s] with
 * /N 3 or [/CalRGB d], and no transparency group's /CS is DeviceRGB; what X-4 forbids
 * (/Interpolate true, a transfer function, an ICC profile of a version after 4.4); content this
 * does not read (a filter other than Flate alone, a predictor, bytes that do not lex, a profile
 * too short to state its version). The content read is the page's, its forms', its tiling
 * patterns' and its Type 3 glyphs'. ICC_43 and ICC_44 refuse nothing: an ICC profile of version
 * 4.3 or 4.4 the page reaches, which X-4 output takes with a warning (icc.h). */
enum
{
    LITRYN_PDF_X_RGB = 1u,
    LITRYN_PDF_X_FORBIDDEN = 2u,
    LITRYN_PDF_X_UNREAD = 4u,
    LITRYN_PDF_X_ICC_43 = 8u,
    LITRYN_PDF_X_ICC_44 = 16u
};

/* Reads page `page` as litryn_pdf_page_read does without a package, refusing what it refuses,
 * and sets *flags (none of the first three: the page as X-4 takes it). */
litryn_result litryn_pdf_page_pdfx(litryn_allocator allocator, const unsigned char *bytes,
                                   size_t count, size_t page, litryn_pdf_box box,
                                   size_t memory_bytes, unsigned *flags, litryn_pdf_refusal *why);

/* Inflates one zlib stream (RFC 1950: a 32 KiB window or less, no preset dictionary, Adler-32
 * checked; bytes after it are not read) into out[0, capacity): LIMIT when it needs more,
 * INVALID_ARGUMENT when it is not one. *written is its length. */
litryn_result litryn_pdf_inflate(const unsigned char *in, size_t count, unsigned char *out,
                                 size_t capacity, size_t *written);

#endif
