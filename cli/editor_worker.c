#include "editor_protocol.h"
#include "editor_response.h"
#include "editor_session.h"
#include "library.h"
#include "native_policy.h"
#include "native_presentation.h"
#include "native_timing.h"
#include "publication_compile.h"
#include "resource_digest.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__GLIBC__) && !defined(__EMSCRIPTEN__)
#include <malloc.h>
#include <poll.h>
#define WORKER_HEAP_REUSE 1
#endif

/* The wire names composition fields by the native schema's indices. */
#define COMPOSITION_WIRE(wire, field) \
    _Static_assert(LITRYN_APP_COMPOSITION_FIELD_##wire == (unsigned)LITRYN_COMPOSITION_##field, \
                   "composition wire field " #wire)
COMPOSITION_WIRE(OBJECTIVE, OBJECTIVE);
COMPOSITION_WIRE(ALIGN, ALIGNMENT);
COMPOSITION_WIRE(HYPHENATE, HYPHENATION);
COMPOSITION_WIRE(WORD_SPACING, WORD_SPACING);
COMPOSITION_WIRE(WORD_SPACING_MIN, WORD_SPACING_MIN);
COMPOSITION_WIRE(WORD_SPACING_DESIRED, WORD_SPACING_DESIRED);
COMPOSITION_WIRE(WORD_SPACING_MAX, WORD_SPACING_MAX);
COMPOSITION_WIRE(GLYPH_SCALING, GLYPH_SCALING);
COMPOSITION_WIRE(GLYPH_SCALING_MIN, GLYPH_SCALING_MIN);
COMPOSITION_WIRE(GLYPH_SCALING_DESIRED, GLYPH_SCALING_DESIRED);
COMPOSITION_WIRE(GLYPH_SCALING_MAX, GLYPH_SCALING_MAX);
COMPOSITION_WIRE(LETTER_SPACING, LETTER_SPACING);
COMPOSITION_WIRE(LETTER_SPACING_MIN, LETTER_SPACING_MIN);
COMPOSITION_WIRE(LETTER_SPACING_DESIRED, LETTER_SPACING_DESIRED);
COMPOSITION_WIRE(LETTER_SPACING_MAX, LETTER_SPACING_MAX);
COMPOSITION_WIRE(PROTRUSION, PROTRUSION);
COMPOSITION_WIRE(SCORING, SCORING);
COMPOSITION_WIRE(SCORING_LINE_PENALTY, LINE_PENALTY);
COMPOSITION_WIRE(SCORING_AUTO_HYPHEN_PENALTY, AUTOMATIC_PENALTY);
_Static_assert(LITRYN_APP_COMPOSITION_FIELD_SCORING_AUTO_HYPHEN_PENALTY + 1u ==
                   LITRYN_COMPOSITION_FIELD_COUNT,
               "composition wire field count");
#undef COMPOSITION_WIRE

/* Private app wire, version/fields owned by editor_protocol.h. Big-endian
 * length prefix; fixed request header followed by the closed operation payload.
 * Responses carry exact source/projection, native publication and bounded query
 * diagnostics. Never serialize C layouts or accept browser visual byte edits. */

typedef struct quota
{
    litryn_allocator system;
    size_t live;
    size_t peak;
    size_t limit;
} quota;

static void *allocate(void *user, size_t size, size_t alignment)
{
    quota *q = user;
    void *p = NULL;
    if (size > q->limit - q->live || litryn_allocate(q->system, size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    q->live += size;
    if (q->live > q->peak)
    {
        q->peak = q->live;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    quota *q = user;
    if (p)
    {
        q->live -= size;
        litryn_deallocate(q->system, p, size, alignment);
    }
}

static litryn_u64 decode(const unsigned char *p, size_t n)
{
    litryn_u64 value = 0;
    for (size_t i = 0; i < n; ++i)
    {
        value = (value << 8) | p[i];
    }
    return value;
}

/* A composition value word: two's complement, a range part's absolute signed value or any other
 * field's value, within ±2,000,000; the schema owner checks the field's own range. */
static bool composition_word(litryn_u64 word, long *out)
{
    if (word <= 2000000u)
    {
        *out = (long)word;
        return true;
    }
    if (word >= (litryn_u64)0 - 2000000u)
    {
        *out = -(long)((litryn_u64)0 - word);
        return true;
    }
    return false;
}

/* Open with files: u64 source length, u64 file count, the source, then for each file u64 path
 * length, u64 byte length, the path and the bytes, ending exactly at the frame's end. Every
 * offset is checked before the constructor borrows the bytes; the list is the caller's to
 * release. A file takes at least 17 bytes of the frame, which bounds the count. */
static litryn_result open_files(litryn_allocator allocator, const unsigned char *bytes,
                                size_t length, const unsigned char **source, size_t *source_length,
                                litryn_live_file **out, size_t *file_count)
{
    if (length < 16)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 text_length = decode(bytes, 8);
    const litryn_u64 count = decode(bytes + 8, 8);
    if (text_length > length - 16 || count > (length - 16 - (size_t)text_length) / 17)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_file *files = NULL;
    if (count)
    {
        const litryn_result r = litryn_allocate(allocator, (size_t)count * sizeof(*files),
                                                _Alignof(litryn_live_file), (void **)&files);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    *out = files;
    *file_count = (size_t)count;
    size_t at = 16 + (size_t)text_length;
    for (size_t i = 0; i < (size_t)count; ++i)
    {
        if (length - at < 16)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_u64 path = decode(bytes + at, 8);
        const litryn_u64 n = decode(bytes + at + 8, 8);
        if (!path || path >= LITRYN_PUBLISHING_PATH_BYTES || path > length - at - 16 ||
            n > length - at - 16 - (size_t)path)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        files[i] = (litryn_live_file){.path = (const char *)bytes + at + 16,
                                      .path_length = (size_t)path,
                                      .bytes = bytes + at + 16 + (size_t)path,
                                      .length = (size_t)n};
        at += 16 + (size_t)path + (size_t)n;
    }
    if (at != length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *source = bytes + 16;
    *source_length = (size_t)text_length;
    return LITRYN_OK;
}

/* Fixed authored IDs are NUL-terminated and zero padded. They name source
 * objects, never grant visual authority. Native planners own name/topology rules. */
static bool publishing_id(const unsigned char *bytes, bool empty, litryn_publishing_object_id *out)
{
    size_t length = 0;
    while (length < LITRYN_PUBLISHING_ID_BYTES && bytes[length])
    {
        ++length;
    }
    if ((!empty && !length) || length == LITRYN_PUBLISHING_ID_BYTES)
    {
        return false;
    }
    for (size_t i = length; i < LITRYN_PUBLISHING_ID_BYTES; ++i)
    {
        if (bytes[i])
        {
            return false;
        }
    }
    memcpy(out->bytes, bytes, LITRYN_PUBLISHING_ID_BYTES);
    return true;
}

/* Exact nonnegative reduced inches; no browser float conversion or implicit em.
 * Even unselected fields have one canonical zero encoding. */
static bool publishing_lengths(const unsigned char *bytes, unsigned fields,
                               litryn_quantity_length *out)
{
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        out[i] = (litryn_quantity_length){
            .absolute = {.numerator = decode(bytes + 16 * (size_t)i, 8),
                         .denominator = decode(bytes + 16 * (size_t)i + 8, 8)},
            .em = {.denominator = 1}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = out[i]};
        if (!litryn_quantity_is_valid(q) || (!(fields & (1u << i)) && out[i].absolute.numerator))
        {
            return false;
        }
    }
    return true;
}

#define IMAGE_REQUEST_BYTES 384u

/* One exact signed length of the request, absolute only. */
static bool image_length(const unsigned char *p, litryn_quantity_length *out)
{
    const litryn_u64 negative = decode(p + 16, 8);
    *out = (litryn_quantity_length){.absolute = {decode(p, 8), decode(p + 8, 8), negative == 1},
                                    .em = {0, 1, false}};
    const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = *out};
    return negative <= 1 && litryn_quantity_is_valid(q);
}

/* id 0, page 64, operation 128, digest 136, x y width height 168, specified 264, fit 272,
 * content-align 280, window 288 to 384, then any PNG. CREATE and UPDATE use the page, digest,
 * lengths and specified; CROP the image's x, y and width and the window; FIT the fit and
 * content-align; FIT_ONCE the id alone. Every field an operation does not use is zero. */
static litryn_result image_request(const unsigned char *bytes, size_t length, size_t count,
                                   litryn_editor_command *command, litryn_publishing_image *image)
{
    litryn_publishing_object_id id;
    litryn_publishing_object_id page;
    const litryn_u64 operation = decode(bytes + 128, 8);
    /* An image has no id (LANGUAGE_12 §3): a new one is asked for with an empty key, an existing
     * one by its `#N`. */
    const bool create = operation == LITRYN_PUBLISHING_IMAGE_CREATE;
    if (count || length < IMAGE_REQUEST_BYTES || operation > LITRYN_PUBLISHING_IMAGE_FIT ||
        !publishing_id(bytes, create, &id) || (create ? id.bytes[0] != 0 : id.bytes[0] != '#'))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool placing = operation <= LITRYN_PUBLISHING_IMAGE_UPDATE;
    const bool crop = operation == LITRYN_PUBLISHING_IMAGE_CROP;
    const bool fit = operation == LITRYN_PUBLISHING_IMAGE_FIT;
    if (!publishing_id(bytes + 64, !placing, &page) || (!placing && page.bytes[0]) ||
        (!placing && length != IMAGE_REQUEST_BYTES))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(image->id, id.bytes, sizeof(image->id));
    memcpy(image->page_id, page.bytes, sizeof(image->page_id));
    memcpy(image->digest, bytes + 136, sizeof(image->digest));
    for (size_t i = 0; i < 32; ++i)
    {
        if (!placing && image->digest[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < 4; ++i)
    {
        const bool used = placing || (crop && i < 3);
        if (!image_length(bytes + 168 + 24 * i, &image->lengths[i]) ||
            !image_length(bytes + 288 + 24 * i, &command->image_window[i]) ||
            (!used && image->lengths[i].absolute.numerator) ||
            (!crop && command->image_window[i].absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_u64 specified = decode(bytes + 264, 8);
    const litryn_u64 fitted = decode(bytes + 272, 8);
    const litryn_u64 align = decode(bytes + 280, 8);
    if (specified > LITRYN_PUBLISHING_IMAGE_HEIGHT_SET || (!placing && specified) ||
        fitted > LITRYN_PUBLISHING_FIT_STRETCH || align > 8 || (!fit && (fitted || align)) ||
        (fit && !fitted && align))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    image->specified = (unsigned)specified;
    command->image_fit = (litryn_publishing_image_fit)fitted;
    command->image_align = (unsigned)align;
    command->image = image;
    command->image_operation = (litryn_publishing_image_operation)operation;
    command->text = length == IMAGE_REQUEST_BYTES ? NULL : bytes + IMAGE_REQUEST_BYTES;
    command->length = length - IMAGE_REQUEST_BYTES;
    return LITRYN_OK;
}

static litryn_result graphic_request(const unsigned char *bytes, size_t length, size_t count,
                                     litryn_editor_command *command, litryn_publishing_graphic *g)
{
    litryn_publishing_object_id id;
    litryn_publishing_object_id page;
    if (count || length != 288 || decode(bytes + 128, 8) > 1 || decode(bytes + 136, 8) > 2 ||
        !publishing_id(bytes, decode(bytes + 128, 8) == LITRYN_PUBLISHING_GRAPHIC_CREATE, &id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!publishing_id(bytes + 64, false, &page))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(g->id, id.bytes, sizeof(g->id));
    memcpy(g->page_id, page.bytes, sizeof(g->page_id));
    g->kind = (litryn_publishing_graphic_kind)decode(bytes + 136, 8);
    for (size_t i = 0; i < 5; ++i)
    {
        const unsigned char *p = bytes + 144 + 24 * i;
        const litryn_u64 negative = decode(p + 16, 8);
        g->lengths[i] = (litryn_quantity_length){
            .absolute = {decode(p, 8), decode(p + 8, 8), negative == 1}, .em = {0, 1, false}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[i]};
        if (negative > 1 || !litryn_quantity_is_valid(q) ||
            (negative && (g->kind != LITRYN_PUBLISHING_LINE || (i != 2 && i != 3))) ||
            (i == 4 && g->kind != LITRYN_PUBLISHING_LINE && q.as.length.absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* A line's run on the wire is its `to:`, in its own coordinates, as the request holds it. */
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_u64 color = decode(bytes + 264 + 8 * i, 8);
        if (color > 255)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        g->rgb[i] = (unsigned)color;
    }
    command->graphic = g;
    command->graphic_operation = (litryn_publishing_graphic_operation)decode(bytes + 128, 8);
    return LITRYN_OK;
}

/* Action word, two exact signed deltas, target, before and name IDs, then `count` subjects.
 * Subjects borrow the request frame. A malformed frame is a protocol error, not a refusal. */
static litryn_result tree_request(const unsigned char *bytes, size_t length, size_t count,
                                  litryn_editor_command *command,
                                  litryn_publishing_tree_request *tree)
{
    const size_t composition = 8 + 48 + 3 * LITRYN_PUBLISHING_ID_BYTES;
    const size_t header = composition + 160;
    if (length < header || count != (length - header) / LITRYN_PUBLISHING_ID_BYTES ||
        length != header + count * LITRYN_PUBLISHING_ID_BYTES ||
        decode(bytes, 8) > LITRYN_PUBLISHING_TREE_DETACH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    tree->action = (litryn_publishing_tree_action_kind)decode(bytes, 8);
    for (size_t i = 0; i < 2; ++i)
    {
        const unsigned char *p = bytes + 8 + i * 24;
        const litryn_u64 negative = decode(p + 16, 8);
        const litryn_quantity_length value = {
            .absolute = {decode(p, 8), decode(p + 8, 8), negative == 1}, .em = {0, 1, false}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = value};
        if (negative > 1 || !litryn_quantity_is_valid(q))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *(i ? &tree->dy : &tree->dx) = value;
    }
    char *const names[] = {tree->target, tree->before, tree->name};
    for (size_t i = 0; i < 3; ++i)
    {
        const unsigned char *p = bytes + 56 + i * LITRYN_PUBLISHING_ID_BYTES;
        if (!memchr(p, 0, LITRYN_PUBLISHING_ID_BYTES))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(names[i], p, LITRYN_PUBLISHING_ID_BYTES);
    }
    const unsigned char *extra = bytes + composition;
    const litryn_u64 field = decode(extra, 8);
    const litryn_u64 clear = decode(extra + 8, 8);
    const litryn_u64 reserved = decode(extra + 112, 8) | decode(extra + 120, 8);
    const litryn_u64 specified = decode(extra + 128, 8);
    if (field > LITRYN_PUBLISHING_TREE_FIELD_GAP || clear > 1 || reserved || specified >= (1u << 5))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    tree->field = (litryn_publishing_tree_field)field;
    tree->clear = clear == 1;
    tree->specified = (unsigned)specified;
    for (size_t i = 0; i < 2; ++i)
    {
        const unsigned char *p = extra + 16 + i * 24;
        const litryn_u64 negative = decode(p + 16, 8);
        tree->ratio[i] = (litryn_quantity_rational){decode(p, 8), decode(p + 8, 8), negative == 1};
        const unsigned char *l = extra + 64 + i * 24;
        const litryn_u64 long_negative = decode(l + 16, 8);
        const litryn_quantity_length value = {
            .absolute = {decode(l, 8), decode(l + 8, 8), long_negative == 1}, .em = {0, 1, false}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = value};
        const litryn_quantity ratio = {.kind = LITRYN_QUANTITY_RATIO, .as.ratio = tree->ratio[i]};
        if (negative > 1 || long_negative > 1 || !litryn_quantity_is_valid(q) ||
            !litryn_quantity_is_valid(ratio))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *(i ? &tree->height : &tree->width) = value;
    }
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_u64 channel = decode(extra + 136 + i * 8, 8);
        if (channel > 255)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        tree->rgb[i] = (unsigned)channel;
    }
    tree->ids = (const litryn_publishing_object_id *)(const void *)(bytes + header);
    tree->count = count;
    command->tree = tree;
    return LITRYN_OK;
}

static litryn_result publishing_command(litryn_allocator allocator, litryn_u64 op,
                                        const unsigned char *bytes, size_t length, size_t count,
                                        litryn_editor_command *command,
                                        litryn_publishing_frame_create *create,
                                        litryn_vector *order)
{
    litryn_publishing_object_id object;
    if (op == LITRYN_APP_OP_OWNER_DECORATIONS)
    {
        /* The owner, then `count` artwork names in paint order. */
        if (count > 64 || length != 64 + count * 64 || !publishing_id(bytes, false, &object))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command->text = bytes;
        command->length = strlen(object.bytes);
        litryn_result r = litryn_vector_init(order, allocator, sizeof(object),
                                             _Alignof(litryn_publishing_object_id));
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            if (!publishing_id(bytes + 64 + i * 64, false, &object))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            r = litryn_vector_append(order, &object, 1);
        }
        command->decorations = order->data;
        command->decoration_count = count;
        return r;
    }
    if (op == LITRYN_APP_OP_FRAME_CREATE || op == LITRYN_APP_OP_FRAME_AUTO)
    {
        if (count || length != 360 ||
            !publishing_id(bytes, op == LITRYN_APP_OP_FRAME_AUTO, &create->id) ||
            !publishing_id(bytes + 64, false, &create->page) ||
            !publishing_id(bytes + 128, op == LITRYN_APP_OP_FRAME_AUTO, &create->story) ||
            !publishing_id(bytes + 192, true, &create->after) ||
            !publishing_lengths(bytes + 256, 63, create->lengths) || decode(bytes + 352, 8) > 16 ||
            !decode(bytes + 352, 8))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        create->columns = (unsigned)decode(bytes + 352, 8);
        command->frame_create = create;
        return LITRYN_OK;
    }
    if (op == LITRYN_APP_OP_PAGE_ORDER)
    {
        if (!count || count > SIZE_MAX / 64 || length != count * 64)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_result r = litryn_vector_init(order, allocator, sizeof(object),
                                             _Alignof(litryn_publishing_object_id));
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            if (!publishing_id(bytes + i * 64, false, &object))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            r = litryn_vector_append(order, &object, 1);
        }
        command->page_order = order->data;
        command->page_count = count;
        return r;
    }
    if (length < 64 || !publishing_id(bytes, false, &object))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    command->text = bytes;
    command->length = strlen(object.bytes);
    if (op == LITRYN_APP_OP_FRAME_PROPERTIES)
    {
        /* Columns, then `column-balance` (0 off, 1 on). */
        if (count || length != 80 || !decode(bytes + 64, 8) || decode(bytes + 64, 8) > 16 ||
            decode(bytes + 72, 8) > 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command->frame_columns = (unsigned)decode(bytes + 64, 8);
        command->frame_balance = decode(bytes + 72, 8) != 0;
        return LITRYN_OK;
    }
    if (op == LITRYN_APP_OP_FRAME_GEOMETRY)
    {
        if (count || length != 168 || !decode(bytes + 64, 8) || decode(bytes + 64, 8) > 63)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command->frame_fields = (unsigned)decode(bytes + 64, 8);
        return publishing_lengths(bytes + 72, command->frame_fields, command->frame_lengths)
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (op == LITRYN_APP_OP_PAGE_CREATE)
    {
        return count || length != 64 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    if (count > (SIZE_MAX - 64) / 64 || length != 64 + count * 64)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r =
        litryn_vector_init(order, allocator, sizeof(object), _Alignof(litryn_publishing_object_id));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (!publishing_id(bytes + 64 + i * 64, false, &object))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = litryn_vector_append(order, &object, 1);
    }
    command->frame_order = order->data;
    command->frame_count = count;
    return r;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, browser_write, (const void *data, size_t length), {
    const bytes = HEAPU8.slice(data, data + length);
    globalThis.litrynWrite(bytes);
})

EM_JS(int, serialization_enabled, (void),
      { return Object.is(globalThis.litrynSerializationProfile, true) ? 1 : 0; })

static bool write_all(void *user, const void *data, size_t length)
{
    (void)user;
    browser_write(data, length);
    return true;
}

#else
static bool read_all(void *data, size_t length)
{
    unsigned char *p = data;
    while (length)
    {
        const size_t n = fread(p, 1, length, stdin);
        if (!n)
        {
            return false;
        }
        p += n;
        length -= n;
    }
    return true;
}

static bool write_all(void *user, const void *data, size_t length)
{
    (void)user;
    const unsigned char *p = data;
    while (length)
    {
        const size_t n = fwrite(p, 1, length, stdout);
        if (!n)
        {
            return false;
        }
        p += n;
        length -= n;
    }
    return true;
}

#endif

static litryn_result fonts(litryn_allocator allocator, char **argv,
                           litryn_live_native_policy *native)
{
    size_t failed;
    litryn_result r = litryn_publication_fonts(allocator, argv[2], (const char *const *)argv + 3,
                                               &failed, &native->fonts);
    if (r == LITRYN_OK && argv[7])
    {
        /* The release's maths face (LANGUAGE_12 §7), added to a document's faces when it holds
         * maths. Held for the worker's life. */
        litryn_vector bytes = {0};
        struct stat ignored;
        r = litryn_native_read_file(allocator, argv[7], SIZE_MAX, &bytes, &ignored);
        if (r == LITRYN_OK && bytes.length)
        {
            r = litryn_vector_shrink_exact(&bytes);
        }
        native->math_font = (litryn_font_resource){.bytes = bytes.data, .length = bytes.length};
    }
    return r;
}

static litryn_result source_changes(litryn_allocator allocator, const unsigned char *data,
                                    size_t length, size_t count, litryn_vector *out)
{
    litryn_vector changes = {0};
    litryn_result r = litryn_vector_init(&changes, allocator, sizeof(litryn_editor_source_change),
                                         _Alignof(litryn_editor_source_change));
    /* Each change takes at least 24 bytes, so the payload bounds the count (ROADMAP D11). */
    if (r == LITRYN_OK && count > length / 24)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&changes, count);
    }
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (length - at < 24)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_u64 from = decode(data + at, 8);
        const litryn_u64 to = decode(data + at + 8, 8);
        const litryn_u64 size = decode(data + at + 16, 8);
        at += 24;
        if (from > SIZE_MAX || to > SIZE_MAX || size > length - at)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_editor_source_change c = {(size_t)from, (size_t)to, data + at, (size_t)size};
        r = litryn_vector_append(&changes, &c, 1);
        at += (size_t)size;
    }
    if (r == LITRYN_OK && at != length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&changes);
        return r;
    }
    *out = changes;
    return LITRYN_OK;
}

static litryn_result visual(const unsigned char *payload, size_t length, litryn_editor_command *c)
{
    if (length < 88)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 v[11];
    for (size_t i = 0; i < 11; ++i)
    {
        v[i] = decode(payload + i * 8, 8);
    }
    if (v[7] > SIZE_MAX || v[8] > SIZE_MAX || v[9] > SIZE_MAX || v[10] > 3)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    c->target = (litryn_live_edit_target){v[0], v[1], v[2],         v[3],         v[4],
                                          v[5], v[6], (size_t)v[7], (size_t)v[8], (size_t)v[9]};
    c->action = (litryn_live_edit_action)v[10];
    c->text = payload + 88;
    c->length = length - 88;
    return LITRYN_OK;
}

static litryn_result format(const unsigned char *payload, size_t length, litryn_editor_command *c)
{
    if (length != 120)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 v[15];
    for (size_t i = 0; i < 15; ++i)
    {
        v[i] = decode(payload + i * 8, 8);
    }
    if (v[0] > 1 || v[1] > LITRYN_AUTHORED_WRAPPER_SUBSCRIPT || v[2] > 1 || v[3] > SIZE_MAX ||
        v[4] > SIZE_MAX || v[12] > SIZE_MAX || v[13] > SIZE_MAX || v[14] > SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    c->format_visual = v[0] != 0;
    c->wrapper = (litryn_authored_wrapper_kind)v[1];
    c->wrapper_state = (litryn_authored_edit_wrapper_state)v[2];
    c->from = (size_t)v[3];
    c->to = (size_t)v[4];
    c->target = (litryn_live_edit_target){
        v[5], v[6], v[7], v[8], v[9], v[10], v[11], (size_t)v[12], (size_t)v[13], (size_t)v[14]};
    return LITRYN_OK;
}

/* One bounded side-channel record after response encoding. Never binary stdout,
 * source text, packet contents, URLs or caller-accounted allocation. */
static void serialization_record(const litryn_serialization_profile *p, litryn_u64 request,
                                 litryn_u64 document, litryn_u64 op, litryn_u64 sequence,
                                 litryn_u64 revision, litryn_u64 parent_us)
{
#ifdef __EMSCRIPTEN__
    const char *clock_name = "emscripten-elapsed";
#else
    const char *clock_name = "process-cpu";
#endif
    char line[1024];
    const int length =
        snprintf(line, sizeof(line),
                 "LITRYN_SERIALIZATION {\"schema\":1,\"unit\":\"us\",\"clock\":\"%s\","
                 "\"request\":\"%" PRIu64 "\",\"document\":\"%" PRIu64 "\",\"op\":%" PRIu64 ","
                 "\"sequence\":\"%" PRIu64 "\",\"requestRevision\":\"%" PRIu64 "\","
                 "\"revision\":\"%" PRIu64 "\",\"publication\":\"%" PRIu64 "\","
                 "\"sourceId\":\"%" PRIu64 "\",\"sections\":%s,"
                 "\"result\":%u,\"entered\":%u,\"valid\":%u,\"parentUs\":%" PRIu64 ","
                 "\"us\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
                 "\"bytes\":[%zu,%zu,%zu,%zu],\"svgEntered\":%u,\"svgValid\":%u,"
                 "\"svgUs\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]}\n",
                 clock_name, request, document, op, sequence, revision, p->revision, p->publication,
                 p->source_id, p->sections ? "true" : "false", (unsigned)p->result, p->entered,
                 p->valid, parent_us, p->us[0], p->us[1], p->us[2], p->us[3], p->us[4], p->us[5],
                 p->source_bytes, p->packet_bytes, p->svg_bytes, p->output_bytes, p->svg_entered,
                 p->svg_valid, p->svg_us[0], p->svg_us[1], p->svg_us[2], p->svg_us[3]);
    if (length > 0 && (size_t)length < sizeof(line))
    {
        (void)fputs(line, stderr);
    }
}

/* The session owner and everything a request reads or replaces. */
typedef struct worker
{
    quota q;
    quota retained;
    litryn_allocator allocator;
    litryn_live_native_policy native;
    litryn_live_policy policy;
    litryn_editor_section_transport transport;
    litryn_editor_session *session;
    litryn_u64 document;
    unsigned char *open_request;
    size_t open_length;
    litryn_result open_status;
    litryn_editor_receipt open_receipt;
    litryn_u64 request;
    size_t serialization_count;
    bool serialization;
} worker;

/* One request frame, owned by the worker's allocator: the frame becomes the open receipt or is
 * released here. False when the response could not be written. */
static bool step(worker *w, unsigned char *frame, size_t length)
{
    const litryn_allocator allocator = w->allocator;
    const bool serialization = w->serialization;
    litryn_editor_session *session = w->session;
    litryn_u64 document = w->document;
    unsigned char *open_request = w->open_request;
    size_t open_length = w->open_length;
    litryn_result open_status = w->open_status;
    litryn_editor_receipt open_receipt = w->open_receipt;
    litryn_u64 request = w->request;
    size_t serialization_count = w->serialization_count;
    litryn_serialization_profile serialization_report = {0};
    w->native.serialization = serialization && serialization_count < 256 && request < UINT64_MAX
                                  ? &serialization_report
                                  : NULL;
    if (serialization && request < UINT64_MAX)
    {
        ++request;
    }
    const litryn_u64 version = decode(frame, 8);
    const litryn_u64 op = decode(frame + 8, 8);
    const litryn_u64 id = decode(frame + 16, 8);
    const litryn_u64 sequence = decode(frame + 24, 8);
    const litryn_u64 revision = decode(frame + 32, 8);
    const litryn_u64 count = decode(frame + 40, 8);
    const litryn_u64 source_format = decode(frame + 48, 8);
    const bool can_format = op == LITRYN_APP_OP_FRAME_CREATE || op == LITRYN_APP_OP_FRAME_AUTO ||
                            op == LITRYN_APP_OP_PAGE_CREATE || op == LITRYN_APP_OP_GRAPHIC_EDIT ||
                            op == LITRYN_APP_OP_IMAGE_EDIT || op == LITRYN_APP_OP_STYLE_PRESET ||
                            op == LITRYN_APP_OP_FLOW_SET || op == LITRYN_APP_OP_FRAME_FIT ||
                            op == LITRYN_APP_OP_PAGE_TREE;
    litryn_result r = LITRYN_OK;
    litryn_editor_receipt receipt = {.sequence = sequence};
    litryn_editor_composition_state scope_state = {0};
    litryn_live_report report = {0};
    bool paint = false;
    litryn_live_resource resource = {0};
    litryn_vector facts = {0};
    litryn_vector proof = {0};
    litryn_native_preflight preflight = {0};
    litryn_vector clipboard;
    litryn_vector_init(&clipboard, allocator, 1, 1);
    if (version != LITRYN_APP_VERSION || op < LITRYN_APP_OP_OPEN ||
        (op > LITRYN_APP_OP_FRAME_FIT && op < LITRYN_APP_OP_OUTLINE) ||
        op > LITRYN_APP_OP_PROOF_PDFX || !id || count > SIZE_MAX || source_format > 1 ||
        (source_format && !can_format) || decode(frame + 56, 8))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (op == LITRYN_APP_OP_OPEN || op == LITRYN_APP_OP_OPEN_WITH_FILES)
    {
        /* The candidate is built whole, files included, before the current session records the
         * Open; only a candidate that succeeded replaces it. */
        if (open_request && open_length == length && !memcmp(open_request, frame, length))
        {
            r = open_status;
            receipt = open_receipt;
            receipt.replayed = true;
        }
        else if (document == UINT64_MAX || id != document + 1 || count ||
                 (session ? revision != litryn_editor_session_state(session).revision ||
                                litryn_editor_session_sequence(session) == UINT64_MAX ||
                                sequence != litryn_editor_session_sequence(session) + 1
                          : revision != 0 || sequence != 0))
        {
            r = LITRYN_ERROR_REVISION_MISMATCH;
        }
        else
        {
            litryn_editor_session *candidate = NULL;
            const unsigned char *source = frame + 64;
            size_t source_length = length - 64;
            litryn_live_file *files = NULL;
            size_t file_count = 0;
            size_t refused = SIZE_MAX;
            if (op == LITRYN_APP_OP_OPEN_WITH_FILES)
            {
                r = open_files(allocator, frame + 64, length - 64, &source, &source_length, &files,
                               &file_count);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_editor_session_create_with_files(allocator, id, &w->policy, source,
                                                            source_length, files, file_count,
                                                            &refused, &candidate);
            }
            /* Why a refused image file was refused, read before the files are released. */
            unsigned problem = 0;
            if (r != LITRYN_OK && refused < file_count &&
                files[refused].path_length < LITRYN_PUBLISHING_PATH_BYTES)
            {
                char path[LITRYN_PUBLISHING_PATH_BYTES];
                memcpy(path, files[refused].path, files[refused].path_length);
                path[files[refused].path_length] = 0;
                problem = litryn_live_image_problem(allocator, path, files[refused].bytes,
                                                    files[refused].length);
            }
            if (files)
            {
                litryn_deallocate(allocator, files, file_count * sizeof(*files),
                                  _Alignof(litryn_live_file));
            }
            litryn_result recorded = LITRYN_OK;
            if (session)
            {
                /* The receipt keeps the source; the retained frame answers an exact replay. */
                const litryn_editor_command command = {.sequence = sequence,
                                                       .revision = revision,
                                                       .kind = LITRYN_EDITOR_REPLACE_DOCUMENT,
                                                       .target = {.epoch = id},
                                                       .text = source,
                                                       .length = source_length,
                                                       .from = (size_t)r,
                                                       .to = op == LITRYN_APP_OP_OPEN_WITH_FILES};
                recorded = litryn_editor_session_execute(session, &command, &receipt);
            }
            if (recorded != LITRYN_OK)
            {
                litryn_editor_session_destroy(candidate);
                r = recorded;
            }
            else
            {
                receipt.refused_file = r != LITRYN_OK && refused != SIZE_MAX ? refused + 1 : 0;
                receipt.image_refusal = r != LITRYN_OK ? problem : 0;
                if (r == LITRYN_OK)
                {
                    litryn_editor_session_destroy(session);
                    session = candidate;
                    document = id;
                }
                /* Request staging becomes the bounded lifecycle receipt.
                 * This ownership transfer cannot fail after replacement. */
                litryn_deallocate(allocator, open_request, open_length, 1);
                open_request = frame;
                open_length = length;
                open_status = r;
                open_receipt = receipt;
            }
        }
    }
    else if (!session || id != document)
    {
        r = LITRYN_ERROR_REVISION_MISMATCH;
    }
    else if (op == LITRYN_APP_OP_PREFLIGHT || op == LITRYN_APP_OP_PROOF_PDF ||
             op == LITRYN_APP_OP_PROOF_SVG)
    {
        const bool svg = op == LITRYN_APP_OP_PROOF_SVG;
        if (length != (svg ? 80u : 72u) || count || sequence ||
            (svg && decode(frame + 72, 8) >= LITRYN_PUBLISHING_PAGE_NUMBERS))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(frame + 64, 8);
            r = op == LITRYN_APP_OP_PREFLIGHT
                    ? litryn_editor_session_preflight(session, revision, publication, &preflight)
                    : litryn_editor_session_proof(session, revision, publication, !svg,
                                                  svg ? (size_t)decode(frame + 72, 8) : SIZE_MAX,
                                                  SIZE_MAX, &proof);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_PROOF_PDFX)
    {
        /* PDF/X-4 (protocol 128): the publication, then when it is made, in seconds since 1970. */
        if (length != 80u || count || sequence || decode(frame + 72, 8) > 253402300799u)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(frame + 64, 8);
            r = litryn_editor_session_proof_pdfx(session, revision, publication,
                                                 (int64_t)decode(frame + 72, 8), SIZE_MAX, &proof);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_LAYOUT_FACTS)
    {
        if (length != 72 || count || sequence)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(frame + 64, 8);
            r = litryn_editor_session_facts(session, revision, publication, SIZE_MAX, &facts);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_COMMAND_SCHEMA)
    {
        /* Declared data only: needs no trust and runs nothing. */
        r = length != 64 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_command_schema(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_STATE)
    {
        r = length != 64 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_library_state(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_GET)
    {
        r = length != 72 || count || sequence || decode(frame + 64, 8) >= SIZE_MAX
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_library_get(session, (size_t)decode(frame + 64, 8), &facts,
                                                    &resource);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_SUPPLY)
    {
        /* A file's exact bytes: u64 path length, path, bytes. Replay is idempotent because
         * identical bytes change nothing. Nothing is parsed as trust and no Lua runs. */
        char path[LITRYN_PUBLISHING_PATH_BYTES];
        const litryn_u64 path_length = length >= 72 ? decode(frame + 64, 8) : UINT64_MAX;
        if (count || sequence || path_length >= sizeof(path) || path_length > length - 72)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            memcpy(path, frame + 72, (size_t)path_length);
            path[path_length] = 0;
            r = litryn_editor_session_library_supply(session, path, frame + 72 + path_length,
                                                     length - 72 - (size_t)path_length);
            receipt.image_refusal =
                r != LITRYN_OK
                    ? litryn_live_image_problem(allocator, path, frame + 72 + path_length,
                                                length - 72 - (size_t)path_length)
                    : 0;
        }
    }
    else if (op == LITRYN_APP_OP_BOOK_CONTEXT)
    {
        /* This file within its book (LANGUAGE_12 §7): u64 main file path length, that path, this
         * file's path. Once per document; the same paths again change nothing. Runs no Lua. */
        char book[LITRYN_PUBLISHING_PATH_BYTES];
        char own[LITRYN_PUBLISHING_PATH_BYTES];
        const litryn_u64 book_length = length >= 72 ? decode(frame + 64, 8) : UINT64_MAX;
        if (count || sequence || book_length >= sizeof(book) || book_length > length - 72 ||
            length - 72 - (size_t)book_length >= sizeof(own))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const size_t own_length = length - 72 - (size_t)book_length;
            memcpy(book, frame + 72, (size_t)book_length);
            book[book_length] = 0;
            memcpy(own, frame + 72 + book_length, own_length);
            own[own_length] = 0;
            r = memchr(book, 0, (size_t)book_length) || memchr(own, 0, own_length)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_editor_session_book_context(session, book, own);
        }
    }
    else if (op == LITRYN_APP_OP_OUTLINE)
    {
        /* Source-derived index only: needs no trust and runs nothing. */
        r = length != 64 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_outline(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_EXPLAIN)
    {
        /* Publication, then an optional ten-word native target. */
        if ((length != 72 && length != 152) || count || sequence)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            litryn_live_edit_target target = {0};
            if (length == 152)
            {
                litryn_u64 words[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    words[i] = decode(frame + 72 + i * 8, 8);
                }
                target = (litryn_live_edit_target){
                    words[0], words[1], words[2],         words[3],         words[4],
                    words[5], words[6], (size_t)words[7], (size_t)words[8], (size_t)words[9]};
            }
            r = litryn_editor_session_explain(session, revision, decode(frame + 64, 8),
                                              length == 152 ? &target : NULL, SIZE_MAX, &facts);
        }
    }
    else if (op == LITRYN_APP_OP_STYLE_SETTINGS)
    {
        litryn_publishing_object_id style;
        if (length != 128 || count || sequence || !publishing_id(frame + 64, false, &style))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            r = litryn_editor_session_style_settings(session, revision, style.bytes, &scope_state);
            if (r == LITRYN_OK)
            {
                receipt.composition = &scope_state;
            }
        }
    }
    else if (op == LITRYN_APP_OP_EXTRACT_TEXT || op == LITRYN_APP_OP_PARAGRAPH_SETTINGS)
    {
        if (length != 144 || count || sequence ||
            revision != litryn_editor_session_state(session).revision)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            litryn_u64 values[10];
            for (size_t i = 0; i < 10; ++i)
            {
                values[i] = decode(frame + 64 + i * 8, 8);
            }
            if (values[0] != id || values[2] != revision || values[7] > SIZE_MAX ||
                values[8] > SIZE_MAX || values[9] > SIZE_MAX)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                const litryn_live_edit_target target = {
                    values[0], values[1], values[2],         values[3],         values[4],
                    values[5], values[6], (size_t)values[7], (size_t)values[8], (size_t)values[9]};
                if (op == LITRYN_APP_OP_PARAGRAPH_SETTINGS)
                {
                    r = litryn_editor_session_paragraph_settings(session, target, &scope_state);
                    if (r == LITRYN_OK)
                    {
                        receipt.composition = &scope_state;
                    }
                }
                else
                {
                    size_t bytes = 0;
                    r = litryn_editor_session_extract(session, target, NULL, 0, &bytes);
                    if (r == LITRYN_OK)
                    {
                        r = litryn_vector_reserve(&clipboard, bytes);
                    }
                    if (r == LITRYN_OK)
                    {
                        r = litryn_editor_session_extract(session, target, clipboard.data, bytes,
                                                          &clipboard.length);
                    }
                }
            }
        }
    }
    else if (op == LITRYN_APP_OP_PREPARE_STORY)
    {
        /* Representation word followed by one bounded ASCII identifier.
         * Embedded NULs cannot truncate a different submitted intention. */
        char story[LITRYN_PUBLISHING_ID_BYTES] = {0};
        if (length <= 72 || length >= 72 + sizeof(story) || count || sequence ||
            decode(frame + 64, 8) > 1 || memchr(frame + 72, 0, length - 72))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            memcpy(story, frame + 72, length - 72);
            w->native.update_sections = decode(frame + 64, 8) != 0;
            r = litryn_editor_session_prepare_story(session, revision, story, &report);
            w->native.update_sections = false;
            paint =
                r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
        }
    }
    else if (op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_STATUS ||
             op == LITRYN_APP_OP_COMPOSITION_STATE || op == LITRYN_APP_OP_PREPARE_SECTIONS ||
             op == LITRYN_APP_OP_PUBLISHING_STATE)
    {
        if (length != 64 || count || sequence ||
            ((op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_COMPOSITION_STATE ||
              op == LITRYN_APP_OP_PREPARE_SECTIONS || op == LITRYN_APP_OP_PUBLISHING_STATE) &&
             revision != litryn_editor_session_state(session).revision))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_PREPARE_SECTIONS)
        {
            w->native.update_sections = op == LITRYN_APP_OP_PREPARE_SECTIONS;
            r = litryn_editor_session_prepare(session, &report);
            w->native.update_sections = false;
            paint =
                r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
        }
    }
    else
    {
        litryn_editor_command command = {
            .compact_source = source_format != 0,
            .sequence = sequence,
            .reveal_component = op == LITRYN_APP_OP_REVEAL_COMPONENT,
            .revision = revision,
            .kind = op == LITRYN_APP_OP_SOURCE_EDIT          ? LITRYN_EDITOR_SOURCE_EDIT
                    : op == LITRYN_APP_OP_VISUAL_EDIT        ? LITRYN_EDITOR_VISUAL_EDIT
                    : op == LITRYN_APP_OP_UNDO               ? LITRYN_EDITOR_UNDO
                    : op == LITRYN_APP_OP_REDO               ? LITRYN_EDITOR_REDO
                    : op == LITRYN_APP_OP_EXPORT_SNAPSHOT    ? LITRYN_EDITOR_EXPORT_SNAPSHOT
                    : op == LITRYN_APP_OP_MARK_SNAPSHOT      ? LITRYN_EDITOR_MARK_SNAPSHOT
                    : op == LITRYN_APP_OP_COMPOSITION_PRESET ? LITRYN_EDITOR_COMPOSITION_PRESET
                    : op == LITRYN_APP_OP_FRAME_GEOMETRY     ? LITRYN_EDITOR_FRAME_GEOMETRY
                    : op == LITRYN_APP_OP_FRAME_THREAD       ? LITRYN_EDITOR_FRAME_THREAD
                    : op == LITRYN_APP_OP_PAGE_ORDER         ? LITRYN_EDITOR_PAGE_ORDER
                    : op == LITRYN_APP_OP_IMAGE_EDIT         ? LITRYN_EDITOR_IMAGE
                    : op == LITRYN_APP_OP_GRAPHIC_EDIT       ? LITRYN_EDITOR_GRAPHIC
                    : op == LITRYN_APP_OP_OWNER_DECORATIONS  ? LITRYN_EDITOR_OWNER_DECORATIONS
                    : op == LITRYN_APP_OP_PAGE_TREE          ? LITRYN_EDITOR_PAGE_TREE
                    : op == LITRYN_APP_OP_FRAME_FIT          ? LITRYN_EDITOR_FRAME_FIT
                    : op == LITRYN_APP_OP_STYLE_PRESET       ? LITRYN_EDITOR_STYLE_PRESET
                    : op == LITRYN_APP_OP_PARAGRAPH_COMPOSITION
                        ? LITRYN_EDITOR_PARAGRAPH_COMPOSITION
                    : op == LITRYN_APP_OP_FLOW_SET          ? LITRYN_EDITOR_FLOW_SET
                    : op == LITRYN_APP_OP_LABEL_RENAME      ? LITRYN_EDITOR_LABEL_RENAME
                    : op == LITRYN_APP_OP_VALUE_SET         ? LITRYN_EDITOR_VALUE_SET
                    : op == LITRYN_APP_OP_VALUE_FIX         ? LITRYN_EDITOR_VALUE_FIX
                    : op == LITRYN_APP_OP_FONT_ADD          ? LITRYN_EDITOR_FONT_ADD
                    : op == LITRYN_APP_OP_FIGURE_SET        ? LITRYN_EDITOR_FIGURE_SET
                    : op == LITRYN_APP_OP_DOCUMENT_IDENTITY ? LITRYN_EDITOR_DOCUMENT_IDENTITY
                    : op == LITRYN_APP_OP_PAGE_NUMBERING    ? LITRYN_EDITOR_PAGE_NUMBERING
                    : op == LITRYN_APP_OP_COUNTER_STYLE     ? LITRYN_EDITOR_COUNTER_STYLE
                    : op == LITRYN_APP_OP_GRAPHIC_PAINT     ? LITRYN_EDITOR_GRAPHIC_PAINT
                    : op == LITRYN_APP_OP_GRAPHIC_LINE      ? LITRYN_EDITOR_GRAPHIC_LINE
                    : op == LITRYN_APP_OP_BOX_EDIT          ? LITRYN_EDITOR_BOX_EDIT
                    : op == LITRYN_APP_OP_DECORATION_FIELD  ? LITRYN_EDITOR_DECORATION_FIELD
                    : op == LITRYN_APP_OP_USE_INPUT         ? LITRYN_EDITOR_USE_INPUT
                    : op == LITRYN_APP_OP_FRAME_PROPERTIES  ? LITRYN_EDITOR_FRAME_PROPERTIES
                    : op == LITRYN_APP_OP_FRAME_AUTO        ? LITRYN_EDITOR_FRAME_AUTO
                    : op == LITRYN_APP_OP_PAGE_CREATE       ? LITRYN_EDITOR_PAGE_CREATE
                    : op == LITRYN_APP_OP_FRAME_CREATE      ? LITRYN_EDITOR_FRAME_CREATE
                    : op == LITRYN_APP_OP_PARAGRAPH_STYLE   ? LITRYN_EDITOR_PARAGRAPH_STYLE
                    : op == LITRYN_APP_OP_TEXT_STYLE        ? LITRYN_EDITOR_TEXT_STYLE
                    : op == LITRYN_APP_OP_STYLE_COMPOSITION ? LITRYN_EDITOR_STYLE_COMPOSITION
                    : op == LITRYN_APP_OP_STYLE_PROPERTY    ? LITRYN_EDITOR_STYLE_PROPERTY
                    : op == LITRYN_APP_OP_STYLE_PARAGRAPH   ? LITRYN_EDITOR_STYLE_PARAGRAPH
                    : op == LITRYN_APP_OP_STORY_STYLE       ? LITRYN_EDITOR_STORY_STYLE
                    : op == LITRYN_APP_OP_STORY_COMPOSER    ? LITRYN_EDITOR_STORY_COMPOSER
                    : op == LITRYN_APP_OP_SET_LANGUAGE      ? LITRYN_EDITOR_SET_LANGUAGE
                    : op == LITRYN_APP_OP_NON_PRINTING      ? LITRYN_EDITOR_NON_PRINTING
                    : op == LITRYN_APP_OP_SET_COMPOSITION   ? LITRYN_EDITOR_SET_COMPOSITION
                    : op >= LITRYN_APP_OP_FORMAT_STATE      ? LITRYN_EDITOR_SET_FORMAT
                                                            : LITRYN_EDITOR_TRUST};
        litryn_vector changes = {0};
        litryn_publishing_frame_create create = {0};
        litryn_publishing_graphic graphic = {0};
        litryn_publishing_image image = {0};
        litryn_publishing_tree_request tree = {0};
        if (op == LITRYN_APP_OP_SOURCE_EDIT)
        {
            r = source_changes(allocator, frame + 64, length - 64, (size_t)count, &changes);
            command.changes = changes.data;
            command.count = changes.length;
        }
        else if (op == LITRYN_APP_OP_IMAGE_EDIT)
        {
            r = image_request(frame + 64, length - 64, (size_t)count, &command, &image);
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_EDIT)
        {
            r = graphic_request(frame + 64, length - 64, (size_t)count, &command, &graphic);
        }
        else if ((op >= LITRYN_APP_OP_FRAME_GEOMETRY && op <= LITRYN_APP_OP_FRAME_CREATE) ||
                 op == LITRYN_APP_OP_PAGE_ORDER || op == LITRYN_APP_OP_OWNER_DECORATIONS ||
                 op == LITRYN_APP_OP_FRAME_AUTO || op == LITRYN_APP_OP_PAGE_CREATE ||
                 op == LITRYN_APP_OP_FRAME_PROPERTIES)
        {
            r = publishing_command(allocator, op, frame + 64, length - 64, (size_t)count, &command,
                                   &create, &changes);
        }
        else if (op == LITRYN_APP_OP_PAGE_TREE)
        {
            r = tree_request(frame + 64, length - 64, (size_t)count, &command, &tree);
        }
        else if (op == LITRYN_APP_OP_FRAME_FIT)
        {
            /* Frame ID, then 0 for Fit or 1 for Extend. */
            litryn_publishing_object_id subject;
            if (count || length != 136 || !publishing_id(frame + 64, false, &subject) ||
                decode(frame + 128, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_value = (unsigned)decode(frame + 128, 8);
                command.text = frame + 64;
                command.length = strlen(subject.bytes);
            }
        }
        else if (op == LITRYN_APP_OP_FLOW_SET)
        {
            /* Flow ID, field, exact inches numerator/denominator, columns; the field after the
             * column count is `column-balance`, its columns word 0 off or 1 on, the four after it
             * the edges of its own `bleed:`, top to left (protocol 116), and the last its `size:`,
             * its columns word a named paper 1 to 8 or 0 for none (protocol 129). */
            litryn_publishing_object_id sequence_id;
            const litryn_u64 field = decode(frame + 128, 8);
            const litryn_quantity_length value = {
                .absolute = {decode(frame + 136, 8), decode(frame + 144, 8), false},
                .em = {0, 1, false}};
            if (count || length != 160 || !publishing_id(frame + 64, false, &sequence_id) ||
                field > LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6 ||
                decode(frame + 152, 8) > (field > LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 5   ? 8u
                                          : field > LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 1 ? 0u
                                          : field > LITRYN_PUBLISHING_SEQUENCE_LENGTHS     ? 1u
                                                                                           : 16u) ||
                !litryn_quantity_is_valid(
                    (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 64;
                command.length = strlen(sequence_id.bytes);
                command.furniture_field = (unsigned)field;
                command.furniture_length = value;
                command.frame_columns = (unsigned)decode(frame + 152, 8);
            }
        }
        else if (op == LITRYN_APP_OP_TEXT_STYLE || op == LITRYN_APP_OP_PARAGRAPH_STYLE)
        {
            if (count || length != 208 || !publishing_id(frame + 144, false, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                litryn_u64 target[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    target[i] = decode(frame + 64 + i * 8, 8);
                }
                if (target[7] > SIZE_MAX || target[8] > SIZE_MAX || target[9] > SIZE_MAX)
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.format_visual = true;
                    command.target = (litryn_live_edit_target){
                        target[0],         target[1],        target[2], target[3],
                        target[4],         target[5],        target[6], (size_t)target[7],
                        (size_t)target[8], (size_t)target[9]};
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_PRESET)
        {
            if (length != 136 || count || !publishing_id(frame + 64, false, &command.style) ||
                decode(frame + 128, 8) > 2)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_value = (unsigned)decode(frame + 128, 8);
            }
        }
        else if (op == LITRYN_APP_OP_PARAGRAPH_COMPOSITION)
        {
            if (count || length != 168)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                litryn_u64 target[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    target[i] = decode(frame + 64 + 8 * i, 8);
                }
                const litryn_u64 field = decode(frame + 144, 8);
                const litryn_u64 inherit = decode(frame + 152, 8);
                long value = 0;
                if (target[7] > SIZE_MAX || target[8] > SIZE_MAX || target[9] > SIZE_MAX ||
                    field >= LITRYN_COMPOSITION_FIELD_COUNT || inherit > 1 ||
                    !composition_word(decode(frame + 160, 8), &value) || (inherit && value))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.format_visual = true;
                    command.target = (litryn_live_edit_target){
                        target[0],         target[1],        target[2], target[3],
                        target[4],         target[5],        target[6], (size_t)target[7],
                        (size_t)target[8], (size_t)target[9]};
                    command.composition_field = (litryn_composition_field)field;
                    command.composition_inherit = inherit != 0;
                    command.composition_amount = value;
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_COMPOSITION)
        {
            if (count || length != 152 || !publishing_id(frame + 64, false, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                const litryn_u64 field = decode(frame + 128, 8);
                const litryn_u64 inherit = decode(frame + 136, 8);
                long value = 0;
                if (field >= LITRYN_COMPOSITION_FIELD_COUNT || inherit > 1 ||
                    !composition_word(decode(frame + 144, 8), &value) || (inherit && value))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.composition_field = (litryn_composition_field)field;
                    command.composition_inherit = inherit != 0;
                    command.composition_amount = value;
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_PROPERTY)
        {
            if (count || length < 168 || length > 423 ||
                !publishing_id(frame + 64, false, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                const litryn_u64 field = decode(frame + 128, 8);
                const litryn_u64 inherit = decode(frame + 136, 8);
                const litryn_u64 boolean = decode(frame + 144, 8);
                const litryn_u64 numerator = decode(frame + 152, 8);
                const litryn_u64 denominator = decode(frame + 160, 8);
                const size_t text = length - 168;
                /* An OpenType property's value, `tracking` and `math-font` travel as their
                 * spelling, `small`, `false`, `[1, 3]`, `0.05em`, a family name. */
                const bool textual = field == LITRYN_PRESENTATION_FAMILY ||
                                     field == LITRYN_PRESENTATION_LANGUAGE ||
                                     (field >= LITRYN_PRESENTATION_CAPS &&
                                      field < LITRYN_PRESENTATION_PROPERTY_COUNT);
                const bool flag =
                    field == LITRYN_PRESENTATION_STRONG || field == LITRYN_PRESENTATION_EMPHASIS ||
                    field == LITRYN_PRESENTATION_UNDERLINE || field == LITRYN_PRESENTATION_OVERLINE;
                /* A color travels as 0xRRGGBB over one, or (protocol 122) as a paint's spelling,
                 * a colour's or a gradient's name, with zero over one. */
                const bool painted = field == LITRYN_PRESENTATION_COLOR && !inherit && text;
                const bool color = field == LITRYN_PRESENTATION_COLOR && !inherit && !text;
                if (field >= LITRYN_PRESENTATION_PROPERTY_COUNT || inherit > 1 || boolean > 1 ||
                    (color && (numerator > 0xffffffu || denominator != 1)) ||
                    (!color && (inherit || field != LITRYN_PRESENTATION_SIZE) &&
                     (numerator || denominator != 1)) ||
                    ((inherit || !flag) && boolean) ||
                    ((inherit || !textual) && text && !painted) || (!inherit && textual && !text))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.property = (litryn_publishing_property_change){
                        .field = (litryn_presentation_property)field,
                        .inherit = inherit != 0,
                        .boolean = boolean != 0,
                        .size = {.absolute = {numerator, denominator, false}, .em = {0, 1, false}},
                        .text = frame + 168,
                        .length = text};
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_PARAGRAPH)
        {
            litryn_publishing_object_id style;
            /* A first-line style (LANGUAGE_12 §4) is named after the frame's words. */
            if (count || (length != 168 && length != 232) ||
                !publishing_id(frame + 64, false, &style) ||
                (length == 232 && !publishing_id(frame + 168, false, &command.style)))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                const litryn_u64 field = decode(frame + 128, 8);
                const litryn_u64 inherit = decode(frame + 136, 8);
                const litryn_u64 choice = decode(frame + 144, 8);
                const litryn_u64 numerator = decode(frame + 152, 8);
                const litryn_u64 denominator = decode(frame + 160, 8);
                /* Indents (LANGUAGE_12 §4) and a split's gutter are lengths; a first-line indent's
                 * choice is its sign. A drop cap takes 1 to 10 lines, a split 2 to 16 lanes. */
                const bool indent = field == LITRYN_PUBLISHING_START_INDENT ||
                                    field == LITRYN_PUBLISHING_FIRST_INDENT ||
                                    field == LITRYN_PUBLISHING_END_INDENT ||
                                    field == LITRYN_PUBLISHING_SPLIT_GUTTER;
                if (field >= LITRYN_PUBLISHING_PARAGRAPH_FIELDS || inherit > 1 ||
                    choice > (field == LITRYN_PUBLISHING_DROP_CAP ? 10u
                              : field == LITRYN_PUBLISHING_SPLIT || field == LITRYN_PUBLISHING_SPAN
                                  ? 16u
                                  : 8u) ||
                    /* A span's choice is its columns, zero for all of them. */
                    (field == LITRYN_PUBLISHING_SPAN && choice == 1) ||
                    ((field == LITRYN_PUBLISHING_COMPOSER ||
                      field == LITRYN_PUBLISHING_KEEP_WITH_NEXT ||
                      field == LITRYN_PUBLISHING_FIRST_INDENT ||
                      field == LITRYN_PUBLISHING_BASELINE_GRID_ALIGN) &&
                     choice > 1) ||
                    (field == LITRYN_PUBLISHING_BREAK_BEFORE && choice > 5) ||
                    ((inherit || (field >= LITRYN_PUBLISHING_PARAGRAPH_LENGTHS && !indent)) &&
                     (numerator || denominator != 1)) ||
                    ((inherit || field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS ||
                      (indent && field != LITRYN_PUBLISHING_FIRST_INDENT)) &&
                     choice) ||
                    (field == LITRYN_PUBLISHING_FIRST_INDENT && choice && !numerator) ||
                    (field != LITRYN_PUBLISHING_FIRST_LINE_STYLE && length != 168) ||
                    (field == LITRYN_PUBLISHING_FIRST_LINE_STYLE &&
                     (choice || length != (inherit ? 168u : 232u))))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.text = frame + 64;
                    command.length = strlen(style.bytes);
                    command.paragraph_field = (litryn_publishing_paragraph_field)field;
                    command.paragraph_inherit = inherit != 0;
                    command.paragraph_choice = indent ? 0u : (unsigned)choice;
                    command.paragraph_length = (litryn_quantity_length){
                        .absolute = {numerator, denominator, indent && choice},
                        .em = {0, 1, false}};
                }
            }
        }
        else if (op == LITRYN_APP_OP_STORY_STYLE)
        {
            litryn_publishing_object_id story;
            if (count || length != 192 || !publishing_id(frame + 64, false, &story) ||
                !publishing_id(frame + 128, true, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 64;
                command.length = strlen(story.bytes);
            }
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_PAINT)
        {
            /* The graphic, then the colour's name. */
            litryn_publishing_object_id color;
            if (count || length != 192 || !publishing_id(frame + 64, false, &command.style) ||
                !publishing_id(frame + 128, false, &color))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 128;
                command.length = strlen(color.bytes);
            }
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_LINE)
        {
            /* The graphic, the stroke's part (1 width to 7 end), or 8 its overprint and 9 its
             * paint as CMYK (LANGUAGE_12 §5), 10 its wrap, 11 its wrap gap and 12 its wrap side,
             * then its value. */
            if (count || length < 137 || length - 136 > 31 ||
                !publishing_id(frame + 64, false, &command.style) || decode(frame + 128, 8) < 1 ||
                decode(frame + 128, 8) > 12)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 128, 8);
                command.text = frame + 136;
                command.length = length - 136;
            }
        }
        else if (op == LITRYN_APP_OP_DECORATION_FIELD)
        {
            /* The artwork, the field (0 a running head, 1 the page count), the heading level (0
             * any), which (0, 1 first, 2 last) and show (0 label, 1 number, 2 title), then the
             * artwork's text frame, none for its first. */
            if (count || length < 160 || length - 160 >= LITRYN_PUBLISHING_ID_BYTES ||
                !publishing_id(frame + 64, false, &command.style) || decode(frame + 128, 8) > 1 ||
                decode(frame + 136, 8) > 6 || decode(frame + 144, 8) > 2 ||
                decode(frame + 152, 8) > 2)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 128, 8);
                command.frame_columns = (unsigned)decode(frame + 136, 8);
                command.composition_value = (unsigned)decode(frame + 144, 8);
                command.paragraph_choice = (unsigned)decode(frame + 152, 8);
                command.text = frame + 160;
                command.length = length - 160;
            }
        }
        else if (op == LITRYN_APP_OP_BOX_EDIT)
        {
            /* The box (a frame's id or a rectangle's #N), the option (0 fill, 1 stroke paint, 2
             * stroke width, 3 corner, 4 + k edge k's paint, 8 + k its width, 12 a frame's shape,
             * 13 a path frame's side, 14 its alignment, 15 its effect), then its value; or a
             * style's name and 16 + the option of its paragraph box, 12 inset and 13 box-width
             * among them; 30 a frame's vertical-align, 31 its first-baseline (protocol 113); 32 a
             * frame's column rule (protocol 115); 33 + k corner k of a frame or a rectangle,
             * top-left, top-right, bottom-right, bottom-left, and 37 + k of a style's box (protocol
             * 126). */
            const litryn_u64 field = decode(frame + 128, 8);
            if (count || length < 137 || length - 136 > 63 ||
                !publishing_id(frame + 64, false, &command.style) || field > 40)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 128, 8);
                command.text = frame + 136;
                command.length = length - 136;
            }
        }
        else if (op == LITRYN_APP_OP_COUNTER_STYLE)
        {
            /* The element, its level, then the numbering. */
            if (count || length < 80 || length - 80 > LITRYN_SEMANTIC_FORMAT_BYTES ||
                decode(frame + 64, 8) < 1 || decode(frame + 64, 8) > 3 || decode(frame + 72, 8) > 6)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 64, 8);
                command.frame_columns = (unsigned)decode(frame + 72, 8);
                command.text = frame + 80;
                command.length = length - 80;
            }
        }
        else if (op == LITRYN_APP_OP_PAGE_NUMBERING)
        {
            /* The page or paginate, the field, then the value. */
            if (count || length < 136 || length - 136 > LITRYN_PUBLISHING_PREFIX_BYTES + 8 ||
                !publishing_id(frame + 64, false, &command.style) || decode(frame + 128, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 128, 8);
                command.text = frame + 136;
                command.length = length - 136;
            }
        }
        else if (op == LITRYN_APP_OP_DOCUMENT_IDENTITY)
        {
            /* The field (4 the CMYK profile, 5 and 6 the baseline grid, 7 the paper's colour, 8
             * the slug), then the value's UTF-8 bytes. */
            if (count || length < 72 || length - 72 > LITRYN_PUBLISHING_IDENTITY_BYTES ||
                decode(frame + 64, 8) > 8)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 64, 8);
                command.text = frame + 72;
                command.length = length - 72;
            }
        }
        else if (op == LITRYN_APP_OP_FIGURE_SET)
        {
            /* Figure ordinal, field, then the value bytes. */
            if (count || length < 80 || length - 80 > 1024 || decode(frame + 64, 8) >= SIZE_MAX ||
                decode(frame + 72, 8) > LITRYN_SEMANTIC_FIGURE_SPAN)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.frame_columns = (unsigned)decode(frame + 64, 8);
                command.furniture_field = (unsigned)decode(frame + 72, 8);
                command.text = frame + 80;
                command.length = length - 80;
            }
        }
        else if (op == LITRYN_APP_OP_USE_INPUT)
        {
            /* The use's node, `#N`, its artwork's input, then the value's expression: none for
             * the input's default. */
            if (count || length < 192 || !publishing_id(frame + 64, false, &command.style) ||
                !publishing_id(frame + 128, false, &command.input))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 192;
                command.length = length - 192;
            }
        }
        else if (op == LITRYN_APP_OP_VALUE_SET)
        {
            /* The value's name, then its expression's bytes. */
            if (count || length <= 128 || !publishing_id(frame + 64, false, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 128;
                command.length = length - 128;
            }
        }
        else if (op == LITRYN_APP_OP_FONT_ADD)
        {
            /* The family, its face word, then the file's project path. */
            if (count || length <= 136 || decode(frame + 128, 8) > 3 ||
                !publishing_id(frame + 64, false, &command.style))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(frame + 128, 8);
                command.text = frame + 136;
                command.length = length - 136;
            }
        }
        else if (op == LITRYN_APP_OP_VALUE_FIX)
        {
            if (count || length <= 64 || (length - 64) % 8 || length - 64 > (size_t)16 * 8)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 64;
                command.length = length - 64;
            }
        }
        else if (op == LITRYN_APP_OP_LABEL_RENAME)
        {
            litryn_publishing_object_id to;
            if (count || length != 192 || !publishing_id(frame + 64, false, &command.style) ||
                !publishing_id(frame + 128, false, &to))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + 128;
                command.length = strlen(to.bytes);
            }
        }
        else if (op == LITRYN_APP_OP_STORY_COMPOSER)
        {
            if (count || length <= 72 || length - 72 >= LITRYN_PUBLISHING_ID_BYTES ||
                decode(frame + 64, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_value = (unsigned)decode(frame + 64, 8);
                command.text = frame + 72;
                command.length = length - 72;
            }
        }
        else if (op == LITRYN_APP_OP_NON_PRINTING)
        {
            /* Bit k for document layer k. */
            if (count || length != 72 || decode(frame + 64, 8) >= (1u << LITRYN_PUBLISHING_LAYERS))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_value = (unsigned)decode(frame + 64, 8);
            }
        }
        else if (op == LITRYN_APP_OP_SET_LANGUAGE)
        {
            const bool visual = length >= 72 && decode(frame + 64, 8) == 1;
            const size_t language_prefix = visual ? 152 : 72;
            if (count || length <= language_prefix || length - language_prefix > 255 ||
                decode(frame + 64, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = frame + language_prefix;
                command.length = length - language_prefix;
                command.format_visual = visual;
                if (visual)
                {
                    litryn_u64 target[10];
                    for (size_t i = 0; i < 10; ++i)
                    {
                        target[i] = decode(frame + 72 + 8 * i, 8);
                    }
                    if (target[7] > SIZE_MAX || target[8] > SIZE_MAX || target[9] > SIZE_MAX)
                    {
                        r = LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    else
                    {
                        command.target = (litryn_live_edit_target){
                            target[0],         target[1],        target[2], target[3],
                            target[4],         target[5],        target[6], (size_t)target[7],
                            (size_t)target[8], (size_t)target[9]};
                    }
                }
            }
        }
        else if (op == LITRYN_APP_OP_SET_COMPOSITION || op == LITRYN_APP_OP_COMPOSITION_PRESET)
        {
            long amount = 0;
            if (count || (length != 80 && length != 160) ||
                (op == LITRYN_APP_OP_SET_COMPOSITION
                     ? decode(frame + 64, 8) >= LITRYN_COMPOSITION_FIELD_COUNT ||
                           !composition_word(decode(frame + 72, 8), &amount)
                     : decode(frame + 64, 8) != 0 || decode(frame + 72, 8) > UINT_MAX))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_field = (litryn_composition_field)decode(frame + 64, 8);
                command.composition_value =
                    op == LITRYN_APP_OP_COMPOSITION_PRESET ? (unsigned)decode(frame + 72, 8) : 0u;
                command.composition_amount = amount;
                if (length == 160)
                {
                    command.format_visual = true;
                    litryn_u64 target[10];
                    for (size_t i = 0; i < 10; ++i)
                    {
                        target[i] = decode(frame + 80 + i * 8, 8);
                    }
                    if (target[7] > SIZE_MAX || target[8] > SIZE_MAX || target[9] > SIZE_MAX)
                    {
                        r = LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    else
                    {
                        command.target = (litryn_live_edit_target){
                            target[0],         target[1],        target[2], target[3],
                            target[4],         target[5],        target[6], (size_t)target[7],
                            (size_t)target[8], (size_t)target[9]};
                    }
                }
            }
        }
        else if (op == LITRYN_APP_OP_MARK_SNAPSHOT && !count && length == 80 &&
                 decode(frame + 72, 8) <= 1)
        {
            command.snapshot = decode(frame + 64, 8);
            command.saved = decode(frame + 72, 8) != 0;
        }
        else if ((op == LITRYN_APP_OP_FORMAT_STATE || op == LITRYN_APP_OP_SET_FORMAT ||
                  op == LITRYN_APP_OP_REVEAL_SOURCE || op == LITRYN_APP_OP_REVEAL_COMPONENT) &&
                 !count && (op == LITRYN_APP_OP_SET_FORMAT || !sequence))
        {
            r = format(frame + 64, length - 64, &command);
        }
        else if (count || (op != LITRYN_APP_OP_VISUAL_EDIT && length != 64))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (op == LITRYN_APP_OP_VISUAL_EDIT)
        {
            r = visual(frame + 64, length - 64, &command);
        }
        if (r == LITRYN_OK)
        {
            const clock_t command_start = clock();
            r = (op == LITRYN_APP_OP_REVEAL_SOURCE || op == LITRYN_APP_OP_REVEAL_COMPONENT)
                    ? litryn_editor_session_reveal(session, &command, &receipt)
                : op == LITRYN_APP_OP_FORMAT_STATE
                    ? litryn_editor_session_format_query(session, &command, &receipt)
                    : litryn_editor_session_execute(session, &command, &receipt);
            report.command_cpu_us = litryn_native_cpu_elapsed(command_start, clock());
            if (r == LITRYN_OK)
            {
                r = receipt.status;
            }
        }
        litryn_vector_destroy(&changes);
    }
    const bool sent =
        litryn_editor_write_sections_response(
            session, op, document, r, &receipt, &report, paint, w->q.live, w->q.peak,
            r == LITRYN_OK ? clipboard.data : NULL, r == LITRYN_OK ? clipboard.length : 0,
            r == LITRYN_OK && op == LITRYN_APP_OP_LIBRARY_GET ? &resource : NULL,
            r == LITRYN_OK && (op == LITRYN_APP_OP_LAYOUT_FACTS ||
                               op == LITRYN_APP_OP_COMMAND_SCHEMA || op == LITRYN_APP_OP_OUTLINE ||
                               op == LITRYN_APP_OP_EXPLAIN || op == LITRYN_APP_OP_LIBRARY_STATE)
                ? &facts
                : NULL,
            r == LITRYN_OK && op == LITRYN_APP_OP_PREFLIGHT ? &preflight : NULL,
            r == LITRYN_OK && (op == LITRYN_APP_OP_PROOF_PDF || op == LITRYN_APP_OP_PROOF_SVG ||
                               op == LITRYN_APP_OP_PROOF_PDFX)
                ? &proof
                : NULL,
            w->native.publication_reuse != LITRYN_PUBLICATION_REUSE_OFF ? &w->transport : NULL,
            write_all, NULL) &&
        fflush(stdout) == 0;
    if (paint)
    {
        /* Only this response sends the artifact; the next preparation serializes afresh. */
        litryn_editor_session_release_paint(session);
    }
    if (w->native.serialization && serialization_report.invoked)
    {
        ++serialization_count;
        serialization_record(&serialization_report, request, id, op, sequence, revision,
                             report.cpu_us[9]);
    }
    litryn_vector_destroy(&proof);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&clipboard);
    litryn_native_preflight_release(&preflight);
    w->native.serialization = NULL;
    if (frame != open_request)
    {
        litryn_deallocate(allocator, frame, length, 1);
    }
    w->session = session;
    w->document = document;
    w->open_request = open_request;
    w->open_length = open_length;
    w->open_status = open_status;
    w->open_receipt = open_receipt;
    w->request = request;
    w->serialization_count = serialization_count;
    return sent;
}

#ifndef __EMSCRIPTEN__
static void worker_destroy(worker *w)
{
    litryn_deallocate(w->allocator, w->open_request, w->open_length, 1);
    litryn_editor_section_transport_destroy(&w->transport);
    litryn_editor_session_destroy(w->session);
    litryn_font_opentype_destroy(w->native.fonts);
    if (w->native.math_font.length)
    {
        litryn_deallocate(w->allocator, (void *)w->native.math_font.bytes,
                          w->native.math_font.length, 1);
    }
}
#endif

/* Fills a zeroed worker in place: its allocators and the session's policy point into it. */
static bool worker_init(worker *w, char **argv)
{
    /* No fixed quota on either route (ROADMAP D11): the producer is bounded by the memory the
     * platform gives it, and the quota counts its live and peak bytes as the indicator. */
    w->q = (quota){.system = litryn_allocator_system(), .limit = SIZE_MAX};
    w->allocator = (litryn_allocator){&w->q, allocate, release};
    litryn_live_native_policy *native = &w->native;
    /* The language's default flow body, a 6in by 9in page less 0.75in margins: the value
     * sequence_defaults states in src/publishing.c and a project profile records as
     * `defaults.flowBody`. These are only the fallback scalars of a publication with no story
     * graph; a story composes against its own frames and pages. */
    if (!litryn_native_point_measure("324", &native->measure) ||
        !litryn_native_point_measure("540", &native->page_extent) ||
        fonts(w->allocator, argv, native) != LITRYN_OK)
    {
        fputs("Native font initialization refused\n", stderr);
        return false;
    }
    w->policy = litryn_live_default_policy();
    const char *reuse = getenv("LITRYN_NATIVE_PLAN_REUSE");
    if (reuse && strcmp(reuse, "on") && strcmp(reuse, "off"))
    {
        fputs("LITRYN_NATIVE_PLAN_REUSE must be on or off\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    native->reuse_plans = !reuse || strcmp(reuse, "off");
    const char *snapshot_form = getenv("LITRYN_SNAPSHOT_SEGMENTS");
    if (snapshot_form && strcmp(snapshot_form, "on") && strcmp(snapshot_form, "off"))
    {
        fputs("LITRYN_SNAPSHOT_SEGMENTS must be on or off\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    native->flat_snapshot = snapshot_form && !strcmp(snapshot_form, "off");
    native->glyph_runs = true;
    const char *page_reuse = getenv("LITRYN_PUBLICATION_REUSE");
    if (page_reuse && strcmp(page_reuse, "on") && strcmp(page_reuse, "off") &&
        strcmp(page_reuse, "verify"))
    {
        fputs("LITRYN_PUBLICATION_REUSE must be on, off or verify\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    native->publication_reuse = !page_reuse || !strcmp(page_reuse, "on")
                                    ? LITRYN_PUBLICATION_REUSE_ON
                                : !strcmp(page_reuse, "verify") ? LITRYN_PUBLICATION_REUSE_VERIFY
                                                                : LITRYN_PUBLICATION_REUSE_OFF;
    const char *profile = getenv("LITRYN_OPTIMIZER_PROFILE");
    native->profile_optimizer = profile && !strcmp(profile, "1");
#ifdef __EMSCRIPTEN__
    w->serialization = serialization_enabled() != 0;
#else
    const char *serialization_option = getenv("LITRYN_SERIALIZATION_PROFILE");
    w->serialization = serialization_option && !strcmp(serialization_option, "1");
#endif
    /* Retained publication bytes are counted apart from the producer's, so a document's admission
     * never depends on them; a failed allocation there only reuses less. No fixed bound either
     * (ROADMAP D11): the 110-page report keeps about 115 MB of pages and sections here. */
    w->retained = (quota){.system = litryn_allocator_system(), .limit = SIZE_MAX};
    const litryn_allocator retained_allocator = {&w->retained, allocate, release};
    native->retention_allocator = retained_allocator;
    if (litryn_editor_section_transport_init(&w->transport, retained_allocator) != LITRYN_OK)
    {
        fputs("Native transport initialization refused\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    /* The verify control also proves every reference the transport sends. */
    w->transport.verify = native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    /* The inspection module moves carets and hit-tests from the packet; these indexes locate. */
    native->queries_elsewhere = true;
    w->policy.native = native;
    w->policy.editable = true;
    w->policy.document.baseline.font_family = argv[2];
    w->policy.document.baseline.font_family_length = strlen(argv[2]);
    return true;
}

/* A request frame's length before the frame itself, as the stdio prefix states it. Only its
 * four-byte prefix bounds it (ROADMAP D11). */
static bool frame_length(size_t length)
{
    return length >= LITRYN_APP_REQUEST_HEADER;
}

#ifdef __EMSCRIPTEN__
/* The browser engine is called, not read from: the worker script hands each request frame to
 * litryn_worker_request, whose response is written before it returns. The session persists
 * between calls because the runtime outlives main. */
static worker browser_worker;
static bool browser_ready;

EM_JS(void, browser_take, (void *data, size_t length),
      { HEAPU8.set(globalThis.litrynRequest.subarray(0, length), data); })

EMSCRIPTEN_KEEPALIVE int litryn_worker_request(size_t length);

EMSCRIPTEN_KEEPALIVE int litryn_worker_request(size_t length)
{
    void *memory = NULL;
    if (!browser_ready || !frame_length(length) ||
        litryn_allocate(browser_worker.allocator, length, 1, &memory) != LITRYN_OK)
    {
        return 0;
    }
    browser_take(memory, length);
    return step(&browser_worker, memory, length) ? 1 : 0;
}

EM_JS(void, browser_digest_input, (void *data, size_t length),
      { HEAPU8.set(globalThis.litrynDigestInput.subarray(0, length), data); })
EM_JS(void, browser_digest_output, (const void *data),
      { globalThis.litrynDigest = HEAPU8.slice(data, data + 32); })

/* SHA-256 of the bytes in globalThis.litrynDigestInput, left in globalThis.litrynDigest, so the
 * worker script can carry unit digests synchronously as the native host does. Changes nothing
 * in the session. */
EMSCRIPTEN_KEEPALIVE int litryn_worker_digest(size_t length);

EMSCRIPTEN_KEEPALIVE int litryn_worker_digest(size_t length)
{
    void *memory = NULL;
    unsigned char digest[32];
    if (!browser_ready ||
        litryn_allocate(browser_worker.allocator, length ? length : 1, 1, &memory) != LITRYN_OK)
    {
        return 0;
    }
    browser_digest_input(memory, length);
    const litryn_result r = litryn_resource_digest(memory, length, digest);
    litryn_deallocate(browser_worker.allocator, memory, length ? length : 1, 1);
    if (r != LITRYN_OK)
    {
        return 0;
    }
    browser_digest_output(digest);
    return 1;
}
#endif

int main(int argc, char **argv)
{
    if ((argc != 7 && argc != 8) || strcmp(argv[1], "--evaluate"))
    {
        fputs("Usage: litryn_editor_worker --evaluate FAMILY REGULAR BOLD ITALIC BOLD_ITALIC "
              "[MATHS]\n",
              stderr);
        return 2;
    }
#ifdef __EMSCRIPTEN__
    browser_ready = worker_init(&browser_worker, argv);
    return browser_ready ? 0 : 2;
#else
    worker state = {0};
    worker *const w = &state;
    if (!worker_init(w, argv))
    {
        return 2;
    }
    int exit_code = 0;
#ifdef WORKER_HEAP_REUSE
    /* Large blocks come from the heap, not one mapping each: within a request, whole-document
     * arrays reuse the pages the stage before them freed, instead of each costing a page fault per
     * page from the system (an edit of the 440-page story rendered in 4.2 s instead of 5.0 s).
     * The free pages go back to the system once no request has come for ten seconds, so a
     * pause holds only live memory while editing with the ordinary pauses of typing keeps
     * reusing the same pages: trimming after every request made each edit fault and clear its
     * whole working set again (an edit at 550 pages 3.4 to 3.8 s, against 2.6 to 3.1 s), and
     * trimming after one second still did so after any pause longer than that, the time a host
     * takes to apply a large response included (350,000 faults, 1.4 GB, on such an edit at 550
     * pages; reflowing edits 2.4 to 2.8 s against 2.3 to 2.5 s). Input is unbuffered, so whether
     * a request is waiting is exactly what poll says.
     */
    mallopt(M_MMAP_MAX, 0);
    mallopt(M_TRIM_THRESHOLD, INT_MAX);
    setvbuf(stdin, NULL, _IONBF, 0);
#endif
    for (;;)
    {
#ifdef WORKER_HEAP_REUSE
        struct pollfd input = {.fd = fileno(stdin), .events = POLLIN};
        if (poll(&input, 1, 10000) == 0)
        {
            malloc_trim(0);
        }
#endif
        unsigned char prefix[4];
        if (!read_all(prefix, 4))
        {
            break;
        }
        const size_t length = (size_t)decode(prefix, 4);
        void *memory = NULL;
        if (!frame_length(length) || litryn_allocate(w->allocator, length, 1, &memory) != LITRYN_OK)
        {
            exit_code = 2;
            break;
        }
        unsigned char *frame = memory;
        if (!read_all(frame, length))
        {
            litryn_deallocate(w->allocator, frame, length, 1);
            exit_code = 2;
            break;
        }
        if (!step(w, frame, length))
        {
            exit_code = 2;
            break;
        }
    }
    worker_destroy(w);
    return exit_code;
#endif
}
