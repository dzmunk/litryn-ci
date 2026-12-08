#include "raster_image.h"
#include "resource_digest.h"

#include <limits.h>
#include <png.h>
#include <string.h>
#include <zlib.h>

/* Every provider allocation carries its original size at max alignment. The
 * owner itself lives on the heap, so callbacks changing it across libpng's
 * setjmp/longjmp boundary do not invalidate automatic C objects. */
typedef union allocation_header
{
    max_align_t alignment;
    size_t size;
} allocation_header;

struct litryn_raster_image
{
    litryn_allocator allocator;
    litryn_raster_limits limits;
    size_t references;
    unsigned char digest[32];
    unsigned char *encoded;
    size_t encoded_bytes;
    size_t live;
    size_t peak;
    litryn_result failure;
    const unsigned char *input;
    size_t count;
    size_t cursor;
    png_structp png;
    png_infop info;
    /* Decoded pixels, only while acquired or kept (litryn_raster_image_pixels): a PNG's on the
     * owner's accounting, a JPEG's the decoder's. NULL otherwise. */
    unsigned char *rgba;
    size_t rgba_size;
    size_t pixel_users;
    bool keep_pixels;
    /* A PNG decode's destination: a row buffer it streams through (rows set), or the whole. */
    unsigned char *row;
    size_t row_size;
    litryn_raster_row_fn rows;
    void *rows_user;
    /* A PNG with alpha's outline (litryn_raster_view.outline): two per row. */
    uint32_t *outline;
    uint32_t width;
    uint32_t height;
    litryn_raster_format format;
    litryn_jpeg_header jpeg;    /* A JPEG's: its rgba is the decoder's, not owned_allocate's. */
    litryn_image_colour colour; /* A PNG's or JPEG's orientation and colours. */
    litryn_svg_drawing drawing; /* An SVG's: its items, on the caller's allocator. */
    size_t drawing_bytes;
    litryn_tiff_header tiff; /* A TIFF's. */
    /* A TIFF's preview PNG (litryn_raster_view.preview), owned, and while it is made its room. */
    unsigned char *preview;
    size_t preview_bytes, preview_capacity;
    bool opaque;
};

#define TRY_RESULT(expression) \
    do \
    { \
        const litryn_result try_result_ = (expression); \
        if (try_result_ != LITRYN_OK) \
        { \
            return try_result_; \
        } \
    } while (0)

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* The PNG profile (png_header.h, the graph's own reader, so the two never disagree), then every
 * chunk's CRC, then the size against the limits, all before allocation. */
static litryn_result preflight(const unsigned char *bytes, size_t count,
                               litryn_raster_limits limits, uint32_t *width, uint32_t *height,
                               litryn_png_refusal *why)
{
    if (count > limits.encoded_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY_RESULT(litryn_png_profile_read(bytes, count, why));
    /* The profile read every chunk to IEND, which ends the bytes: each length is in bounds. */
    for (size_t cursor = 8; cursor < count;)
    {
        const uint32_t length = be32(bytes + cursor);
        /* crc32_z consumes size_t; no narrowing of hostile chunk lengths. */
        if ((uint32_t)crc32_z(0, bytes + cursor + 4, (size_t)length + 4) !=
            be32(bytes + cursor + 8 + length))
        {
            *why = LITRYN_PNG_DAMAGED;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        cursor += (size_t)length + 12;
    }
    *width = be32(bytes + 16);
    *height = be32(bytes + 20);
    if (*width > limits.dimension || *height > limits.dimension ||
        *height > limits.pixels / *width || *height > SIZE_MAX / 4 / *width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return LITRYN_OK;
}

static void *owned_allocate(litryn_raster_image *image, size_t size)
{
    if (size > SIZE_MAX - sizeof(allocation_header) ||
        size + sizeof(allocation_header) > image->limits.memory_bytes - image->live)
    {
        image->failure = LITRYN_ERROR_LIMIT;
        return NULL;
    }
    const size_t total = size + sizeof(allocation_header);
    void *memory = NULL;
    const litryn_result result =
        litryn_allocate(image->allocator, total, _Alignof(max_align_t), &memory);
    if (result != LITRYN_OK)
    {
        image->failure = result;
        return NULL;
    }
    allocation_header *head = memory;
    head->size = total;
    image->live += total;
    if (image->live > image->peak)
    {
        image->peak = image->live;
    }
    return head + 1;
}

static void owned_free(litryn_raster_image *image, void *memory)
{
    if (memory == NULL)
    {
        return;
    }
    allocation_header *head = (allocation_header *)memory - 1;
    const size_t total = head->size;
    image->live -= total;
    litryn_deallocate(image->allocator, head, total, _Alignof(max_align_t));
}

static png_voidp provider_allocate(png_structp png, png_alloc_size_t size)
{
    litryn_raster_image *image = png_get_mem_ptr(png);
    return owned_allocate(image, size);
}

static void provider_free(png_structp png, png_voidp memory)
{
    owned_free(png_get_mem_ptr(png), memory);
}

static void provider_error(png_structp png, png_const_charp message)
{
    (void)message;
    litryn_raster_image *image = png_get_error_ptr(png);
    if (image->failure == LITRYN_OK)
    {
        image->failure = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    png_longjmp(png, 1);
}

static void provider_warning(png_structp png, png_const_charp message)
{
    /* This closed profile has no recoverable warning. In particular a decoder
     * must not silently salvage a truncated, overlong or corrupt zlib stream. */
    png_error(png, message);
}

static void provider_read(png_structp png, png_bytep output, png_size_t size)
{
    litryn_raster_image *image = png_get_io_ptr(png);
    if (size > image->count - image->cursor)
    {
        png_error(png, "truncated image");
    }
    memcpy(output, image->input + image->cursor, size);
    image->cursor += size;
}

static void decoder_destroy(litryn_raster_image *image)
{
    if (image->png != NULL)
    {
        png_destroy_read_struct(&image->png, &image->info, NULL);
    }
    image->input = NULL;
    image->count = 0;
    image->cursor = 0;
}

static void pixels_free(litryn_raster_image *image)
{
    if (image->format == LITRYN_RASTER_JPEG)
    {
        if (image->rgba)
        {
            litryn_deallocate(image->allocator, image->rgba, image->rgba_size,
                              _Alignof(max_align_t));
            image->live -= image->rgba_size;
        }
    }
    else
    {
        owned_free(image, image->rgba);
    }
    image->rgba = NULL;
}

void litryn_raster_image_destroy(litryn_raster_image *image)
{
    if (image != NULL && --image->references == 0)
    {
        decoder_destroy(image);
        owned_free(image, image->encoded);
        owned_free(image, image->outline);
        owned_free(image, image->preview);
        litryn_svg_release(image->allocator, &image->drawing);
        pixels_free(image);
        litryn_deallocate(image->allocator, image, sizeof(*image), _Alignof(litryn_raster_image));
    }
}

litryn_result litryn_raster_image_retain(litryn_raster_image *image)
{
    if (image == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (image->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++image->references;
    return LITRYN_OK;
}

/* A JPEG: its header read and its size bounded before allocation, its exact bytes copied, then
 * every byte decoded within the memory the copy leaves. */
static litryn_result jpeg_create(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, litryn_raster_limits limits,
                                 const unsigned char expected_digest[32], litryn_raster_image **out,
                                 litryn_raster_refusal *refusal)
{
    litryn_jpeg_refusal *why = &refusal->jpeg;
    if (count > limits.encoded_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_jpeg_header header;
    litryn_result result = litryn_jpeg_header_read(bytes, count, &header);
    if (result != LITRYN_OK)
    {
        *why = header.refusal;
        refusal->header = true;
        return result;
    }
    litryn_image_colour colour;
    result = litryn_image_colour_read(allocator, bytes, count, &colour, &refusal->colour);
    if (result != LITRYN_OK)
    {
        refusal->header = result == LITRYN_ERROR_INVALID_ARGUMENT;
        return result;
    }
    if (header.width > limits.dimension || header.height > limits.dimension ||
        header.height > limits.pixels / header.width || header.height > SIZE_MAX / 4 / header.width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char digest[32];
    TRY_RESULT(litryn_resource_digest(bytes, count, digest));
    if (expected_digest != NULL && memcmp(digest, expected_digest, sizeof(digest)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t pixels = (size_t)header.width * header.height * 4;
    if (limits.memory_bytes < sizeof(litryn_raster_image))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    TRY_RESULT(litryn_allocate(allocator, sizeof(litryn_raster_image),
                               _Alignof(litryn_raster_image), &memory));
    litryn_raster_image *image = memory;
    *image = (litryn_raster_image){.allocator = allocator,
                                   .limits = limits,
                                   .references = 1,
                                   .encoded_bytes = count,
                                   .live = sizeof(*image),
                                   .peak = sizeof(*image),
                                   .width = header.width,
                                   .height = header.height,
                                   .format = LITRYN_RASTER_JPEG,
                                   .colour = colour};
    memcpy(image->digest, digest, sizeof(digest));
    image->encoded = owned_allocate(image, count);
    if (image->encoded == NULL)
    {
        result = image->failure;
        litryn_raster_image_destroy(image);
        return result;
    }
    memcpy(image->encoded, bytes, count);
    size_t peak = 0;
    /* Checked whole, every entropy bit, with no samples or pixels made: nothing reads the pixels
     * until asked (litryn_raster_image_pixels). */
    result = litryn_jpeg_decode(allocator, image->encoded, count, limits.memory_bytes - image->live,
                                &image->jpeg, NULL, &peak);
    if (image->live + peak > image->peak)
    {
        image->peak = image->live + peak;
    }
    if (result != LITRYN_OK)
    {
        *why = image->jpeg.refusal;
        litryn_raster_image_destroy(image);
        return result;
    }
    image->rgba_size = pixels;
    *out = image;
    return LITRYN_OK;
}

/* A PDF: its size bounded, its structure read through its first page, its exact bytes kept. */
static litryn_result pdf_create(litryn_allocator allocator, const unsigned char *bytes,
                                size_t count, litryn_raster_limits limits,
                                const unsigned char expected_digest[32], litryn_raster_image **out,
                                litryn_pdf_refusal *why)
{
    if (count > limits.encoded_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_pdf_page page;
    litryn_pdf_refusal refused = LITRYN_PDF_ADMITTED;
    litryn_result result = litryn_pdf_page_read(allocator, bytes, count, 1, LITRYN_PDF_CROP,
                                                limits.memory_bytes, false, &page, &refused);
    if (result == LITRYN_ERROR_INVALID_ARGUMENT || result == LITRYN_ERROR_LIMIT)
    {
        /* What a page holds is refused where an image names it, located (publishing graph). */
        if (refused == LITRYN_PDF_MALFORMED || refused == LITRYN_PDF_ENCRYPTED ||
            refused == LITRYN_PDF_BOUND)
        {
            *why = refused;
            return result;
        }
        result = LITRYN_OK;
    }
    TRY_RESULT(result);
    unsigned char digest[32];
    TRY_RESULT(litryn_resource_digest(bytes, count, digest));
    if (expected_digest != NULL && memcmp(digest, expected_digest, sizeof(digest)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (limits.memory_bytes < sizeof(litryn_raster_image))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    TRY_RESULT(litryn_allocate(allocator, sizeof(litryn_raster_image),
                               _Alignof(litryn_raster_image), &memory));
    litryn_raster_image *image = memory;
    *image = (litryn_raster_image){.allocator = allocator,
                                   .limits = limits,
                                   .references = 1,
                                   .encoded_bytes = count,
                                   .live = sizeof(*image),
                                   .peak = sizeof(*image),
                                   .format = LITRYN_RASTER_PDF};
    memcpy(image->digest, digest, sizeof(digest));
    image->encoded = owned_allocate(image, count ? count : 1);
    if (image->encoded == NULL)
    {
        result = image->failure;
        litryn_raster_image_destroy(image);
        return result;
    }
    memcpy(image->encoded, bytes, count);
    *out = image;
    return LITRYN_OK;
}

/* An SVG: its size bounded, its drawing read whole within the memory limit, its bytes kept. */
static litryn_result svg_create(litryn_allocator allocator, const unsigned char *bytes,
                                size_t count, litryn_raster_limits limits,
                                const unsigned char expected_digest[32], litryn_raster_image **out,
                                litryn_svg_refusal *why)
{
    if (count > limits.encoded_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char digest[32];
    TRY_RESULT(litryn_resource_digest(bytes, count, digest));
    if (expected_digest != NULL && memcmp(digest, expected_digest, sizeof(digest)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (limits.memory_bytes < sizeof(litryn_raster_image) + count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_svg_drawing drawing;
    litryn_result result = litryn_svg_read(
        allocator, bytes, count, limits.memory_bytes - sizeof(litryn_raster_image) - count,
        LITRYN_SVG_ITEMS, true, &drawing, why);
    if (result == LITRYN_ERROR_INVALID_ARGUMENT && *why != LITRYN_SVG_MALFORMED)
    {
        /* What the file holds that a placed SVG does not draw is refused where an image names
         * it (the publishing graph, with its own problem); the file is kept, drawing nothing. */
        *why = LITRYN_SVG_ADMITTED;
        result = LITRYN_OK;
    }
    TRY_RESULT(result);
    void *memory = NULL;
    result = litryn_allocate(allocator, sizeof(litryn_raster_image), _Alignof(litryn_raster_image),
                             &memory);
    if (result != LITRYN_OK)
    {
        litryn_svg_release(allocator, &drawing);
        return result;
    }
    litryn_raster_image *image = memory;
    const size_t held = drawing.item_capacity * sizeof(litryn_svg_item) +
                        drawing.segment_capacity * sizeof(litryn_path_segment);
    *image = (litryn_raster_image){.allocator = allocator,
                                   .limits = limits,
                                   .references = 1,
                                   .encoded_bytes = count,
                                   .live = sizeof(*image) + held,
                                   .peak = sizeof(*image) + drawing.peak_bytes,
                                   .format = LITRYN_RASTER_SVG,
                                   .drawing = drawing,
                                   .drawing_bytes = held};
    memcpy(image->digest, digest, sizeof(digest));
    image->encoded = owned_allocate(image, count ? count : 1);
    if (image->encoded == NULL)
    {
        result = image->failure;
        litryn_raster_image_destroy(image);
        return result;
    }
    memcpy(image->encoded, bytes, count);
    *out = image;
    return LITRYN_OK;
}

/* The rows the picture shows: its height, or its width when its orientation turns it. */
static uint32_t shown_rows(const litryn_raster_image *image)
{
    return image->colour.orientation >= 5 ? image->width : image->height;
}

/* One row of a PNG with alpha traced into the outline of the picture as shown: its first column
 * whose alpha is not zero and one past its last, both zero for a row with none. Unturned, stored
 * row y is shown as row y (orientations 1, 2) or from the bottom (3, 4), mirrored for 2 and 3;
 * turned (5 to 8), stored column x is shown as row x (5, 6) or from the bottom (7, 8), and row y
 * as column y (5, 8) or from the right (6, 7), so each shown row's span grows as rows arrive
 * (outline_end finishes them). */
static litryn_result trace(void *user, uint32_t y, const unsigned char *rgba)
{
    litryn_raster_image *image = user;
    const unsigned o = image->colour.orientation;
    const uint32_t w = image->width, h = image->height;
    if (o >= 5)
    {
        const uint32_t column = o == 5 || o == 8 ? y : h - 1 - y;
        for (uint32_t x = 0; x < w; ++x)
        {
            if (rgba[(size_t)x * 4 + 3])
            {
                uint32_t *span = image->outline + (size_t)(o <= 6 ? x : w - 1 - x) * 2;
                span[0] = column < span[0] ? column : span[0];
                span[1] = column + 1 > span[1] ? column + 1 : span[1];
            }
        }
        return LITRYN_OK;
    }
    uint32_t first = 0;
    uint32_t end = 0;
    for (uint32_t x = 0; x < w; ++x)
    {
        if (rgba[(size_t)x * 4 + 3])
        {
            first = end ? first : x;
            end = x + 1;
        }
    }
    if (end && (o == 2 || o == 3))
    {
        const uint32_t mirrored = w - end;
        end = w - first;
        first = mirrored;
    }
    const size_t row = o == 3 || o == 4 ? h - 1 - y : y;
    image->outline[row * 2] = first;
    image->outline[row * 2 + 1] = end;
    return LITRYN_OK;
}

/* A turned outline's spans begin empty (first past every column) and end with none as zero. */
static void outline_start(litryn_raster_image *image)
{
    for (uint32_t r = 0; image->colour.orientation >= 5 && r < image->width; ++r)
    {
        image->outline[(size_t)r * 2] = UINT32_MAX;
        image->outline[(size_t)r * 2 + 1] = 0;
    }
}

static void outline_end(litryn_raster_image *image)
{
    for (uint32_t r = 0; image->colour.orientation >= 5 && r < image->width; ++r)
    {
        if (!image->outline[(size_t)r * 2 + 1])
        {
            image->outline[(size_t)r * 2] = 0;
        }
    }
}

/* Decodes the PNG the owner keeps through libpng to straight 8-bit RGBA, top-left first, into
 * `whole` (width * height * 4) when given, otherwise through a buffer of its own, handing each row
 * to `row` when given. libpng's transforms make every form RGBA: a palette and grey below 8 bits
 * expanded, tRNS made alpha, 16 bits scaled to 8 (rounded, v * 255 / 65535), grey made RGB and
 * an opaque form given alpha 255. A non-interlaced file streams through one row; an interlaced
 * one (Adam7) needs its whole picture while its passes fill it, the transient state D11 accepts,
 * and hands its rows after the last. libpng sees only IHDR, PLTE, tRNS, IDAT and IEND: every
 * other chunk is the profile's (png_header.h) and is skipped unread, so none can warn. The file
 * was read whole once at admission, so a later decode refuses only for memory. */
static litryn_result png_decode(litryn_raster_image *image, unsigned char *whole,
                                litryn_raster_row_fn row, void *user)
{
    image->failure = LITRYN_OK;
    image->cursor = 0;
    image->count = image->encoded_bytes;
    image->input = image->encoded;
    image->rows = row;
    image->rows_user = user;
    image->row = NULL;
    image->row_size = 0;
    image->png =
        png_create_read_struct_2(PNG_LIBPNG_VER_STRING, image, provider_error, provider_warning,
                                 image, provider_allocate, provider_free);
    if (image->png == NULL)
    {
        const litryn_result failure =
            image->failure == LITRYN_OK ? LITRYN_ERROR_OUT_OF_MEMORY : image->failure;
        image->failure = LITRYN_OK;
        return failure;
    }
    /* No automatic object changes between here and a longjmp back: the owner holds the state. */
    unsigned char *const into = whole;
    if (setjmp(png_jmpbuf(image->png)) != 0)
    {
        const litryn_result failure = image->failure;
        image->failure = LITRYN_OK;
        decoder_destroy(image);
        owned_free(image, image->row);
        image->row = NULL;
        return failure;
    }
    image->info = png_create_info_struct(image->png);
    if (image->info == NULL)
    {
        png_error(image->png, "image info allocation");
    }
    png_set_read_fn(image->png, image, provider_read);
    png_set_user_limits(image->png, image->width, image->height);
    png_set_crc_action(image->png, PNG_CRC_ERROR_QUIT, PNG_CRC_ERROR_QUIT);
    png_set_keep_unknown_chunks(image->png, PNG_HANDLE_CHUNK_NEVER, NULL, -1);
    png_read_info(image->png, image->info);
    const int colour = png_get_color_type(image->png, image->info);
    const int depth = png_get_bit_depth(image->png, image->info);
    const bool keyed = png_get_valid(image->png, image->info, PNG_INFO_tRNS) != 0;
    if (colour == PNG_COLOR_TYPE_PALETTE)
    {
        png_set_palette_to_rgb(image->png);
    }
    if (colour == PNG_COLOR_TYPE_GRAY && depth < 8)
    {
        png_set_expand_gray_1_2_4_to_8(image->png);
    }
    if (keyed)
    {
        png_set_tRNS_to_alpha(image->png);
    }
    if (depth == 16)
    {
        png_set_scale_16(image->png);
    }
    if (colour == PNG_COLOR_TYPE_GRAY || colour == PNG_COLOR_TYPE_GRAY_ALPHA)
    {
        png_set_gray_to_rgb(image->png);
    }
    if (!(colour & PNG_COLOR_MASK_ALPHA) && !keyed)
    {
        png_set_add_alpha(image->png, 255, PNG_FILLER_AFTER);
    }
    const int passes = png_set_interlace_handling(image->png);
    png_read_update_info(image->png, image->info);
    const size_t stride = (size_t)image->width * 4;
    if (png_get_rowbytes(image->png, image->info) != stride)
    {
        png_error(image->png, "image row size");
    }
    unsigned char *buffer = into;
    if (buffer == NULL)
    {
        image->row_size = passes > 1 ? image->rgba_size : stride;
        image->row = owned_allocate(image, image->row_size);
        if (image->row == NULL)
        {
            png_longjmp(image->png, 1);
        }
        buffer = image->row;
    }
    for (int pass = 0; pass < passes; ++pass)
    {
        for (uint32_t y = 0; y < image->height; ++y)
        {
            /* Interlaced, each pass refines the whole picture in place. */
            unsigned char *at = into || passes > 1 ? buffer + (size_t)y * stride : buffer;
            png_read_row(image->png, at, NULL);
            if (passes == 1 && image->rows != NULL)
            {
                const litryn_result handed = image->rows(image->rows_user, y, at);
                if (handed != LITRYN_OK)
                {
                    image->failure = handed;
                    png_longjmp(image->png, 1);
                }
            }
        }
    }
    png_read_end(image->png, image->info);
    if (image->cursor != image->count)
    {
        png_error(image->png, "image trailing data");
    }
    for (uint32_t y = 0; passes > 1 && image->rows != NULL && y < image->height; ++y)
    {
        const litryn_result handed = image->rows(image->rows_user, y, buffer + (size_t)y * stride);
        if (handed != LITRYN_OK)
        {
            image->failure = handed;
            png_longjmp(image->png, 1);
        }
    }
    decoder_destroy(image);
    owned_free(image, image->row);
    image->row = NULL;
    return LITRYN_OK;
}

/* A TIFF's pixels decoded through its band (tiff.h) and made straight 8-bit RGBA a row at a time
 * (litryn_tiff_rgba): into `whole` when given, each row handed to `row` when given. The decoder's
 * working memory is within what the owner's limit leaves. */
typedef struct tiff_rows
{
    litryn_raster_image *image;
    unsigned char *whole, *line;
    litryn_raster_row_fn row;
    void *user;
} tiff_rows;

static litryn_result tiff_row(void *user, uint32_t y, const unsigned char *samples)
{
    tiff_rows *t = user;
    const size_t stride = (size_t)t->image->width * 4;
    unsigned char *rgba = t->whole ? t->whole + y * stride : t->line;
    litryn_tiff_rgba(&t->image->tiff, samples, rgba);
    return t->row ? t->row(t->user, y, rgba) : LITRYN_OK;
}

static litryn_result tiff_decode(litryn_raster_image *image, unsigned char *whole,
                                 litryn_raster_row_fn row, void *user, litryn_tiff_refusal *why)
{
    tiff_rows t = {image, whole, NULL, row, user};
    if (!whole)
    {
        t.line = owned_allocate(image, (size_t)image->width * 4);
        if (!t.line)
        {
            const litryn_result failure = image->failure;
            image->failure = LITRYN_OK;
            return failure;
        }
    }
    if (image->limits.memory_bytes < image->live)
    {
        owned_free(image, t.line);
        return LITRYN_ERROR_LIMIT;
    }
    size_t peak = 0;
    const litryn_result result =
        litryn_tiff_decode(image->allocator, image->encoded, image->encoded_bytes, &image->tiff,
                           image->limits.memory_bytes - image->live, tiff_row, &t, &peak, why);
    if (image->live + peak > image->peak)
    {
        image->peak = image->live + peak;
    }
    owned_free(image, t.line);
    return result;
}

/* The preview PNG as it is made: appended to the owner's room, doubled as it fills. */
static litryn_result preview_append(void *context, const unsigned char *bytes, size_t count)
{
    litryn_raster_image *image = context;
    if (count > image->preview_capacity - image->preview_bytes)
    {
        size_t capacity = image->preview_capacity ? image->preview_capacity : 4096;
        while (capacity - image->preview_bytes < count)
        {
            if (capacity > SIZE_MAX / 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            capacity *= 2;
        }
        unsigned char *grown = owned_allocate(image, capacity);
        if (!grown)
        {
            const litryn_result failure = image->failure;
            image->failure = LITRYN_OK;
            return failure;
        }
        if (image->preview_bytes)
        {
            memcpy(grown, image->preview, image->preview_bytes);
        }
        owned_free(image, image->preview);
        image->preview = grown;
        image->preview_capacity = capacity;
    }
    memcpy(image->preview + image->preview_bytes, bytes, count);
    image->preview_bytes += count;
    return LITRYN_OK;
}

static void put_be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/* A chunk's length and type, its data from `start` already appended, then its CRC. */
static litryn_result preview_chunk_end(litryn_raster_image *image, size_t start)
{
    const size_t length = image->preview_bytes - start - 8;
    if (length > 0x7fffffffu)
    {
        return LITRYN_ERROR_LIMIT; /* PNG's own bound on a chunk. */
    }
    put_be32(image->preview + start, (uint32_t)length);
    unsigned char crc[4];
    put_be32(crc, (uint32_t)crc32_z(0, image->preview + start + 4, length + 4));
    return preview_append(image, crc, 4);
}

static litryn_result preview_chunk_start(litryn_raster_image *image, const char type[4],
                                         size_t *start)
{
    *start = image->preview_bytes;
    const unsigned char head[8] = {0,
                                   0,
                                   0,
                                   0,
                                   (unsigned char)type[0],
                                   (unsigned char)type[1],
                                   (unsigned char)type[2],
                                   (unsigned char)type[3]};
    return preview_append(image, head, 8);
}

/* The preview's rows as they are decoded: grey or RGB, with alpha when the TIFF has one, each row
 * given the PNG filter whose bytes, read as signed, sum smallest (PNG's own heuristic) and
 * compressed by zlib at the provider's fixed settings; the outline traced and opacity read on the
 * way. */
typedef struct preview_writer
{
    litryn_raster_image *image;
    void *z;
    unsigned char *above, *line, *trial, *best;
    size_t length, bpp;
} preview_writer;

static unsigned char paeth(unsigned char a, unsigned char b, unsigned char c)
{
    const int p = (int)a + b - c;
    const int pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static litryn_result preview_row(void *user, uint32_t y, const unsigned char *rgba)
{
    preview_writer *p = user;
    litryn_raster_image *image = p->image;
    const bool grey = image->tiff.colours == 1, alpha = image->tiff.alpha;
    for (size_t x = 0, at = 0; x < image->width; ++x)
    {
        const unsigned char *pixel = rgba + x * 4;
        p->line[at++] = pixel[0];
        if (!grey)
        {
            p->line[at++] = pixel[1];
            p->line[at++] = pixel[2];
        }
        if (alpha)
        {
            p->line[at++] = pixel[3];
            image->opaque = image->opaque && pixel[3] == 255;
        }
    }
    if (image->outline)
    {
        TRY_RESULT(trace(image, y, rgba));
    }
    uint64_t least = UINT64_MAX;
    for (unsigned type = 0; type < 5; ++type)
    {
        uint64_t sum = 0;
        p->trial[0] = (unsigned char)type;
        for (size_t i = 0; i < p->length; ++i)
        {
            const unsigned char a = i >= p->bpp ? p->line[i - p->bpp] : 0;
            const unsigned char b = p->above[i];
            const unsigned char c = i >= p->bpp ? p->above[i - p->bpp] : 0;
            const unsigned char predicted = type == 0   ? 0
                                            : type == 1 ? a
                                            : type == 2 ? b
                                            : type == 3 ? (unsigned char)((a + b) / 2)
                                                        : paeth(a, b, c);
            const unsigned char v = (unsigned char)(p->line[i] - predicted);
            p->trial[i + 1] = v;
            sum += v < 128 ? v : 256u - v;
        }
        if (sum < least)
        {
            least = sum;
            memcpy(p->best, p->trial, p->length + 1);
        }
    }
    memcpy(p->above, p->line, p->length);
    return litryn_raster_deflate_write(p->z, p->best, p->length + 1, y + 1 == image->height,
                                       preview_append, image);
}

/* The PNG an admitted TIFF is previewed as, made from one decode that also checks every byte,
 * traces a TIFF with alpha's outline and reads whether every pixel is opaque. */
static litryn_result preview_make(litryn_raster_image *image, litryn_tiff_refusal *why)
{
    const bool grey = image->tiff.colours == 1, alpha = image->tiff.alpha;
    preview_writer p = {.image = image, .bpp = (grey ? 1u : 3u) + alpha};
    if (image->width > (SIZE_MAX - 1) / 4 / p.bpp)
    {
        return LITRYN_ERROR_LIMIT;
    }
    p.length = (size_t)image->width * p.bpp;
    static const unsigned char signature[8] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    size_t start = 0;
    litryn_result r = preview_append(image, signature, 8);
    r = r == LITRYN_OK ? preview_chunk_start(image, "IHDR", &start) : r;
    unsigned char header[13] = {
        0, 0, 0, 0, 0, 0, 0, 0, 8, (unsigned char)(grey ? (alpha ? 4 : 0) : (alpha ? 6 : 2)),
        0, 0, 0};
    put_be32(header, image->width);
    put_be32(header + 4, image->height);
    r = r == LITRYN_OK ? preview_append(image, header, 13) : r;
    r = r == LITRYN_OK ? preview_chunk_end(image, start) : r;
    if (r == LITRYN_OK && image->colour.space == LITRYN_IMAGE_ICC && image->tiff.colours != 4)
    {
        /* The profile as iCCP, so the browser shows the colours PDF output states; a CMYK
         * profile has no place in a PNG, whose pixels are then a JPEG's CMYK as painted. */
        static const unsigned char name[13] = "ICC Profile\0";
        r = preview_chunk_start(image, "iCCP", &start);
        r = r == LITRYN_OK ? preview_append(image, name, 13) : r;
        void *z = NULL;
        r = r == LITRYN_OK ? litryn_raster_deflate_begin(NULL, image->allocator, &z) : r;
        if (r == LITRYN_OK)
        {
            r = litryn_raster_deflate_write(z, image->encoded + image->colour.offset,
                                            image->colour.length, true, preview_append, image);
            litryn_raster_deflate_end(z);
        }
        r = r == LITRYN_OK ? preview_chunk_end(image, start) : r;
    }
    r = r == LITRYN_OK ? preview_chunk_start(image, "IDAT", &start) : r;
    unsigned char *rows = NULL;
    if (r == LITRYN_OK)
    {
        rows = owned_allocate(image, 4 * (p.length + 1));
        r = rows ? LITRYN_OK : image->failure;
        image->failure = LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        p.above = rows;
        p.line = rows + p.length + 1;
        p.trial = p.line + p.length + 1;
        p.best = p.trial + p.length + 1;
        memset(p.above, 0, p.length);
        r = litryn_raster_deflate_begin(NULL, image->allocator, &p.z);
    }
    image->opaque = true;
    if (r == LITRYN_OK)
    {
        r = tiff_decode(image, NULL, preview_row, &p, why);
        litryn_raster_deflate_end(p.z);
    }
    owned_free(image, rows);
    r = r == LITRYN_OK ? preview_chunk_end(image, start) : r;
    r = r == LITRYN_OK ? preview_chunk_start(image, "IEND", &start) : r;
    return r == LITRYN_OK ? preview_chunk_end(image, start) : r;
}

/* A TIFF: its header read and its size bounded before allocation, its exact bytes copied, then
 * every strip or tile decoded within the memory the copy leaves, making its preview. */
static litryn_result tiff_create(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, litryn_raster_limits limits,
                                 const unsigned char expected_digest[32], litryn_raster_image **out,
                                 litryn_raster_refusal *refusal)
{
    if (count > limits.encoded_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_tiff_header header;
    if (litryn_tiff_header_read(bytes, count, &header) != LITRYN_OK)
    {
        refusal->tiff = header.refusal;
        refusal->header = true;
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_image_colour colour;
    litryn_result result =
        litryn_image_colour_read(allocator, bytes, count, &colour, &refusal->colour);
    if (result != LITRYN_OK)
    {
        refusal->header = result == LITRYN_ERROR_INVALID_ARGUMENT;
        return result;
    }
    if (header.width > limits.dimension || header.height > limits.dimension ||
        header.height > limits.pixels / header.width || header.height > SIZE_MAX / 4 / header.width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char digest[32];
    TRY_RESULT(litryn_resource_digest(bytes, count, digest));
    if (expected_digest != NULL && memcmp(digest, expected_digest, sizeof(digest)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (limits.memory_bytes < sizeof(litryn_raster_image))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    TRY_RESULT(litryn_allocate(allocator, sizeof(litryn_raster_image),
                               _Alignof(litryn_raster_image), &memory));
    litryn_raster_image *image = memory;
    *image = (litryn_raster_image){.allocator = allocator,
                                   .limits = limits,
                                   .references = 1,
                                   .encoded_bytes = count,
                                   .live = sizeof(*image),
                                   .peak = sizeof(*image),
                                   .rgba_size = (size_t)header.width * header.height * 4,
                                   .width = header.width,
                                   .height = header.height,
                                   .format = LITRYN_RASTER_TIFF,
                                   .colour = colour,
                                   .tiff = header};
    memcpy(image->digest, digest, sizeof(digest));
    image->encoded = owned_allocate(image, count);
    if (image->encoded && header.alpha)
    {
        const size_t rows = shown_rows(image);
        if (rows > SIZE_MAX / 2 / sizeof(uint32_t))
        {
            image->failure = LITRYN_ERROR_LIMIT;
        }
        else
        {
            image->outline = owned_allocate(image, rows * 2 * sizeof(uint32_t));
        }
    }
    if (!image->encoded || (header.alpha && !image->outline))
    {
        result = image->failure;
        litryn_raster_image_destroy(image);
        return result;
    }
    memcpy(image->encoded, bytes, count);
    if (image->outline)
    {
        outline_start(image);
    }
    result = preview_make(image, &refusal->tiff);
    if (result != LITRYN_OK)
    {
        litryn_raster_image_destroy(image);
        return result;
    }
    if (image->outline)
    {
        outline_end(image);
    }
    *out = image;
    return LITRYN_OK;
}

litryn_result litryn_raster_image_create(litryn_allocator allocator, const unsigned char *bytes,
                                         size_t count, litryn_raster_limits limits,
                                         const unsigned char expected_digest[32],
                                         litryn_raster_image **out, litryn_raster_refusal *why)
{
    if (!litryn_allocator_is_valid(allocator) || bytes == NULL || out == NULL ||
        limits.encoded_bytes == 0 || limits.pixels == 0 || limits.memory_bytes == 0 ||
        limits.dimension == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_raster_refusal ignored;
    why = why ? why : &ignored;
    *why = (litryn_raster_refusal){.jpeg = LITRYN_JPEG_ADMITTED,
                                   .pdf = LITRYN_PDF_ADMITTED,
                                   .svg = LITRYN_SVG_ADMITTED,
                                   .png = LITRYN_PNG_ADMITTED,
                                   .tiff = LITRYN_TIFF_ADMITTED,
                                   .colour = LITRYN_IMAGE_COLOUR_ADMITTED,
                                   .header = false};
    if (litryn_jpeg_signature(bytes, count))
    {
        return jpeg_create(allocator, bytes, count, limits, expected_digest, out, why);
    }
    if (litryn_tiff_signature(bytes, count))
    {
        return tiff_create(allocator, bytes, count, limits, expected_digest, out, why);
    }
    if (litryn_pdf_signature(bytes, count))
    {
        return pdf_create(allocator, bytes, count, limits, expected_digest, out, &why->pdf);
    }
    if (litryn_svg_signature(bytes, count))
    {
        return svg_create(allocator, bytes, count, limits, expected_digest, out, &why->svg);
    }
    uint32_t width = 0;
    uint32_t height = 0;
    litryn_result result = preflight(bytes, count, limits, &width, &height, &why->png);
    if (result != LITRYN_OK)
    {
        why->header = why->png != LITRYN_PNG_DAMAGED;
        return result;
    }
    litryn_image_colour colour;
    result = litryn_image_colour_read(allocator, bytes, count, &colour, &why->colour);
    if (result != LITRYN_OK)
    {
        why->header = result == LITRYN_ERROR_INVALID_ARGUMENT;
        return result;
    }
    unsigned char digest[32];
    result = litryn_resource_digest(bytes, count, digest);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (expected_digest != NULL && memcmp(digest, expected_digest, sizeof(digest)) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (limits.memory_bytes < sizeof(litryn_raster_image) ||
        (size_t)width * height * 4 > limits.memory_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    result = litryn_allocate(allocator, sizeof(litryn_raster_image), _Alignof(litryn_raster_image),
                             &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    litryn_raster_image *image = memory;
    *image = (litryn_raster_image){.allocator = allocator,
                                   .limits = limits,
                                   .references = 1,
                                   .encoded_bytes = count,
                                   .live = sizeof(*image),
                                   .peak = sizeof(*image),
                                   .input = bytes,
                                   .count = count,
                                   .rgba_size = (size_t)width * height * 4,
                                   .width = width,
                                   .height = height,
                                   .colour = colour};
    memcpy(image->digest, digest, sizeof(digest));
    image->encoded = owned_allocate(image, count);
    if (image->encoded == NULL)
    {
        result = image->failure;
        litryn_raster_image_destroy(image);
        return result;
    }
    memcpy(image->encoded, bytes, count);
    image->input = image->encoded;
    image->format = LITRYN_RASTER_PNG;
    /* Every row decoded once through a row buffer, so the whole file is checked, and a picture
     * with alpha traces its outline as it goes; no picture is kept (I2). */
    litryn_png_header header;
    const bool alpha =
        litryn_png_header_read(image->encoded, count, &header) == LITRYN_OK && header.transparent;
    if (alpha)
    {
        const size_t rows = shown_rows(image); /* A size_t: the check stays on narrow hosts. */
        if (rows > SIZE_MAX / 2 / sizeof(uint32_t))
        {
            litryn_raster_image_destroy(image);
            return LITRYN_ERROR_LIMIT;
        }
        image->outline = owned_allocate(image, rows * 2 * sizeof(uint32_t));
        if (image->outline == NULL)
        {
            result = image->failure;
            litryn_raster_image_destroy(image);
            return result;
        }
        outline_start(image);
    }
    result = png_decode(image, NULL, alpha ? trace : NULL, image);
    if (result == LITRYN_OK && alpha)
    {
        outline_end(image);
    }
    if (result != LITRYN_OK)
    {
        /* The profile and every CRC read: what libpng refuses is the compressed data. */
        why->png = result == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_PNG_DAMAGED : why->png;
        litryn_raster_image_destroy(image);
        return result;
    }
    *out = image;
    return LITRYN_OK;
}

litryn_result litryn_raster_image_rows(litryn_raster_image *image, litryn_raster_row_fn row,
                                       void *user)
{
    if (image == NULL || row == NULL ||
        (image->format != LITRYN_RASTER_PNG && image->format != LITRYN_RASTER_JPEG &&
         image->format != LITRYN_RASTER_TIFF))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (image->format == LITRYN_RASTER_PNG && image->rgba == NULL)
    {
        return png_decode(image, NULL, row, user);
    }
    if (image->format == LITRYN_RASTER_TIFF && image->rgba == NULL)
    {
        return tiff_decode(image, NULL, row, user, NULL);
    }
    const unsigned char *rgba = NULL;
    TRY_RESULT(litryn_raster_image_pixels(image, &rgba));
    litryn_result result = LITRYN_OK;
    for (uint32_t y = 0; y < image->height && result == LITRYN_OK; ++y)
    {
        result = row(user, y, rgba + (size_t)y * image->width * 4);
    }
    litryn_raster_image_pixels_release(image, false);
    return result;
}

litryn_result litryn_raster_image_pixels(litryn_raster_image *image, const unsigned char **rgba)
{
    if (image == NULL || rgba == NULL ||
        (image->format != LITRYN_RASTER_PNG && image->format != LITRYN_RASTER_JPEG &&
         image->format != LITRYN_RASTER_TIFF) ||
        image->pixel_users == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (image->rgba == NULL && image->format != LITRYN_RASTER_JPEG)
    {
        unsigned char *whole = owned_allocate(image, image->rgba_size);
        if (whole == NULL)
        {
            const litryn_result failure = image->failure;
            image->failure = LITRYN_OK;
            return failure;
        }
        const litryn_result result = image->format == LITRYN_RASTER_PNG
                                         ? png_decode(image, whole, NULL, NULL)
                                         : tiff_decode(image, whole, NULL, NULL, NULL);
        if (result != LITRYN_OK)
        {
            owned_free(image, whole);
            return result;
        }
        image->rgba = whole;
    }
    else if (image->rgba == NULL)
    {
        litryn_jpeg_header header;
        unsigned char *whole = NULL;
        size_t peak = 0;
        if (image->limits.memory_bytes < image->live)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY_RESULT(litryn_jpeg_decode(image->allocator, image->encoded, image->encoded_bytes,
                                      image->limits.memory_bytes - image->live, &header, &whole,
                                      &peak));
        if (image->live + peak > image->peak)
        {
            image->peak = image->live + peak;
        }
        image->rgba = whole;
        image->live += image->rgba_size;
    }
    ++image->pixel_users;
    *rgba = image->rgba;
    return LITRYN_OK;
}

void litryn_raster_image_pixels_release(litryn_raster_image *image, bool keep)
{
    if (image == NULL || image->pixel_users == 0)
    {
        return;
    }
    image->keep_pixels = image->keep_pixels || keep;
    if (--image->pixel_users == 0 && !image->keep_pixels)
    {
        pixels_free(image);
    }
}

litryn_raster_view litryn_raster_image_view(const litryn_raster_image *image)
{
    if (image == NULL)
    {
        return (litryn_raster_view){0};
    }
    litryn_raster_view view = {
        .rgba = image->rgba,
        .outline = image->outline,
        .encoded = image->encoded,
        .encoded_bytes = image->encoded_bytes,
        .image_bytes =
            image->format == LITRYN_RASTER_JPEG ? image->jpeg.length : image->encoded_bytes,
        /* A PDF has no pixels: width and height zero. */
        .bytes = image->rgba_size,
        .retained_bytes = image->live,
        .peak_bytes = image->peak,
        .width = image->width,
        .height = image->height,
        .format = image->format,
        .components = image->format == LITRYN_RASTER_JPEG   ? image->jpeg.components
                      : image->format == LITRYN_RASTER_TIFF ? image->tiff.colours
                      : image->format == LITRYN_RASTER_PDF  ? 0
                                                            : 4,
        .colour = image->jpeg.colour,
        .inverted = image->jpeg.adobe,
        .image_colour = image->colour,
        .drawing = image->format == LITRYN_RASTER_SVG ? &image->drawing : NULL,
        .preview = image->preview,
        .preview_bytes = image->preview_bytes,
        .opaque = image->format == LITRYN_RASTER_TIFF && image->opaque};
    memcpy(view.digest, image->digest, sizeof(view.digest));
    return view;
}

/* zlib's deflate for PDF image samples: its allocations on the caller's allocator, each with its
 * size before it (zlib frees by pointer alone). */
typedef struct deflate_state_owner
{
    litryn_allocator allocator;
    z_stream z;
    bool started;
    unsigned char out[16384];
} deflate_state_owner;

static voidpf deflate_allocate(voidpf opaque, uInt items, uInt size)
{
    deflate_state_owner *d = opaque;
    if (size && items > (SIZE_MAX - sizeof(allocation_header)) / size)
    {
        return Z_NULL;
    }
    const size_t total = (size_t)items * size + sizeof(allocation_header);
    void *memory = NULL;
    if (litryn_allocate(d->allocator, total, _Alignof(max_align_t), &memory) != LITRYN_OK)
    {
        return Z_NULL;
    }
    allocation_header *head = memory;
    head->size = total;
    return head + 1;
}

static void deflate_free(voidpf opaque, voidpf memory)
{
    deflate_state_owner *d = opaque;
    if (memory)
    {
        allocation_header *head = (allocation_header *)memory - 1;
        litryn_deallocate(d->allocator, head, head->size, _Alignof(max_align_t));
    }
}

litryn_result litryn_raster_deflate_begin(void *context, litryn_allocator allocator, void **stream)
{
    (void)context;
    if (!stream || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    deflate_state_owner *d = NULL;
    const litryn_result held =
        litryn_allocate(allocator, sizeof(*d), _Alignof(deflate_state_owner), (void **)&d);
    if (held != LITRYN_OK)
    {
        return held;
    }
    memset(d, 0, sizeof(*d));
    d->allocator = allocator;
    d->z.zalloc = deflate_allocate;
    d->z.zfree = deflate_free;
    d->z.opaque = d;
    const int made = deflateInit2(&d->z, 6, Z_DEFLATED, 15, 8, Z_DEFAULT_STRATEGY);
    if (made != Z_OK)
    {
        litryn_deallocate(allocator, d, sizeof(*d), _Alignof(deflate_state_owner));
        return made == Z_MEM_ERROR ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    d->started = true;
    *stream = d;
    return LITRYN_OK;
}

litryn_result
litryn_raster_deflate_write(void *stream, const unsigned char *bytes, size_t count, bool last,
                            litryn_result (*sink)(void *, const unsigned char *, size_t),
                            void *sink_context)
{
    deflate_state_owner *d = stream;
    if (!d || !d->started || !sink || (!bytes && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (;;)
    {
        /* zlib takes at most UINT_MAX bytes a call. */
        const size_t take = count < UINT_MAX ? count : UINT_MAX;
        d->z.next_in = (Bytef *)(uintptr_t)bytes;
        d->z.avail_in = (uInt)take;
        const int flush = last && take == count ? Z_FINISH : Z_NO_FLUSH;
        int made;
        do
        {
            d->z.next_out = d->out;
            d->z.avail_out = sizeof(d->out);
            made = deflate(&d->z, flush);
            if (made == Z_STREAM_ERROR)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t produced = sizeof(d->out) - d->z.avail_out;
            if (produced)
            {
                const litryn_result r = sink(sink_context, d->out, produced);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
        } while (d->z.avail_out == 0 || (flush == Z_FINISH && made != Z_STREAM_END));
        bytes = bytes ? bytes + take : bytes;
        count -= take;
        if (!count)
        {
            return LITRYN_OK;
        }
    }
}

void litryn_raster_deflate_end(void *stream)
{
    deflate_state_owner *d = stream;
    if (!d)
    {
        return;
    }
    if (d->started)
    {
        deflateEnd(&d->z);
    }
    litryn_deallocate(d->allocator, d, sizeof(*d), _Alignof(deflate_state_owner));
}
