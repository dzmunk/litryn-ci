#ifndef LITRYN_RASTER_IMAGE_H
#define LITRYN_RASTER_IMAGE_H

#include "image_colour.h"
#include "jpeg.h"
#include "litryn/allocator.h"
#include "pdf.h"
#include "png_header.h"
#include "svg.h"
#include "tiff.h"
#include <stdint.h>

/* Private optional provider: an image file's exact bytes and decoded pixels, a PNG through the
 * pinned libpng, or a JPEG or TIFF through the in-tree decoders (jpeg.h, tiff.h), told by their
 * signatures; or a PDF's exact bytes, whose pages are placed whole and never decoded to pixels
 * (pdf.h); or an SVG's exact bytes with the drawing read from them, which paints as native paint
 * (svg.h). A PNG's signature, chunk ordering/CRC and profile (litryn_png_profile_read, the graph's
 * own reader) are checked before allocation; a JPEG's or TIFF's header is read before allocation.
 * Each one's orientation and colours are read as the graph reads them (litryn_image_colour_read),
 * and refused alike. Each is decoded whole at admission to be checked, and their pixels are then
 * not kept: they are decoded again where something reads them (litryn_raster_image_pixels, _rows).
 * Pixels are straight-alpha RGBA in top-left row order, as stored: no colour conversion or
 * rotation; output applies the orientation and colour space the view states. No scripts,
 * external references or file access occur. */
typedef struct litryn_raster_image litryn_raster_image;

typedef enum litryn_raster_format
{
    LITRYN_RASTER_PNG,
    LITRYN_RASTER_JPEG,
    LITRYN_RASTER_PDF,
    LITRYN_RASTER_SVG,
    LITRYN_RASTER_TIFF
} litryn_raster_format;

/* Why a file was refused, for its message: the JPEG or TIFF decoder's, the PDF or SVG reader's or
 * the PNG profile's and decoder's reason, each ADMITTED when another format was refused, or
 * nothing was. A refusal with all five ADMITTED is the limits' (LIMIT) or an allocation's. */
typedef struct litryn_raster_refusal
{
    litryn_jpeg_refusal jpeg;
    litryn_pdf_refusal pdf;
    litryn_svg_refusal svg;
    litryn_png_refusal png;
    litryn_tiff_refusal tiff;
    litryn_image_colour_refusal colour; /* Its colours, as the graph refuses them. */
    bool header; /* Refused by its header or profile, before any data was decoded. */
} litryn_raster_refusal;

typedef struct litryn_raster_limits
{
    size_t encoded_bytes;
    size_t pixels;
    size_t memory_bytes; /* All live allocations, including provider/header storage. */
    uint32_t dimension;
} litryn_raster_limits;

typedef struct litryn_raster_view
{
    /* The decoded pixels while some caller holds them (litryn_raster_image_pixels) or they are
     * kept, width*height*4 bytes; otherwise NULL. Never for a PDF or SVG. */
    const unsigned char *rgba;
    /* A PNG with an alpha channel's outline, traced once at admission from the decode that checks
     * it, in the picture as shown (its orientation applied): per row (two each, top first, as many
     * rows as the picture shows: its height, or its width for orientations 5 to 8), the first
     * column whose alpha is not zero and one past the last, both zero for a row with none, so
     * text wrapped round the outline (`wrap: outline`) reads it, never pixels. NULL for a picture
     * with no alpha: its outline is its rectangle. Borrowed until last release. */
    const uint32_t *outline;
    const unsigned char *encoded; /* Exact original file, never re-encoded. */
    size_t encoded_bytes;
    /* The image's own bytes, a prefix of encoded: a JPEG's through its EOI (bytes after it, a
     * camera's trailer or a second picture, are the file's), a PNG's whole file. Output embeds
     * these. */
    size_t image_bytes;
    unsigned char digest[32]; /* SHA-256 of encoded bytes; independent of decoded pixels. */
    size_t bytes;             /* Its pixels' size when decoded, width * height * 4. */
    size_t retained_bytes;
    size_t peak_bytes;
    uint32_t width;
    uint32_t height;
    litryn_raster_format format;
    /* A JPEG's components and colour, and whether its samples are Adobe-inverted CMYK: PDF embeds
     * its exact bytes (DCTDecode), not the pixels. */
    unsigned components;
    litryn_jpeg_colour colour;
    bool inverted;
    /* A PNG's or JPEG's orientation and colour statement (image_colour.h); zero for the others. */
    litryn_image_colour image_colour;
    /* An SVG's drawing, borrowed until last release; NULL for the other formats. */
    const litryn_svg_drawing *drawing;
    /* A TIFF, which browsers do not show: a PNG the owner made of its pixels (straight 8-bit, as
     * litryn_tiff_rgba gives them; grey kept grey, an ICC profile for grey or RGB carried as
     * iCCP), what SVG output and so the preview embed, borrowed until last release. Its
     * `components` are its colours (1, 3 or 4), and `opaque` says no pixel is less than fully
     * opaque (a TIFF without alpha always), so PDF output writes no soft mask. NULL and false
     * for the other formats. */
    const unsigned char *preview;
    size_t preview_bytes;
    bool opaque;
} litryn_raster_view;

/* Input is borrowed only for this synchronous call. All limits must be positive.
 * Failure leaves *out unchanged and releases all allocations. Malformed or
 * unsupported input returns INVALID_ARGUMENT; resource caps return LIMIT.
 * expected_digest, when non-NULL, must identify these exact bytes. A mismatch
 * returns INVALID_ARGUMENT before allocating. The owner copies the encoded bytes
 * and retains decoded pixels under the same total memory cap. No implicit
 * allocator or limit defaults. All calls on one owner are externally serialized. A JPEG or PDF
 * refused gives why in *why when it is given. A PDF is admitted when its structure reads: its
 * first page is read within the memory limit, and refused only as malformed, encrypted or past
 * the reader's bounds; what a page holds (annotations, fonts, optional content, a page past the
 * document) is refused where an image names that page (the publishing graph). An SVG is admitted
 * unless it does not read or is past bounds; what else it holds that is not drawn is the graph's
 * to refuse, and its drawing is then empty. */
litryn_result litryn_raster_image_create(litryn_allocator allocator, const unsigned char *bytes,
                                         size_t count, litryn_raster_limits limits,
                                         const unsigned char expected_digest[32],
                                         litryn_raster_image **out, litryn_raster_refusal *why);
/* Each successful retain requires one destroy; borrowed views remain valid until
 * the last destroy. Retaining NULL is invalid; count overflow refuses. */
litryn_result litryn_raster_image_retain(litryn_raster_image *image);
void litryn_raster_image_destroy(litryn_raster_image *image);
litryn_raster_view litryn_raster_image_view(const litryn_raster_image *image);

/* A PNG's, JPEG's or TIFF's pixels, decoded now unless held or kept, on the owner's accounting
 * within its memory limit (LIMIT past it); each success requires one
 * litryn_raster_image_pixels_release, and *rgba stays valid until the last. Released with `keep`,
 * the pixels stay with the owner (cached by its digest: the owner is the file's) until its last
 * destroy; otherwise the last release frees them, so a reader that keeps none (PDF output) holds
 * them only while it reads. INVALID_ARGUMENT for a PDF or SVG. */
litryn_result litryn_raster_image_pixels(litryn_raster_image *image, const unsigned char **rgba);
void litryn_raster_image_pixels_release(litryn_raster_image *image, bool keep);

/* Streams a PNG's, JPEG's or TIFF's pixels a row at a time, top first, each borrowed for the
 * call: a PNG or TIFF unheld decodes through one row (a TIFF one band), never width * height; a
 * JPEG decodes whole and is released. A row's failure stops the stream and is returned. The rows
 * equal the pixels', byte for byte. */
typedef litryn_result (*litryn_raster_row_fn)(void *user, uint32_t y, const unsigned char *rgba);
litryn_result litryn_raster_image_rows(litryn_raster_image *image, litryn_raster_row_fn row,
                                       void *user);

/* zlib's deflate (the pinned zlib 1.3.2) at fixed settings, for PDF output's image samples
 * (text_svg.h's litryn_text_svg_deflate: these three are its begin, write and end): level 6, a
 * 32 KiB window, memory level 8, the default strategy, so the same bytes always make the same
 * stream. Its state is on the allocator given to begin (OUT_OF_MEMORY when it fails); `context`
 * is not read. What it makes is handed to `sink` in pieces of at most 16 KiB. */
litryn_result litryn_raster_deflate_begin(void *context, litryn_allocator allocator, void **stream);
litryn_result
litryn_raster_deflate_write(void *stream, const unsigned char *bytes, size_t count, bool last,
                            litryn_result (*sink)(void *, const unsigned char *, size_t),
                            void *sink_context);
void litryn_raster_deflate_end(void *stream);

#endif
