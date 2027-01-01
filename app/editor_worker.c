#include "editor_protocol.h"
#include "editor_request.h"
#include "editor_response.h"
#include "editor_session.h"
#include "font_catalogue.h"
#include "held_text.h"
#include "library.h"
#include "native_policy.h"
#include "native_presentation.h"
#include "native_timing.h"
#include "platform.h"
#include "program_files.h"
#include "publication_compile.h"
#include "resource_digest.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__GLIBC__) && !defined(__EMSCRIPTEN__)
#include <malloc.h>
#define WORKER_HEAP_REUSE 1
#endif

_Static_assert(LITRYN_APP_LIMIT_STEPS == LITRYN_LIVE_STEPS, "a gesture's steps to an inch");
_Static_assert(LITRYN_APP_LIMIT_REPEATS == LITRYN_LIVE_MAX_REPEATS,
               "visual key offer must fit the native transaction");

/* The wire names composition fields by the native schema's indices. */
#define COMPOSITION_WIRE(wire, field) \
    _Static_assert(LITRYN_APP_COMPOSITION_FIELD_##wire == (unsigned)LITRYN_COMPOSITION_##field, \
                   "composition wire field " #wire)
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
COMPOSITION_WIRE(DIRECTION, DIRECTION);
COMPOSITION_WIRE(COMPOSER, COMPOSER);
COMPOSITION_WIRE(PROTRUSION_AMOUNTS, PROTRUSION_AMOUNTS);
_Static_assert(LITRYN_APP_COMPOSITION_FIELD_PROTRUSION_AMOUNTS + 1u ==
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
    /* The quota whose live bytes count against this limit too (the producer's, for retained
     * bytes); NULL for none. */
    const struct quota *peer;
} quota;

static void *allocate(void *user, size_t size, size_t alignment)
{
    quota *q = user;
    void *p = NULL;
    const size_t live = q->live + (q->peer ? q->peer->live : 0);
    if (live > q->limit || size > q->limit - live ||
        litryn_allocate(q->system, size, alignment, &p) != LITRYN_OK)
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

/* A command's typed values that live in the frame's place for the length of one command. */
typedef struct wire_values
{
    litryn_composition_field fields[LITRYN_COMPOSITION_FIELD_COUNT];
    long values[LITRYN_COMPOSITION_FIELD_COUNT];
    litryn_publishing_style_values style;
} wire_values;

/* `count` (field, value) pairs of composition words; each field's range is its owner's. */
static bool composition_fields(const unsigned char *at, litryn_u64 count, wire_values *out)
{
    for (litryn_u64 i = 0; i < count; ++i)
    {
        const litryn_u64 field = decode(at + i * 16, 8);
        if (field >= LITRYN_COMPOSITION_FIELD_COUNT ||
            !composition_word(decode(at + i * 16 + 8, 8), &out->values[i]))
        {
            return false;
        }
        out->fields[i] = (litryn_composition_field)field;
    }
    return true;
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
    for (size_t i = 0; files && i < (size_t)count; ++i)
    {
        if (length - at < 16)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_u64 path = decode(bytes + at, 8);
        const litryn_u64 n = decode(bytes + at + 8, 8);
        if (!path || path > length - at - 16 || n > length - at - 16 - (size_t)path)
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

/* An em factor, signalled by bit 16 alone, is independent of every absolute
 * unit. Only the leading field has this representation. */
static bool relative_leading(litryn_u64 field, litryn_u64 *word)
{
    if (field != LITRYN_PUBLISHING_LEADING || *word != 65536u)
    {
        return false;
    }
    *word = 0;
    return true;
}

static litryn_quantity_length paragraph_measure(litryn_u64 n, litryn_u64 d, bool negative,
                                                bool relative)
{
    return relative ? (litryn_quantity_length){.absolute = {0, 1, false}, .em = {n, d, false}}
                    : (litryn_quantity_length){.absolute = {n, d, negative}, .em = {0, 1, false}};
}

/* A request's payload, read in order (EDITOR_APP "Names"): its words, its names and the bytes
 * after them. A name travels as its u64 byte length, then its bytes, none NUL, zero padded to a
 * multiple of eight; it names a source object and never grants visual authority, and native
 * planners own its rules. The command reads it NUL-ended in `names`, which the request holds
 * for as long as the command runs. A short, malformed or unfinished payload is a protocol error;
 * a name the request cannot hold is that failure (`status`). */
typedef struct payload_reader
{
    const unsigned char *at, *end;
    litryn_held_text *names;
    litryn_result status;
} payload_reader;

static payload_reader payload_of(const unsigned char *bytes, size_t length, litryn_held_text *names)
{
    return (payload_reader){
        .at = bytes, .end = bytes + length, .names = names, .status = LITRYN_OK};
}

/* The next `length` bytes of words: NULL, refused, when fewer are left. */
static const unsigned char *payload_words(payload_reader *p, size_t length)
{
    if (p->status == LITRYN_OK && (size_t)(p->end - p->at) < length)
    {
        p->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (p->status != LITRYN_OK)
    {
        return NULL;
    }
    const unsigned char *words = p->at;
    p->at += length;
    return words;
}

/* The next name: *out it, NUL-ended, or "" for an empty one where `empty` admits it. */
static bool payload_name(payload_reader *p, bool empty, const char **out)
{
    const unsigned char *word = payload_words(p, 8);
    if (!word)
    {
        return false;
    }
    const litryn_u64 length = decode(word, 8);
    const size_t left = (size_t)(p->end - p->at);
    const size_t pad = length <= left ? (8 - (size_t)length % 8) % 8 : 0;
    if (length > left || pad > left - (size_t)length || (!length && !empty) ||
        memchr(p->at, 0, (size_t)length))
    {
        p->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    for (size_t i = 0; i < pad; ++i)
    {
        if (p->at[length + i])
        {
            p->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
    }
    p->status = litryn_held_text_hold(p->names, p->at, (size_t)length, out);
    p->at += (size_t)length + pad;
    return p->status == LITRYN_OK;
}

/* A name, then `length` bytes of words: those words, or NULL, refused. */
static const unsigned char *payload_named(payload_reader *p, bool empty, const char **name,
                                          size_t length)
{
    return payload_name(p, empty, name) ? payload_words(p, length) : NULL;
}

/* The bytes after what was read, *length of them. */
static const unsigned char *payload_rest(payload_reader *p, size_t *length)
{
    const unsigned char *rest = p->at;
    *length = (size_t)(p->end - p->at);
    p->at = p->end;
    return rest;
}

/* Whether every byte was read and nothing refused. */
static bool payload_done(const payload_reader *p)
{
    return p->status == LITRYN_OK && p->at == p->end;
}

/* What a refused payload answers: its failure, or a protocol error. */
static litryn_result payload_refusal(const payload_reader *p)
{
    return p->status != LITRYN_OK ? p->status : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* An image request's words after its two names. */
#define IMAGE_REQUEST_WORDS 256u

/* One exact signed length of the request, absolute only. */
static bool image_length(const unsigned char *p, litryn_quantity_length *out)
{
    const litryn_u64 negative = decode(p + 16, 8);
    *out = (litryn_quantity_length){.absolute = {decode(p, 8), decode(p + 8, 8), negative == 1},
                                    .em = {0, 1, false}};
    const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = *out};
    return negative <= 1 && litryn_quantity_is_valid(q);
}

/* A frame's lengths, each signed as an image's is: exact reduced inches, no
 * browser float conversion or implicit em; x and y alone may be negative, and an unselected field
 * has the one canonical zero. */
static bool frame_lengths(const unsigned char *bytes, unsigned fields, litryn_quantity_length *out)
{
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        if (!image_length(bytes + 24 * (size_t)i, &out[i]) ||
            (!(fields & (1u << i)) && (out[i].absolute.numerator || out[i].absolute.negative)) ||
            (out[i].absolute.negative && i != LITRYN_PUBLISHING_X && i != LITRYN_PUBLISHING_Y))
        {
            return false;
        }
    }
    return true;
}

/* Text and files inserted at a selection share its format words (no wrapper or state)
 * and one place. A file goes in the line or a figure after the paragraph. */
static litryn_result insert_request(payload_reader *p, litryn_editor_command *command, bool image)
{
    const unsigned char *selection = payload_words(p, 128);
    if (!selection || litryn_editor_read_format(selection, 120, command) != LITRYN_OK ||
        command->wrapper || command->wrapper_state)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 place = decode(selection + 120, 8);
    if (place > LITRYN_LIVE_INSERT_CODE ||
        (image && place != LITRYN_LIVE_INSERT_LINE && place != LITRYN_LIVE_INSERT_BLOCK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    command->insert_place = (litryn_live_insert_place)place;
    command->text = payload_rest(p, &command->length);
    /* Code takes literal text at a caret and none over a selection. */
    return command->length || place == LITRYN_LIVE_INSERT_CODE ? LITRYN_OK
                                                               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The image's key and its page, two names; then operation 0, digest 8, x y width height 40,
 * specified 136, fit 144, content-align 152, window 160 to 256, then any PNG. CREATE and UPDATE
 * use the page, digest, lengths and specified; CROP the image's x, y and width and the window;
 * FIT the fit and content-align; FIT_ONCE the key alone. INSERT uses the digest, then the
 * selection and place as for INSERT of text and then the image bytes. Every field an operation does
 * not use is zero or empty. */
static litryn_result image_request(payload_reader *p, size_t count, litryn_editor_command *command,
                                   litryn_publishing_image *image)
{
    const char *id = NULL;
    const char *page = NULL;
    if (count || !payload_name(p, true, &id) || !payload_name(p, true, &page))
    {
        return payload_refusal(p);
    }
    const unsigned char *words = payload_words(p, IMAGE_REQUEST_WORDS);
    if (!words)
    {
        return payload_refusal(p);
    }
    const litryn_u64 operation = decode(words, 8);
    /* An image has no id (LANGUAGE §3): a new one is asked for with an empty key, an existing
     * one by its `#N`. */
    const bool create = operation == LITRYN_PUBLISHING_IMAGE_CREATE;
    const bool placing = operation <= LITRYN_PUBLISHING_IMAGE_UPDATE;
    const bool crop = operation == LITRYN_PUBLISHING_IMAGE_CROP;
    const bool fit = operation == LITRYN_PUBLISHING_IMAGE_FIT;
    const bool insert = operation == LITRYN_PUBLISHING_IMAGE_INSERT;
    if (operation > LITRYN_PUBLISHING_IMAGE_INSERT ||
        ((create || insert) ? id[0] != 0 : id[0] != '#') || (placing ? !page[0] : page[0] != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    image->id = id; /* The request's names hold them. */
    image->page_id = page;
    memcpy(image->digest, words + 8, sizeof(image->digest));
    for (size_t i = 0; i < 32; ++i)
    {
        if (!placing && !insert && image->digest[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < 4; ++i)
    {
        const bool used = placing || (crop && i < 3);
        if (!image_length(words + 40 + 24 * i, &image->lengths[i]) ||
            !image_length(words + 160 + 24 * i, &command->image_window[i]) ||
            (!used && image->lengths[i].absolute.numerator) ||
            (!crop && command->image_window[i].absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_u64 specified = decode(words + 136, 8);
    const litryn_u64 fitted = decode(words + 144, 8);
    const litryn_u64 align = decode(words + 152, 8);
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
    if (insert)
    {
        return insert_request(p, command, true);
    }
    size_t length = 0;
    const unsigned char *file = payload_rest(p, &length);
    if (!placing && length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    command->text = length ? file : NULL;
    command->length = length;
    return LITRYN_OK;
}

/* The shape's key and its page, two names; then operation 0, kind 8, five signed lengths 16,
 * RGB 136 (160 bytes). */
static litryn_result graphic_request(payload_reader *p, size_t count,
                                     litryn_editor_command *command, litryn_publishing_graphic *g)
{
    const char *id = NULL;
    const char *page = NULL;
    if (count || !payload_name(p, true, &id) || !payload_name(p, false, &page))
    {
        return payload_refusal(p);
    }
    const unsigned char *words = payload_words(p, 160);
    if (!words || !payload_done(p))
    {
        return payload_refusal(p);
    }
    const litryn_u64 operation = decode(words, 8);
    if (operation > 1 || decode(words + 8, 8) > 2 ||
        (operation != LITRYN_PUBLISHING_GRAPHIC_CREATE && !id[0]))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    g->id = id; /* The request's names hold them. */
    g->page_id = page;
    g->kind = (litryn_publishing_graphic_kind)decode(words + 8, 8);
    for (size_t i = 0; i < 5; ++i)
    {
        const unsigned char *l = words + 16 + 24 * i;
        const litryn_u64 negative = decode(l + 16, 8);
        g->lengths[i] = (litryn_quantity_length){
            .absolute = {decode(l, 8), decode(l + 8, 8), negative == 1}, .em = {0, 1, false}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[i]};
        if (negative > 1 || !litryn_quantity_is_valid(q) ||
            /* x and y may be negative, off the page; a line's run either way too. */
            (negative && i > 1 && (g->kind != LITRYN_PUBLISHING_LINE || i == 4)) ||
            (i == 4 && g->kind != LITRYN_PUBLISHING_LINE && q.as.length.absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* A line's run on the wire is its `to:`, in its own coordinates, as the request holds it. */
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_u64 color = decode(words + 136 + 8 * i, 8);
        if (color > 255)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        g->rgb[i] = (unsigned)color;
    }
    command->graphic = g;
    command->graphic_operation = (litryn_publishing_graphic_operation)operation;
    return LITRYN_OK;
}

/* Action word, two exact signed deltas, the target, before and name, three names (each may be
 * empty), the 160 bytes of a composition change, then `count` subjects, names each. *ids holds
 * the subjects' pointers. A malformed frame is a protocol error, not a refusal. */
static litryn_result tree_request(litryn_allocator allocator, payload_reader *p, size_t count,
                                  litryn_editor_command *command,
                                  litryn_publishing_tree_request *tree, litryn_vector *ids)
{
    const unsigned char *head = payload_words(p, 8 + 48);
    const char **const names[] = {&tree->target, &tree->before, &tree->name};
    for (size_t i = 0; i < 3; ++i)
    {
        if (!payload_name(p, true, names[i]))
        {
            return payload_refusal(p);
        }
    }
    const unsigned char *extra = payload_words(p, 160);
    if (!head || !extra || decode(head, 8) > LITRYN_PUBLISHING_TREE_TRANSFORM)
    {
        return payload_refusal(p);
    }
    tree->action = (litryn_publishing_tree_action_kind)decode(head, 8);
    for (size_t i = 0; i < 2; ++i)
    {
        const unsigned char *l = head + 8 + i * 24;
        const litryn_u64 negative = decode(l + 16, 8);
        const litryn_quantity_length value = {
            .absolute = {decode(l, 8), decode(l + 8, 8), negative == 1}, .em = {0, 1, false}};
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = value};
        if (negative > 1 || !litryn_quantity_is_valid(q))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *(i ? &tree->dy : &tree->dx) = value;
    }
    const litryn_u64 field = decode(extra, 8);
    const litryn_u64 clear = decode(extra + 8, 8);
    const litryn_u64 reserved = decode(extra + 112, 8) | decode(extra + 120, 8);
    const litryn_u64 specified = decode(extra + 128, 8);
    if (field > LITRYN_PUBLISHING_TREE_FIELD_ALT || clear > 1 || reserved || specified >= (1u << 5))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    tree->field = (litryn_publishing_tree_field)field;
    tree->clear = clear == 1;
    tree->specified = (unsigned)specified;
    for (size_t i = 0; i < 2; ++i)
    {
        const unsigned char *r = extra + 16 + i * 24;
        const litryn_u64 negative = decode(r + 16, 8);
        tree->ratio[i] = (litryn_quantity_rational){decode(r, 8), decode(r + 8, 8), negative == 1};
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
    /* Each subject takes at least its length's word, which bounds the count. */
    if (count > (size_t)(p->end - p->at) / 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r =
        litryn_vector_init(ids, allocator, sizeof(const char *), _Alignof(const char *));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const char *id = NULL;
        r = payload_name(p, true, &id) ? litryn_vector_append(ids, &id, 1) : payload_refusal(p);
    }
    if (r == LITRYN_OK && !payload_done(p))
    {
        r = payload_refusal(p);
    }
    tree->ids = ids->data;
    tree->count = count;
    command->tree = tree;
    return r;
}

/* `count` names after what was read, each nonempty, into *order. */
static litryn_result name_list(litryn_allocator allocator, payload_reader *p, size_t count,
                               litryn_vector *order)
{
    /* Each name takes at least its length's word, which bounds the count. */
    if (count > (size_t)(p->end - p->at) / 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r =
        litryn_vector_init(order, allocator, sizeof(const char *), _Alignof(const char *));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const char *name = NULL;
        r = payload_name(p, false, &name) ? litryn_vector_append(order, &name, 1)
                                          : payload_refusal(p);
    }
    return r == LITRYN_OK && !payload_done(p) ? payload_refusal(p) : r;
}

static litryn_result publishing_command(litryn_allocator allocator, litryn_u64 op,
                                        payload_reader *p, size_t count,
                                        litryn_editor_command *command,
                                        litryn_publishing_frame_create *create,
                                        litryn_vector *order)
{
    const char *object = NULL;
    if (op == LITRYN_APP_OP_OWNER_DECORATIONS)
    {
        /* The owner, then `count` artwork names in paint order, as many as the payload holds. */
        if (!payload_name(p, false, &object))
        {
            return payload_refusal(p);
        }
        command->text = (const unsigned char *)object;
        command->length = strlen(object);
        const litryn_result r = name_list(allocator, p, count, order);
        command->decorations = order->data;
        command->decoration_count = count;
        return r;
    }
    if (op == LITRYN_APP_OP_FRAME_CREATE)
    {
        /* Its id, page, story and the frame it follows (none: the head), then its signed
         * lengths and a word: columns in bits 0 to 31, the lengths' typed unit in bits 32 to 39. */
        const size_t lengths = (size_t)24 * LITRYN_PUBLISHING_FRAME_LENGTHS;
        if (count || !payload_name(p, true, &create->id) ||
            !payload_name(p, false, &create->page) || !payload_name(p, true, &create->story) ||
            !payload_name(p, true, &create->after))
        {
            return payload_refusal(p);
        }
        const unsigned char *words = payload_words(p, lengths + 8);
        if (!words || !payload_done(p))
        {
            return payload_refusal(p);
        }
        const litryn_u64 tail = decode(words + lengths, 8);
        if (!frame_lengths(words, (1u << LITRYN_PUBLISHING_FRAME_LENGTHS) - 1, create->lengths) ||
            !(tail & 0xffffffffu) || (tail & 0xffffffffu) > LITRYN_PUBLISHING_COLUMNS_MAX ||
            tail >> 32 >= LITRYN_PUBLISHING_UNIT_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Columns in bits 0 to 31, and the lengths' typed unit in bits 32 to 39. */
        create->columns = (unsigned)(tail & 0xffffffffu);
        create->unit = (unsigned)(tail >> 32);
        command->frame_create = create;
        return LITRYN_OK;
    }
    if (op == LITRYN_APP_OP_PAGE_ORDER)
    {
        if (!count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_result r = name_list(allocator, p, count, order);
        command->page_order = order->data;
        command->page_count = count;
        return r;
    }
    if (!payload_name(p, false, &object))
    {
        return payload_refusal(p);
    }
    command->text = (const unsigned char *)object;
    command->length = strlen(object);
    if (op == LITRYN_APP_OP_FRAME_PROPERTIES)
    {
        /* Columns, then `column-balance` (0 off, 1 on). */
        const unsigned char *words = payload_words(p, 16);
        if (count || !words || !payload_done(p))
        {
            return payload_refusal(p);
        }
        if (!decode(words, 8) || decode(words, 8) > LITRYN_PUBLISHING_COLUMNS_MAX ||
            decode(words + 8, 8) > 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command->frame_columns = (unsigned)decode(words, 8);
        command->frame_balance = decode(words + 8, 8) != 0;
        return LITRYN_OK;
    }
    if (op == LITRYN_APP_OP_FRAME_GEOMETRY)
    {
        /* The fields (litryn_publishing_frame_field) in bits 0 to 15 and their typed unit above
         * them, then the signed lengths of all, as an image's are: x and y may be negative. */
        const unsigned char *words =
            payload_words(p, 8 + (size_t)24 * LITRYN_PUBLISHING_FRAME_LENGTHS);
        if (count || !words || !payload_done(p))
        {
            return payload_refusal(p);
        }
        const litryn_u64 fields = decode(words, 8);
        if (!(fields & 0xffffu) || (fields & 0xffffu) >> LITRYN_PUBLISHING_FRAME_LENGTHS ||
            fields >> 16 >= LITRYN_PUBLISHING_UNIT_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command->frame_fields = (unsigned)fields;
        return frame_lengths(words + 8, (unsigned)(fields & 0xffffu), command->frame_lengths)
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (op == LITRYN_APP_OP_PAGE_CREATE)
    {
        return count || !payload_done(p) ? payload_refusal(p) : LITRYN_OK;
    }
    /* A thread: the story, then `count` frames. */
    const litryn_result r = name_list(allocator, p, count, order);
    command->frame_order = order->data;
    command->frame_count = count;
    return r;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
/* The response's bytes as a view of the heap: the worker script copies them before it reads them
 * or calls the engine again (which may grow the heap). */
EM_JS(void, browser_write, (const void *data, size_t length),
      { globalThis.litrynWrite(HEAPU8.subarray(data, data + length)); })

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
#ifndef __EMSCRIPTEN__
    /* The maths face is read on first use (load_math_font), but a native host names a file. */
    litryn_platform_status face;
    if (argv[6] && argv[6][0] &&
        (!litryn_platform_status_of(argv[6], &face) || face.kind != LITRYN_PLATFORM_REGULAR))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#endif
    return litryn_publication_fonts(allocator, argv[1], (const char *const *)argv + 2, &failed,
                                    &native->fonts);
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
    litryn_editor_source_transport sources;
    litryn_editor_session *session;
    litryn_u64 document;
    unsigned char *open_request;
    size_t open_length;
    litryn_result open_status;
    litryn_editor_receipt open_receipt;
    litryn_u64 request;
    size_t serialization_count;
    /* The viewport's first page and its last plus one, as the last request stated them (header
     * words LITRYN_APP_REQUEST_VIEWPORT_START and _END); 0 when not stated. The page states where
     * it is looking: it names no identity and is outside every replay. */
    litryn_u64 viewport_start, viewport_end;
    /* The pages the current request asks for before the page shows them, its first and its last
     * plus one (header words LITRYN_APP_REQUEST_ASK_START and _END), made exact in the sections it
     * renders (EDITOR_APP "Protocol"); 0 when it asks for none. Outside every replay. */
    litryn_u64 ask_start, ask_end;
    /* The pages the page's list of pages shows (header words LITRYN_APP_REQUEST_LIST_START and
     * _END), kept exact as those near the viewport are; 0 when it shows none. Outside every
     * replay. */
    litryn_u64 list_start, list_end;
    /* The pages the ends of the page's selection stand on, counted from one (header words
     * LITRYN_APP_REQUEST_ANCHOR_PAGE and _FOCUS_PAGE), kept as those are: the person may have
     * scrolled away and type there; 0 for none. Outside every replay. */
    litryn_u64 selection_pages[2];
    /* The release's maths face (LANGUAGE §7), read the first time a document holding maths needs
     * it; NULL without one. Once read it is held for the worker's life. */
    const char *math_font_path;
    bool math_font_unavailable;
    /* The release's font catalogue (font_catalogue.h): its directory, each face's bytes once read
     * (held for the worker's life) and which families could not be had. */
    const char *catalogue_path, *bundle_path;
    litryn_program_files program; /* Where they are, and the packs, when the host names none. */
    bool *catalogue_unavailable;
    /* The restricted faces the person holds a licence to embed, by their files' SHA-256s, 32 bytes
     * each (operation 108): the host's, given to every document's session. */
    litryn_vector licensed;
    bool serialization;
} worker;

/* Whether two request frames are the same request: every byte but the words from the viewport's
 * on, which say what the page shows and what it is about to show, outside replay identity. */
static bool same_request(const unsigned char *x, const unsigned char *y, size_t x_length,
                         size_t y_length)
{
    const size_t viewport = (size_t)8 * LITRYN_APP_REQUEST_VIEWPORT_START;
    const size_t after = (size_t)8 * (LITRYN_APP_REQUEST_FOCUS_PAGE + 1);
    return x_length == y_length && !memcmp(x, y, viewport) &&
           !memcmp(x + after, y + after, x_length - after);
}

/* The pages two header words state; none unless the second is past the first. */
static litryn_page_span stated_pages(litryn_u64 first, litryn_u64 end)
{
    return first < end && end <= SIZE_MAX ? (litryn_page_span){(size_t)first, (size_t)end}
                                          : (litryn_page_span){0};
}

/* The pages the next sections publication makes exact besides the edit's and the caret's, every
 * other page pending (PUBLISHING "Pending pages"): the viewport's and those the request asks for,
 * and of the pages near the viewport, those the page's list shows and those its selection ends on
 * whatever costs nothing, or with `near` all of them. Without a viewport stated the asked pages
 * stand for it, and without either every page is exact. */
static litryn_page_demand pages_demand(const worker *w, bool near)
{
    const litryn_page_span asked = stated_pages(w->ask_start, w->ask_end);
    const litryn_page_span viewport = stated_pages(w->viewport_start, w->viewport_end);
    const litryn_page_span view = viewport.end ? viewport : asked;
    if (!view.end)
    {
        return (litryn_page_demand){0};
    }
    const size_t beside = LITRYN_APP_LIMIT_NEAR_PAGES;
    litryn_page_demand demand = {
        .some = true,
        .built = {view, asked},
        .kept = {{view.first > beside ? view.first - beside : 0,
                  view.end < SIZE_MAX - beside ? view.end + beside : SIZE_MAX},
                 stated_pages(w->list_start, w->list_end)}};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_u64 page = w->selection_pages[i];
        demand.kept[2 + i] = page ? stated_pages(page - 1, page) : (litryn_page_span){0};
    }
    if (near)
    {
        memcpy(demand.built, demand.kept, sizeof(demand.built));
        demand.built[LITRYN_PAGE_SPANS - 1] = asked;
    }
    return demand;
}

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
    const litryn_u64 version = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_VERSION, 8);
    const litryn_u64 op = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_OPERATION, 8);
    const litryn_u64 id = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_DOCUMENT, 8);
    const litryn_u64 sequence = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_SEQUENCE, 8);
    const litryn_u64 revision = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_REVISION, 8);
    const litryn_u64 count = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_COUNT, 8);
    const litryn_u64 source_format =
        decode(frame + (size_t)8 * LITRYN_APP_REQUEST_SOURCE_FORMAT, 8);
    /* A source or visual edit's typing run (EDITOR_APP "Typing and Undo"), 0 when it is not typed
     * and for every other operation. */
    const litryn_u64 typing = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_TYPING, 8);
    /* How the lengths of a gesture's change came (litryn_form_given): zero for typed ones and for
     * every other operation. */
    const litryn_u64 given = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_GIVEN, 8);
    w->viewport_start = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_VIEWPORT_START, 8);
    w->viewport_end = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_VIEWPORT_END, 8);
    w->ask_start = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_ASK_START, 8);
    w->ask_end = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_ASK_END, 8);
    w->list_start = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_LIST_START, 8);
    w->list_end = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_LIST_END, 8);
    w->selection_pages[0] = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_ANCHOR_PAGE, 8);
    w->selection_pages[1] = decode(frame + (size_t)8 * LITRYN_APP_REQUEST_FOCUS_PAGE, 8);
    /* The request's payload, after its header. */
    const unsigned char *payload = frame + LITRYN_APP_REQUEST_HEADER;
    const size_t payload_length = length - LITRYN_APP_REQUEST_HEADER;
    const bool can_format = op <= UINT_MAX && litryn_app_op_formatted((unsigned)op);
    const bool can_point = op <= UINT_MAX && litryn_app_op_pointed((unsigned)op);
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
    litryn_held_text names; /* The names the request carries, for as long as it runs. */
    litryn_held_text_init(&names, allocator);
    litryn_vector typed_formats; /* litryn_editor_typing_format: those it chose for typed text. */
    litryn_vector_init(&typed_formats, allocator, sizeof(litryn_editor_typing_format),
                       _Alignof(litryn_editor_typing_format));
    if (version != LITRYN_APP_VERSION || op > UINT_MAX || !litryn_app_op_known((unsigned)op) ||
        !id || count > SIZE_MAX || source_format > 1 || (source_format && !can_format) ||
        given >= LITRYN_FORM_GIVEN_COUNT || (given && !can_point) ||
        (typing && op != LITRYN_APP_OP_SOURCE_EDIT && op != LITRYN_APP_OP_VISUAL_EDIT))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (op == LITRYN_APP_OP_EMBEDDING_LICENSED)
    {
        /* The whole list, replacing the last: Count digests of 32 bytes. No source, revision or
         * trust; every document's proofs admit them. */
        litryn_vector next = {0};
        r = sequence || count > payload_length / 32 || payload_length != 32 * count
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_vector_init(&next, allocator, 1, 1);
        r = r == LITRYN_OK && count ? litryn_vector_append(&next, payload, payload_length) : r;
        r = r == LITRYN_OK && session
                ? litryn_editor_session_embedding_licensed(session, next.data, (size_t)count)
                : r;
        if (r == LITRYN_OK)
        {
            litryn_vector_destroy(&w->licensed);
            w->licensed = next;
        }
        else
        {
            litryn_vector_destroy(&next);
        }
    }
    else if (op == LITRYN_APP_OP_OPEN || op == LITRYN_APP_OP_OPEN_WITH_FILES)
    {
        /* The candidate is built whole, files included, before the current session records the
         * Open; only a candidate that succeeded replaces it. */
        if (open_request && same_request(open_request, frame, length, open_length))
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
            const unsigned char *source = payload;
            size_t source_length = payload_length;
            litryn_live_file *files = NULL;
            size_t file_count = 0;
            size_t refused = SIZE_MAX;
            if (op == LITRYN_APP_OP_OPEN_WITH_FILES)
            {
                r = open_files(allocator, payload, payload_length, &source, &source_length, &files,
                               &file_count);
            }
            /* The date \\today prints where the document writes none (LANGUAGE "\\today"):
             * today's, kept until the document is opened again. */
            w->policy.document.baseline.date = litryn_platform_today();
            if (r == LITRYN_OK)
            {
                r = litryn_editor_session_create_with_files(allocator, id, &w->policy, source,
                                                            source_length, files, file_count,
                                                            &refused, &candidate);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_editor_session_embedding_licensed(candidate, w->licensed.data,
                                                             w->licensed.length / 32);
                if (r != LITRYN_OK)
                {
                    litryn_editor_session_destroy(candidate);
                    candidate = NULL;
                }
            }
            /* Why a refused image file was refused, read before the files are released. */
            unsigned problem = 0;
            const char *refused_path = NULL;
            if (r != LITRYN_OK && refused < file_count &&
                litryn_held_text_hold(&names, files[refused].path, files[refused].path_length,
                                      &refused_path) == LITRYN_OK)
            {
                problem = litryn_live_file_problem(allocator, refused_path, files[refused].bytes,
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
                receipt.refusal_problem = r != LITRYN_OK ? problem : 0;
                if (r == LITRYN_OK)
                {
                    /* The host's sections are the last document's, held from its session. */
                    litryn_editor_section_transport_reset(&w->transport);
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
    else if (op == LITRYN_APP_OP_PREFLIGHT)
    {
        if (payload_length != 8 || count || sequence)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(payload, 8);
            r = litryn_editor_session_preflight(session, revision, publication, &preflight);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_PROOF_PDF || op == LITRYN_APP_OP_PROOF_SVG ||
             op == LITRYN_APP_OP_PROOF_PDFX)
    {
        /* The publication; SVG's page, or PDF/X-4's time made in seconds since 1970;
         * then, last, 1 to write a document with problems as it composes, 0 to
         * refuse it (LANGUAGE "Problems and their stand-ins"). */
        const bool second = op != LITRYN_APP_OP_PROOF_PDF;
        const litryn_u64 extra = second ? decode(payload + 8, 8) : 0;
        const litryn_u64 problems =
            payload_length >= 16 ? decode(payload + payload_length - 8, 8) : 2;
        if (payload_length != (second ? 24u : 16u) || count || sequence || problems > 1 ||
            (op == LITRYN_APP_OP_PROOF_SVG && extra >= LITRYN_PUBLISHING_PAGE_NUMBERS) ||
            (op == LITRYN_APP_OP_PROOF_PDFX && extra > 253402300799u))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(payload, 8);
            r = op == LITRYN_APP_OP_PROOF_PDFX
                    ? litryn_editor_session_proof_pdfx(session, revision, publication,
                                                       (int64_t)extra, SIZE_MAX, problems, &proof)
                    : litryn_editor_session_proof(
                          session, revision, publication, op == LITRYN_APP_OP_PROOF_PDF,
                          second ? (size_t)extra : SIZE_MAX, SIZE_MAX, problems, &proof);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_PROOF_EPUB || op == LITRYN_APP_OP_PROOF_HTML)
    {
        /* The publication, the time it is made in seconds since 1970 (the EPUB's modified date),
         * 1 to write a document with problems as it composes or 0 to refuse it, then the title
         * of a document with none of its own: 1 to 255 bytes of UTF-8, no NUL. */
        const size_t title_length = payload_length > 24 ? payload_length - 24 : 0;
        const litryn_u64 time = payload_length > 24 ? decode(payload + 8, 8) : 0;
        const litryn_u64 problems = payload_length > 24 ? decode(payload + 16, 8) : 2;
        char title[256];
        if (!title_length || title_length > 255 || count || sequence || problems > 1 ||
            time > 253402300799u || memchr(payload + 24, 0, title_length))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            memcpy(title, payload + 24, title_length);
            title[title_length] = '\0';
            const litryn_u64 publication = decode(payload, 8);
            r = litryn_editor_session_proof_reflowable(
                session, revision, publication, op == LITRYN_APP_OP_PROOF_EPUB, (int64_t)time,
                title, SIZE_MAX, problems, &proof);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_LAYOUT_FACTS)
    {
        if (payload_length != 8 || count || sequence)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_u64 publication = decode(payload, 8);
            r = litryn_editor_session_facts(session, revision, publication, SIZE_MAX, &facts);
            if (r == LITRYN_OK)
            {
                report.publication = publication;
            }
        }
    }
    else if (op == LITRYN_APP_OP_LANGUAGE)
    {
        /* A request of the Language Server Protocol, as JSON: needs no trust. */
        r = !payload_length || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_language(session, revision, payload, payload_length,
                                                 SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_STATE)
    {
        r = payload_length != 0 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_library_state(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_GET)
    {
        r = payload_length != 8 || count || sequence || decode(payload, 8) >= SIZE_MAX
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_library_get(session, (size_t)decode(payload, 8), &facts,
                                                    &resource);
    }
    else if (op == LITRYN_APP_OP_LIBRARY_SUPPLY)
    {
        /* A file's exact bytes: u64 path length, path, bytes. Replay is idempotent because
         * identical bytes change nothing. Nothing is parsed as trust and no Lua runs. */
        const char *path = NULL;
        const litryn_u64 path_length = payload_length >= 8 ? decode(payload, 8) : UINT64_MAX;
        r = count || sequence || payload_length < 8 || path_length > payload_length - 8
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_held_text_hold(&names, payload + 8, (size_t)path_length, &path);
        if (r == LITRYN_OK && strlen(path) != path_length)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT; /* A NUL within its path. */
        }
        if (r == LITRYN_OK)
        {
            r = litryn_editor_session_library_supply(session, path, payload + 8 + path_length,
                                                     payload_length - 8 - (size_t)path_length);
            receipt.refusal_problem =
                r != LITRYN_OK
                    ? litryn_live_file_problem(allocator, path, payload + 8 + path_length,
                                               payload_length - 8 - (size_t)path_length)
                    : 0;
        }
    }
    else if (op == LITRYN_APP_OP_BOOK_CONTEXT)
    {
        /* This file within its book (LANGUAGE §7): u64 main file path length, that path, this
         * file's path. Once per document; the same paths again change nothing. Runs no Lua. */
        const litryn_u64 book_length = payload_length >= 8 ? decode(payload, 8) : UINT64_MAX;
        if (count || sequence || book_length > payload_length - 8)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const size_t own_length = payload_length - 8 - (size_t)book_length;
            const char *book = NULL;
            const char *own = NULL;
            r = litryn_held_text_hold(&names, payload + 8, (size_t)book_length, &book);
            r = r == LITRYN_OK
                    ? litryn_held_text_hold(&names, payload + 8 + book_length, own_length, &own)
                    : r;
            r = r != LITRYN_OK ? r
                : strlen(book) != book_length || strlen(own) != own_length
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_editor_session_book_context(session, book, own);
        }
    }
    else if (op == LITRYN_APP_OP_OUTLINE)
    {
        /* Source-derived index only: needs no trust and runs nothing. */
        r = payload_length != 0 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_outline(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_TEXT_OBJECTS)
    {
        /* Read from the last good publication of this revision: runs nothing. */
        r = payload_length != 0 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_text_objects(session, revision, SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_EXPLAIN)
    {
        /* Publication, then an optional ten-word native target. */
        if ((payload_length != 8 && payload_length != 88) || count || sequence)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            litryn_live_edit_target target = {0};
            if (payload_length == 88)
            {
                litryn_u64 words[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    words[i] = decode(payload + 8 + i * 8, 8);
                }
                target = (litryn_live_edit_target){
                    words[0], words[1], words[2],         words[3],         words[4],
                    words[5], words[6], (size_t)words[7], (size_t)words[8], (size_t)words[9]};
            }
            r = litryn_editor_session_explain(session, revision, decode(payload, 8),
                                              payload_length == 88 ? &target : NULL, SIZE_MAX,
                                              &facts);
        }
    }
    else if (op == LITRYN_APP_OP_INSPECTION)
    {
        /* The publication somebody looks into: what its sections left out, as JSON. */
        r = payload_length != 8 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_inspection(session, decode(payload, 8), SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_VALUE_GIVEN)
    {
        /* Each field's value start, eight bytes each: the value each gives, as JSON. */
        r = payload_length == 0 || (payload_length) % 8 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_value_given(session, revision, payload, payload_length,
                                                    SIZE_MAX, &facts);
    }
    else if (op == LITRYN_APP_OP_FIND)
    {
        /* Each match's UTF-16 from and to, sixteen bytes each: their places, as JSON. */
        r = payload_length == 0 || payload_length % 16 || count || sequence
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_session_find(session, revision, payload, payload_length, SIZE_MAX,
                                             &facts);
    }
    else if (op == LITRYN_APP_OP_STYLE_SETTINGS || op == LITRYN_APP_OP_STORY_SETTINGS)
    {
        const char *style = NULL;
        payload_reader body = payload_of(payload, payload_length, &names);
        if (count || sequence || !payload_name(&body, false, &style) || !payload_done(&body))
        {
            r = payload_refusal(&body);
        }
        else
        {
            r = op == LITRYN_APP_OP_STORY_SETTINGS
                    ? litryn_editor_session_story_settings(session, revision, style, &scope_state)
                    : litryn_editor_session_style_settings(session, revision, style, &scope_state);
            if (r == LITRYN_OK)
            {
                receipt.composition = &scope_state;
            }
        }
    }
    else if (op == LITRYN_APP_OP_PARAGRAPH_SETTINGS && payload_length == 16)
    {
        /* The paragraph at a source caret or range: its UTF-16 from and to, mapped
         * to the page's exact target as Show on Page maps it; the reply names that target. */
        const litryn_u64 from = decode(payload, 8);
        const litryn_u64 to = decode(payload + 8, 8);
        if (count || sequence || revision != litryn_editor_session_state(session).revision ||
            from > to || to > SIZE_MAX)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            const litryn_editor_command source = {
                .revision = revision, .from = (size_t)from, .to = (size_t)to};
            r = litryn_editor_session_reveal(session, &source, &receipt);
            receipt.has_selection = false;
            if (r == LITRYN_OK)
            {
                r = litryn_editor_session_paragraph_settings(session, receipt.reveal, &scope_state);
            }
            if (r == LITRYN_OK)
            {
                const litryn_editor_command read = {.target = receipt.reveal};
                receipt.composition = &scope_state;
                r = litryn_editor_session_paragraph_fields(session, &read, SIZE_MAX, &facts);
            }
        }
    }
    else if (op == LITRYN_APP_OP_EXTRACT_TEXT || op == LITRYN_APP_OP_PARAGRAPH_SETTINGS)
    {
        /* The formats chosen at a caret for the text typed next, in `count` records, follow a
         * paragraph's target. */
        const unsigned char *at = payload + 80;
        const bool settings = op == LITRYN_APP_OP_PARAGRAPH_SETTINGS;
        litryn_editor_command read = {0};
        r = payload_length < 80 || (!settings && count) || count > payload_length || sequence ||
                    revision != litryn_editor_session_state(session).revision
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_editor_read_typing(&at, payload + payload_length, (size_t)count,
                                            &typed_formats, &read);
        if (r != LITRYN_OK || at != payload + payload_length)
        {
            r = r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        }
        else
        {
            litryn_u64 values[10];
            for (size_t i = 0; i < 10; ++i)
            {
                values[i] = decode(payload + i * 8, 8);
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
                read.target = target;
                if (settings)
                {
                    r = litryn_editor_session_paragraph_settings(session, target, &scope_state);
                    if (r == LITRYN_OK)
                    {
                        receipt.composition = &scope_state;
                        /* With the fields its scopes write, as JSON. */
                        r = litryn_editor_session_paragraph_fields(session, &read, SIZE_MAX,
                                                                   &facts);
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
                    /* Its source follows its text (EDITING "Copied source"). */
                    litryn_vector source = {0};
                    r = r == LITRYN_OK ? litryn_vector_init(&source, allocator, 1, 1) : r;
                    r = r == LITRYN_OK ? litryn_editor_session_copy_source(session, target, &source)
                                       : r;
                    r = r == LITRYN_OK
                            ? litryn_vector_append(&clipboard, source.data, source.length)
                            : r;
                    receipt.copied_source = source.length;
                    litryn_vector_destroy(&source);
                }
            }
        }
    }
    else if (op == LITRYN_APP_OP_SOURCE_REPLACEMENTS)
    {
        /* From this response on, a response carries its source and projection as replacements of
         * the last one's (EDITOR_APP "Source replacements"); this one is whole. */
        if (payload_length != 0 || count || sequence || revision)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            w->sources.replaces = true;
            w->sources.held = false;
        }
    }
    else if (op == LITRYN_APP_OP_PREPARE_STORY)
    {
        /* Representation word followed by the story's id, whole, however long.
         * Embedded NULs cannot truncate a different submitted intention. */
        litryn_spelling story;
        litryn_spelling_init(&story, allocator);
        r = payload_length <= 8 || count || sequence || decode(payload, 8) > 1 ||
                    memchr(payload + 8, 0, payload_length - 8)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_spelling_append(&story, payload + 8, payload_length - 8);
        if (r == LITRYN_OK)
        {
            w->native.update_sections = decode(payload, 8) != 0;
            r = litryn_editor_session_prepare_story(session, revision, story.bytes, &report);
            w->native.update_sections = false;
            paint =
                r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
        }
        litryn_spelling_destroy(&story);
    }
    else if (op == LITRYN_APP_OP_COMPLETE)
    {
        /* A sections publication of the current revision exact on every page (0), or (1) on those
         * near the viewport, those the page's list shows and those its selection ends on
         * (PUBLISHING "Pending pages"). */
        const litryn_u64 near = payload_length == 8 ? decode(payload, 8) : 0;
        if (payload_length != 8 || count || sequence || near > 1 ||
            revision != litryn_editor_session_state(session).revision)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            w->native.update_sections = true;
            w->native.demand = near ? pages_demand(w, true) : (litryn_page_demand){0};
            r = litryn_editor_session_prepare(session, &report);
            w->native.update_sections = false;
            w->native.demand = (litryn_page_demand){0};
            paint =
                r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
        }
    }
    else if (op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_STATUS ||
             op == LITRYN_APP_OP_COMPOSITION_STATE || op == LITRYN_APP_OP_PREPARE_SECTIONS ||
             op == LITRYN_APP_OP_PUBLISHING_STATE)
    {
        if (payload_length != 0 || count || sequence ||
            ((op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_COMPOSITION_STATE ||
              op == LITRYN_APP_OP_PREPARE_SECTIONS || op == LITRYN_APP_OP_PUBLISHING_STATE) &&
             revision != litryn_editor_session_state(session).revision))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (op == LITRYN_APP_OP_PREPARE || op == LITRYN_APP_OP_PREPARE_SECTIONS)
        {
            w->native.update_sections = op == LITRYN_APP_OP_PREPARE_SECTIONS;
            w->native.demand =
                w->native.update_sections ? pages_demand(w, false) : (litryn_page_demand){0};
            r = litryn_editor_session_prepare(session, &report);
            w->native.update_sections = false;
            w->native.demand = (litryn_page_demand){0};
            paint =
                r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
        }
    }
    else
    {
        wire_values wire = {0};
        litryn_editor_command command = {
            .compact_source = source_format != 0,
            .given = (litryn_form_given)given,
            .typing = typing,
            .sequence = sequence,
            .reveal_component = op == LITRYN_APP_OP_REVEAL_COMPONENT,
            .revision = revision,
            .kind = op == LITRYN_APP_OP_SOURCE_EDIT          ? LITRYN_EDITOR_SOURCE_EDIT
                    : op == LITRYN_APP_OP_VISUAL_EDIT        ? LITRYN_EDITOR_VISUAL_EDIT
                    : op == LITRYN_APP_OP_UNDO               ? LITRYN_EDITOR_UNDO
                    : op == LITRYN_APP_OP_REDO               ? LITRYN_EDITOR_REDO
                    : op == LITRYN_APP_OP_EXPORT_SNAPSHOT    ? LITRYN_EDITOR_EXPORT_SNAPSHOT
                    : op == LITRYN_APP_OP_MARK_SNAPSHOT      ? LITRYN_EDITOR_MARK_SNAPSHOT
                    : op == LITRYN_APP_OP_COMPOSITION_RECORD ? LITRYN_EDITOR_COMPOSITION_RECORD
                    : op == LITRYN_APP_OP_FRAME_GEOMETRY     ? LITRYN_EDITOR_FRAME_GEOMETRY
                    : op == LITRYN_APP_OP_FRAME_THREAD       ? LITRYN_EDITOR_FRAME_THREAD
                    : op == LITRYN_APP_OP_PAGE_ORDER         ? LITRYN_EDITOR_PAGE_ORDER
                    : op == LITRYN_APP_OP_IMAGE_EDIT         ? LITRYN_EDITOR_IMAGE
                    : op == LITRYN_APP_OP_GRAPHIC_EDIT       ? LITRYN_EDITOR_GRAPHIC
                    : op == LITRYN_APP_OP_OWNER_DECORATIONS  ? LITRYN_EDITOR_OWNER_DECORATIONS
                    : op == LITRYN_APP_OP_PAGE_TREE          ? LITRYN_EDITOR_PAGE_TREE
                    : op == LITRYN_APP_OP_FRAME_FIT          ? LITRYN_EDITOR_FRAME_FIT
                    : op == LITRYN_APP_OP_STYLE_DELETE       ? LITRYN_EDITOR_STYLE_DELETE
                    : op == LITRYN_APP_OP_STYLE_DUPLICATE    ? LITRYN_EDITOR_STYLE_DUPLICATE
                    : op == LITRYN_APP_OP_STYLE_CREATE       ? LITRYN_EDITOR_STYLE_CREATE
                    : op == LITRYN_APP_OP_PARAGRAPH_COMPOSITION
                        ? LITRYN_EDITOR_PARAGRAPH_COMPOSITION
                    : op == LITRYN_APP_OP_FLOW_SET           ? LITRYN_EDITOR_FLOW_SET
                    : op == LITRYN_APP_OP_LABEL_RENAME       ? LITRYN_EDITOR_LABEL_RENAME
                    : op == LITRYN_APP_OP_VALUE_SET          ? LITRYN_EDITOR_VALUE_SET
                    : op == LITRYN_APP_OP_VALUE_FIX          ? LITRYN_EDITOR_VALUE_FIX
                    : op == LITRYN_APP_OP_FONT_ADD           ? LITRYN_EDITOR_FONT_ADD
                    : op == LITRYN_APP_OP_FIGURE_SET         ? LITRYN_EDITOR_FIGURE_SET
                    : op == LITRYN_APP_OP_DOCUMENT_IDENTITY  ? LITRYN_EDITOR_DOCUMENT_IDENTITY
                    : op == LITRYN_APP_OP_PAGE_NUMBERING     ? LITRYN_EDITOR_PAGE_NUMBERING
                    : op == LITRYN_APP_OP_MARGIN_TEXT        ? LITRYN_EDITOR_MARGIN_TEXT
                    : op == LITRYN_APP_OP_MARGIN_TYPED       ? LITRYN_EDITOR_MARGIN_TYPED
                    : op == LITRYN_APP_OP_COUNTER_STYLE      ? LITRYN_EDITOR_COUNTER_STYLE
                    : op == LITRYN_APP_OP_GRAPHIC_PAINT      ? LITRYN_EDITOR_GRAPHIC_PAINT
                    : op == LITRYN_APP_OP_GRAPHIC_LINE       ? LITRYN_EDITOR_GRAPHIC_LINE
                    : op == LITRYN_APP_OP_BOX_EDIT           ? LITRYN_EDITOR_BOX_EDIT
                    : op == LITRYN_APP_OP_DECORATION_FIELD   ? LITRYN_EDITOR_DECORATION_FIELD
                    : op == LITRYN_APP_OP_USE_INPUT          ? LITRYN_EDITOR_USE_INPUT
                    : op == LITRYN_APP_OP_PARAGRAPH_FIELDS   ? LITRYN_EDITOR_PARAGRAPH_FIELDS
                    : op == LITRYN_APP_OP_TABLE_EDIT         ? LITRYN_EDITOR_TABLE_EDIT
                    : op == LITRYN_APP_OP_PARAGRAPH_LEVEL    ? LITRYN_EDITOR_PARAGRAPH_LEVEL
                    : op == LITRYN_APP_OP_ELEMENT_STYLE      ? LITRYN_EDITOR_ELEMENT_STYLE
                    : op == LITRYN_APP_OP_LINK_EDIT          ? LITRYN_EDITOR_LINK_EDIT
                    : op == LITRYN_APP_OP_INSERT             ? LITRYN_EDITOR_INSERT
                    : op == LITRYN_APP_OP_REFERENCE          ? LITRYN_EDITOR_REFERENCE
                    : op == LITRYN_APP_OP_USE_PLACE          ? LITRYN_EDITOR_USE_PLACE
                    : op == LITRYN_APP_OP_FREE_MOVE          ? LITRYN_EDITOR_FREE_MOVE
                    : op == LITRYN_APP_OP_TEXT_OBJECT_SET    ? LITRYN_EDITOR_TEXT_OBJECT_SET
                    : op == LITRYN_APP_OP_TEXT_OBJECT_MOVE   ? LITRYN_EDITOR_TEXT_OBJECT_MOVE
                    : op == LITRYN_APP_OP_TEXT_OBJECT_DELETE ? LITRYN_EDITOR_TEXT_OBJECT_DELETE
                    : op == LITRYN_APP_OP_PARAGRAPH_KIND     ? LITRYN_EDITOR_PARAGRAPH_KIND
                    : op == LITRYN_APP_OP_PARAGRAPH_LEAVE    ? LITRYN_EDITOR_PARAGRAPH_LEAVE
                    : op == LITRYN_APP_OP_FRAME_PROPERTIES   ? LITRYN_EDITOR_FRAME_PROPERTIES
                    : op == LITRYN_APP_OP_PAGE_CREATE        ? LITRYN_EDITOR_PAGE_CREATE
                    : op == LITRYN_APP_OP_FRAME_CREATE       ? LITRYN_EDITOR_FRAME_CREATE
                    : op == LITRYN_APP_OP_PARAGRAPH_STYLE    ? LITRYN_EDITOR_PARAGRAPH_STYLE
                    : op == LITRYN_APP_OP_TEXT_STYLE         ? LITRYN_EDITOR_TEXT_STYLE
                    : op == LITRYN_APP_OP_STYLE_COMPOSITION  ? LITRYN_EDITOR_STYLE_COMPOSITION
                    : op == LITRYN_APP_OP_STYLE_PROPERTY     ? LITRYN_EDITOR_STYLE_PROPERTY
                    : op == LITRYN_APP_OP_STYLE_PARAGRAPH    ? LITRYN_EDITOR_STYLE_PARAGRAPH
                    : op == LITRYN_APP_OP_STORY_STYLE        ? LITRYN_EDITOR_STORY_STYLE
                    : op == LITRYN_APP_OP_STORY_COMPOSITION  ? LITRYN_EDITOR_STORY_COMPOSITION
                    : op == LITRYN_APP_OP_SET_LANGUAGE       ? LITRYN_EDITOR_SET_LANGUAGE
                    : op == LITRYN_APP_OP_NON_PRINTING       ? LITRYN_EDITOR_NON_PRINTING
                    : op == LITRYN_APP_OP_SET_COMPOSITION    ? LITRYN_EDITOR_SET_COMPOSITION
                    : op >= LITRYN_APP_OP_FORMAT_STATE       ? LITRYN_EDITOR_SET_FORMAT
                                                             : LITRYN_EDITOR_TRUST};
        litryn_vector changes = {0};
        litryn_publishing_frame_create create = {0};
        litryn_publishing_graphic graphic = {0};
        litryn_publishing_image image = {0};
        litryn_publishing_tree_request tree = {0};
        payload_reader body = payload_of(payload, payload_length, &names);
        if (op == LITRYN_APP_OP_SOURCE_EDIT)
        {
            r = litryn_editor_read_source_changes(allocator, payload, payload_length, (size_t)count,
                                                  &changes, &command);
            command.changes = changes.data;
            command.count = changes.length;
        }
        else if (op == LITRYN_APP_OP_IMAGE_EDIT)
        {
            r = image_request(&body, (size_t)count, &command, &image);
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_EDIT)
        {
            r = graphic_request(&body, (size_t)count, &command, &graphic);
        }
        else if ((op >= LITRYN_APP_OP_FRAME_GEOMETRY && op <= LITRYN_APP_OP_FRAME_CREATE) ||
                 op == LITRYN_APP_OP_PAGE_ORDER || op == LITRYN_APP_OP_OWNER_DECORATIONS ||
                 op == LITRYN_APP_OP_PAGE_CREATE || op == LITRYN_APP_OP_FRAME_PROPERTIES)
        {
            r = publishing_command(allocator, op, &body, (size_t)count, &command, &create,
                                   &changes);
        }
        else if (op == LITRYN_APP_OP_PAGE_TREE)
        {
            r = tree_request(allocator, &body, (size_t)count, &command, &tree, &changes);
        }
        else if (op == LITRYN_APP_OP_FRAME_FIT)
        {
            /* Frame ID, then 0 for Fit or 1 for Extend. */
            const char *subject = NULL;
            const unsigned char *words = count ? NULL : payload_named(&body, false, &subject, 8);
            if (!words || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else if (decode(words, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.composition_value = (unsigned)decode(words, 8);
                command.text = subject;
                command.length = strlen(subject);
            }
        }
        else if (op == LITRYN_APP_OP_FLOW_SET)
        {
            /* Flow ID, field, exact inches numerator/denominator, columns; the field after the
             * column count is `column-balance`, its columns word 0 off or 1 on, the four after it
             * the edges of its own `bleed:`, top to left, and the last its `size:`,
             * its columns word a named paper numbered from 1 or 0 for none. */
            const char *sequence_id = NULL;
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &sequence_id, 32);
            if (!words || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                const litryn_u64 field = decode(words, 8);
                const litryn_quantity_length value = {
                    .absolute = {decode(words + 8, 8), decode(words + 16, 8), false},
                    .em = {0, 1, false}};
                const litryn_u64 columns = decode(words + 24, 8);
                const litryn_u64 lengths = LITRYN_PUBLISHING_SEQUENCE_LENGTHS;
                /* A length's columns word is its typed unit in bits 8 to 15. */
                const bool length_field =
                    field < lengths || (field > lengths + 1 && field < lengths + 6);
                if (field > lengths + 6 ||
                    columns > (field > lengths + 5 ? 8u
                               : length_field      ? (LITRYN_PUBLISHING_UNIT_COUNT - 1u) << 8
                               : field > lengths   ? 1u
                                                   : LITRYN_PUBLISHING_COLUMNS_MAX) ||
                    (length_field && (columns & 0xffu)) ||
                    !litryn_quantity_is_valid(
                        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.text = sequence_id;
                    command.length = strlen(sequence_id);
                    command.furniture_field = (unsigned)field;
                    command.furniture_length = value;
                    /* The planner takes a length's unit there. */
                    command.frame_columns = (unsigned)(length_field ? columns >> 8 : columns);
                }
            }
        }
        else if (op == LITRYN_APP_OP_TEXT_STYLE || op == LITRYN_APP_OP_PARAGRAPH_STYLE)
        {
            /* The ten target words, then the style. */
            const unsigned char *words = payload_words(&body, 80);
            if (count || !words || !payload_name(&body, false, &command.style) ||
                !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                litryn_u64 target[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    target[i] = decode(words + i * 8, 8);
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
        else if (op == LITRYN_APP_OP_STYLE_DUPLICATE || op == LITRYN_APP_OP_STYLE_DELETE)
        {
            if (count || !payload_name(&body, false, &command.style) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_CREATE)
        {
            /* The style's id; which values are written; size, leading, space before and after as
             * numerator and denominator in inches; weight, italic, break-before, keep-with-next,
             * orphans, widows; the composition fields' count and the language's length; the
             * fields as (field, value) pairs; the language's bytes. */
            size_t tail_length = 0;
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 136);
            const unsigned char *tail = words ? payload_rest(&body, &tail_length) : NULL;
            const litryn_u64 fields = words ? decode(words + 120, 8) : 0;
            const litryn_u64 language = words ? decode(words + 128, 8) : 0;
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else if (fields > LITRYN_COMPOSITION_FIELD_COUNT || language > tail_length ||
                     tail_length != fields * 16 + language ||
                     decode(words, 8) >= 1u << LITRYN_PUBLISHING_STYLE_VALUE_COUNT ||
                     decode(words + 80, 8) > 1 || !composition_fields(tail, fields, &wire))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                litryn_quantity_length lengths[4];
                for (size_t i = 0; i < 4; ++i)
                {
                    lengths[i] = (litryn_quantity_length){
                        .absolute = {decode(words + 8 + i * 16, 8), decode(words + 16 + i * 16, 8),
                                     false},
                        .em = {0, 1, false}};
                }
                litryn_u64 counts[6];
                for (size_t i = 0; i < 6; ++i)
                {
                    counts[i] = decode(words + 72 + i * 8, 8);
                }
                if (counts[0] > 1000 || counts[2] > 5 || counts[3] > 8 || counts[4] > 8 ||
                    counts[5] > 8)
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                wire.style = (litryn_publishing_style_values){.written = (unsigned)decode(words, 8),
                                                              .size = lengths[0],
                                                              .leading = lengths[1],
                                                              .space_before = lengths[2],
                                                              .space_after = lengths[3],
                                                              .weight = (unsigned)counts[0],
                                                              .italic = counts[1] != 0,
                                                              .break_before = (unsigned)counts[2],
                                                              .keep_with_next = (unsigned)counts[3],
                                                              .orphans = (unsigned)counts[4],
                                                              .widows = (unsigned)counts[5],
                                                              .language = tail + fields * 16,
                                                              .language_length = (size_t)language};
                command.style_values = &wire.style;
                command.composition_fields = wire.fields;
                command.composition_values = wire.values;
                command.composition_count = (size_t)fields;
            }
        }
        else if (op == LITRYN_APP_OP_PARAGRAPH_COMPOSITION)
        {
            if (count || payload_length != 104)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                litryn_u64 target[10];
                for (size_t i = 0; i < 10; ++i)
                {
                    target[i] = decode(payload + 8 * i, 8);
                }
                const litryn_u64 field = decode(payload + 80, 8);
                const litryn_u64 inherit = decode(payload + 88, 8);
                long value = 0;
                if (target[7] > SIZE_MAX || target[8] > SIZE_MAX || target[9] > SIZE_MAX ||
                    field >= LITRYN_COMPOSITION_FIELD_COUNT || inherit > 1 ||
                    !composition_word(decode(payload + 96, 8), &value) || (inherit && value))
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
        else if (op == LITRYN_APP_OP_PARAGRAPH_FIELDS)
        {
            /* The paragraph's ten target words; the action (litryn_live_paragraph_action, 4 its own
             * style removed); what a set writes, 1 a text property, 2 a paragraph
             * field, 3 a box option, 4 an option of the list round it, 5 of the numbered element
             * round it, 6 of that element's kind (in its `for:` style), 7 an option bound to a
             * shared value (its name, `:` and the value's name) or 8 its `protrusion-amounts`
             * list (the entries litryn_protrusion_amounts_spell reads), and which box
             * option (0 fill, 1 corner, 2 inset, 3 box-width; 4 the stroke's paint, 5 its width, 6
             * and 7 the top edge's, 8 and 9 the bottom edge's; 10 + k inset side k, top, right,
             * bottom, left), list option (0 marker, 1
             * marker-gap, 2 numbering, 3 label-style), numbered element's option (0 numbering, 1
             * start, 2 style, 3 label-style) or kind's (0 numbering, 1 reset-at, 2 mark-style, 3
             * label-style, 4 a caption's label-separator); the 40-byte tail of a
             * style's property (op 35) or paragraph field (op 34); a new style's name, or the first
             * line's style set; then a property's text, a box option's value or an
             * option's spelling, none to remove it. */
            const unsigned char *words = count ? NULL : payload_words(&body, 144);
            const bool read = words && payload_name(&body, true, &command.style);
            size_t text = 0;
            const unsigned char *spelling = read ? payload_rest(&body, &text) : NULL;
            litryn_u64 target[10];
            for (size_t i = 0; i < 10 && read; ++i)
            {
                target[i] = decode(words + 8 * i, 8);
            }
            const litryn_u64 action = read ? decode(words + 80, 8) : 0;
            const litryn_u64 what = read ? decode(words + 88, 8) : 0;
            const litryn_u64 option = read ? decode(words + 96, 8) : 0;
            const unsigned char *tail = read ? words + 104 : NULL;
            const litryn_u64 field = read ? decode(tail, 8) : 0;
            const litryn_u64 inherit = read ? decode(tail + 8, 8) : 0;
            litryn_u64 third = read ? decode(tail + 16, 8) : 0;
            const litryn_u64 numerator = read ? decode(tail + 24, 8) : 0;
            const litryn_u64 denominator = read ? decode(tail + 32, 8) : 0;
            /* A set length's unit as typed: an indent, a gutter, a zone, leading or space. */
            const bool lengthy =
                !inherit && what == 2 &&
                (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS ||
                 field == LITRYN_PUBLISHING_START_INDENT ||
                 field == LITRYN_PUBLISHING_FIRST_INDENT || field == LITRYN_PUBLISHING_END_INDENT ||
                 field == LITRYN_PUBLISHING_SPLIT_GUTTER ||
                 field == LITRYN_PUBLISHING_HYPHENATE_ZONE);
            unsigned unit = 0;
            const bool relative = lengthy && relative_leading(field, &third);
            const bool united = !lengthy || litryn_editor_typed_unit(&third, &unit);
            const bool named = action == 3 || (what == 2 && !inherit &&
                                               field == LITRYN_PUBLISHING_FIRST_LINE_STYLE);
            bool zero = true; /* An unused tail is zeros. */
            for (size_t i = 0; read && i < (what ? 0 : 40); ++i)
            {
                zero = zero && !tail[i];
            }
            if (!read)
            {
                r = payload_refusal(&body);
            }
            /* Every value is spelled whole, however long: a property's text, a box option's, an
             * option of a list, a numbered element or its kind (a numbering format). */
            else if (!united || target[7] > SIZE_MAX || target[8] > SIZE_MAX ||
                     target[9] > SIZE_MAX || action > LITRYN_LIVE_PARAGRAPH_BOX_OFF ||
                     (action ? what != 0 : what < 1 || what > 8) || (what < 3 && option) ||
                     (what >= 7 && (option || !text)) ||
                     (what >= 3 && what <= 6 &&
                      option >= (what == 3   ? LITRYN_APP_PARAGRAPH_OPTIONS_BOX
                                 : what == 4 ? LITRYN_APP_PARAGRAPH_OPTIONS_LIST
                                 : what == 5 ? LITRYN_APP_PARAGRAPH_OPTIONS_COUNTED
                                             : LITRYN_APP_PARAGRAPH_OPTIONS_COUNTER)) ||
                     !zero || (what == 2 && text) || (what == 0 && text) || inherit > 1 ||
                     (what == 2 && (field >= LITRYN_PUBLISHING_PARAGRAPH_FIELDS ||
                                    third > UINT32_MAX || denominator == 0)) ||
                     named != (command.style[0] != 0))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.format_visual = true;
                command.target = (litryn_live_edit_target){
                    target[0], target[1], target[2],         target[3],         target[4],
                    target[5], target[6], (size_t)target[7], (size_t)target[8], (size_t)target[9]};
                command.furniture_field = (unsigned)action;
                command.frame_fields = (unsigned)what;
                command.frame_columns = (unsigned)option;
                if (what == 1)
                {
                    r = litryn_editor_read_property(tail, spelling, text, &command.property);
                }
                else if (what == 2)
                {
                    /* A first-line indent's choice is its sign (op 34). */
                    const bool signed_length = field == LITRYN_PUBLISHING_FIRST_INDENT;
                    command.paragraph_field = (litryn_publishing_paragraph_field)field;
                    command.paragraph_inherit = inherit != 0;
                    /* A length's choice is its unit (litryn_publishing_paragraph_spelling). */
                    command.paragraph_choice = lengthy ? unit : (unsigned)third;
                    command.paragraph_length =
                        paragraph_measure(numerator, denominator, signed_length && third, relative);
                }
                else
                {
                    command.text = spelling;
                    command.length = text;
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_COMPOSITION)
        {
            /* The style's name, the field, inherit and the value; `protrusion-amounts` set to a
             * list then has its entries (litryn_protrusion_amounts_spell), its value word 0. */
            size_t text = 0;
            const unsigned char *entries = NULL;
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 24);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                entries = payload_rest(&body, &text);
                const litryn_u64 field = decode(words, 8);
                const litryn_u64 inherit = decode(words + 8, 8);
                long value = 0;
                if (field >= LITRYN_COMPOSITION_FIELD_COUNT || inherit > 1 ||
                    !composition_word(decode(words + 16, 8), &value) || (inherit && value) ||
                    (text && (field != LITRYN_COMPOSITION_PROTRUSION_AMOUNTS || inherit || value)))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.composition_field = (litryn_composition_field)field;
                    command.composition_inherit = inherit != 0;
                    command.composition_amount = value;
                    command.text = entries;
                    command.length = text;
                }
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_PROPERTY)
        {
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 40);
            size_t text = 0;
            const unsigned char *spelling = words ? payload_rest(&body, &text) : NULL;
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                r = litryn_editor_read_property(words, spelling, text, &command.property);
            }
        }
        else if (op == LITRYN_APP_OP_STYLE_PARAGRAPH)
        {
            const char *style = NULL;
            /* A first-line style (LANGUAGE §4) is named after the frame's words. */
            const unsigned char *words = count ? NULL : payload_named(&body, false, &style, 40);
            const bool named = body.at != body.end;
            if (!words || (named && !payload_name(&body, false, &command.style)) ||
                !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                const litryn_u64 field = decode(words, 8);
                const litryn_u64 inherit = decode(words + 8, 8);
                litryn_u64 choice = decode(words + 16, 8);
                const litryn_u64 numerator = decode(words + 24, 8);
                const litryn_u64 denominator = decode(words + 32, 8);
                /* Indents (LANGUAGE §4), a split's gutter and a hyphenation zone are lengths; a
                 * first-line indent's choice is its sign. A drop cap takes 1 to 10 lines, a split
                 * its lanes and a span its columns, one for `none` and a span's zero for all of
                 * them, a hyphenate limit and keep-with-next any count of lines. */
                const bool indent = field == LITRYN_PUBLISHING_START_INDENT ||
                                    field == LITRYN_PUBLISHING_FIRST_INDENT ||
                                    field == LITRYN_PUBLISHING_END_INDENT ||
                                    field == LITRYN_PUBLISHING_SPLIT_GUTTER ||
                                    field == LITRYN_PUBLISHING_HYPHENATE_ZONE;
                /* A length's unit as typed. */
                unsigned unit = 0;
                const bool relative = !inherit && relative_leading(field, &choice);
                const bool united = inherit ||
                                    (field >= LITRYN_PUBLISHING_PARAGRAPH_LENGTHS && !indent) ||
                                    litryn_editor_typed_unit(&choice, &unit);
                if (!united || field >= LITRYN_PUBLISHING_PARAGRAPH_FIELDS || inherit > 1 ||
                    choice > (field == LITRYN_PUBLISHING_DROP_CAP ? 10u
                              : field == LITRYN_PUBLISHING_HYPHENATE_LIMIT ||
                                      field == LITRYN_PUBLISHING_KEEP_WITH_NEXT
                                  ? UINT32_MAX
                              : field == LITRYN_PUBLISHING_SPLIT || field == LITRYN_PUBLISHING_SPAN
                                  ? LITRYN_PUBLISHING_COLUMNS_MAX
                              : field == LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE ||
                                      field == LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER
                                  ? 16u
                              : field == LITRYN_PUBLISHING_HYPHENATE_MIN_WORD ? 32u
                                                                              : 8u) ||
                    ((field == LITRYN_PUBLISHING_FIRST_INDENT ||
                      field == LITRYN_PUBLISHING_BASELINE_GRID_ALIGN ||
                      field == LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED ||
                      field == LITRYN_PUBLISHING_KEEP_TOGETHER ||
                      field == LITRYN_PUBLISHING_INDENT_NEXT ||
                      field == LITRYN_PUBLISHING_BALANCE_LINES) &&
                     choice > 1) ||
                    /* `hyphenate-across`: 0 true, 1 false, 2 spread. */
                    (field == LITRYN_PUBLISHING_HYPHENATE_ACROSS && choice > 2) ||
                    (field == LITRYN_PUBLISHING_BREAK_BEFORE && choice > 5) ||
                    ((inherit || (field >= LITRYN_PUBLISHING_PARAGRAPH_LENGTHS && !indent)) &&
                     (numerator || denominator != 1)) ||
                    ((inherit || field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS ||
                      (indent && field != LITRYN_PUBLISHING_FIRST_INDENT)) &&
                     choice) ||
                    (field == LITRYN_PUBLISHING_FIRST_INDENT && choice && !numerator) ||
                    (field != LITRYN_PUBLISHING_FIRST_LINE_STYLE && named) ||
                    (field == LITRYN_PUBLISHING_FIRST_LINE_STYLE &&
                     (choice || named == (inherit != 0))))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.text = style;
                    command.length = strlen(style);
                    command.paragraph_field = (litryn_publishing_paragraph_field)field;
                    command.paragraph_inherit = inherit != 0;
                    /* A length's choice is its unit (litryn_publishing_paragraph_spelling). */
                    command.paragraph_choice = indent || field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS
                                                   ? unit
                                                   : (unsigned)choice;
                    command.paragraph_length =
                        paragraph_measure(numerator, denominator, indent && choice, relative);
                }
            }
        }
        else if (op == LITRYN_APP_OP_STORY_STYLE)
        {
            const char *story = NULL;
            if (count || !payload_name(&body, false, &story) ||
                !payload_name(&body, true, &command.style) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.text = story;
                command.length = strlen(story);
            }
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_PAINT)
        {
            /* The graphic, then the colour's name. */
            const char *color = NULL;
            if (count || !payload_name(&body, false, &command.style) ||
                !payload_name(&body, false, &color) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.text = color;
                command.length = strlen(color);
            }
        }
        else if (op == LITRYN_APP_OP_GRAPHIC_LINE)
        {
            /* The graphic, the stroke's part (1 width to 7 end), or 8 its overprint and 9 its
             * paint as CMYK (LANGUAGE §5), 10 its wrap, 11 its wrap gap and 12 its wrap side,
             * then its value. */
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 8);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.text = payload_rest(&body, &command.length);
                r = decode(words, 8) < 1 || decode(words, 8) > 12 || !command.length
                        ? LITRYN_ERROR_INVALID_ARGUMENT
                        : LITRYN_OK;
            }
        }
        else if (op == LITRYN_APP_OP_DECORATION_FIELD)
        {
            /* The artwork, the field (0 a running head, 1 the page count), the heading level (0
             * any), which (0, 1 first, 2 last) and show (0 label, 1 number, 2 title, 3
             * label-title), then the
             * artwork's text frame, none for its first. */
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 32);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else if (decode(words, 8) > 1 || decode(words + 8, 8) > 6 ||
                     decode(words + 16, 8) > 2 || decode(words + 24, 8) > 3)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.frame_columns = (unsigned)decode(words + 8, 8);
                command.composition_value = (unsigned)decode(words + 16, 8);
                command.paragraph_choice = (unsigned)decode(words + 24, 8);
                command.text = payload_rest(&body, &command.length);
            }
        }
        else if (op == LITRYN_APP_OP_BOX_EDIT)
        {
            /* The box (a frame's id or a rectangle's #N), the option (0 fill, 1 stroke paint, 2
             * stroke width, 3 corner, 4 + k edge k's paint, 8 + k its width, 12 a frame's shape,
             * 13 a path frame's side, 14 its alignment, 15 its effect), then its value; or a
             * style's name and 16 + the option of its paragraph box, 12 inset and 13 box-width
             * among them; 30 a frame's vertical-align, 31 its first-baseline; 32 a
             * frame's column rule; 33 + k corner k of a frame or a rectangle,
             * top-left, top-right, bottom-right, bottom-left, and 37 + k of a style's box; 41 + k
             * side k of a style's box inset, top, right, bottom, left. An empty value takes the
             * box's own part away. */
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 8);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.text = payload_rest(&body, &command.length);
                /* An empty value takes the box's own part away (litryn_publishing_box_edit). */
                r = decode(words, 8) > 44 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
            }
        }
        else if (op == LITRYN_APP_OP_COUNTER_STYLE)
        {
            /* The element, its level, the option (0 numbering, 1 reset-at, 2 mark-style, 3
             * label-style), a figure's kind (a name, empty for every figure), then
             * the value. */
            const unsigned char *words = count ? NULL : payload_words(&body, 24);
            if (!words || !payload_name(&body, true, &command.style))
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.frame_columns = (unsigned)decode(words + 8, 8);
                command.paragraph_choice = (unsigned)decode(words + 16, 8);
                command.text = payload_rest(&body, &command.length);
                r = decode(words, 8) < 1 || decode(words, 8) > 7 || decode(words + 8, 8) > 6 ||
                            decode(words + 16, 8) > 3
                        ? LITRYN_ERROR_INVALID_ARGUMENT
                        : LITRYN_OK;
            }
        }
        else if (op == LITRYN_APP_OP_PAGE_NUMBERING)
        {
            /* The page or paginate, the field, then the value. */
            const unsigned char *words =
                count ? NULL : payload_named(&body, false, &command.style, 8);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.text = payload_rest(&body, &command.length);
                r = decode(words, 8) > 1 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
            }
        }
        else if (op == LITRYN_APP_OP_MARGIN_TEXT)
        {
            /* The page or paginate (empty: the document), the field and the slots' kinds, then
             * their texts. */
            const unsigned char *words =
                count ? NULL : payload_named(&body, true, &command.style, 16);
            if (!words)
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.furniture_field = (unsigned)decode(words, 8);
                command.composition_value = (unsigned)decode(words + 8, 8);
                command.text = payload_rest(&body, &command.length);
                r = decode(words, 8) > 1 || decode(words + 8, 8) >= 1u << 10
                        ? LITRYN_ERROR_INVALID_ARGUMENT
                        : LITRYN_OK;
            }
        }
        else if (op == LITRYN_APP_OP_MARGIN_TYPED)
        {
            /* The field and the page, then the text typed there, of any length. */
            if (count || payload_length < 16 || decode(payload, 8) > 1 ||
                decode(payload + 8, 8) > SIZE_MAX)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(payload, 8);
                command.from = (size_t)decode(payload + 8, 8);
                command.text = payload + 16;
                command.length = (size_t)(payload_length - 16);
            }
        }
        else if (op == LITRYN_APP_OP_DOCUMENT_IDENTITY)
        {
            /* The field (4 the CMYK profile, 5 and 6 the baseline grid, 7 the paper's colour, 8
             * the slug, 9 a language's hyphenation exceptions: its tag, NUL, then its words),
             * then the value's UTF-8 bytes, of any length. */
            if (count || payload_length < 8 || decode(payload, 8) > 9)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.furniture_field = (unsigned)decode(payload, 8);
                command.text = payload + 8;
                command.length = payload_length - 8;
            }
        }
        else if (op == LITRYN_APP_OP_FIGURE_SET)
        {
            /* Figure ordinal, field, then the value bytes, however many. */
            if (count || payload_length < 16 || decode(payload, 8) >= SIZE_MAX ||
                decode(payload + 8, 8) > LITRYN_EDITOR_FIGURE_SPAN)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.frame_columns = (unsigned)decode(payload, 8);
                command.furniture_field = (unsigned)decode(payload + 8, 8);
                command.text = payload + 16;
                command.length = payload_length - 16;
            }
        }
        else if (op == LITRYN_APP_OP_USE_INPUT || op == LITRYN_APP_OP_USE_PLACE)
        {
            /* Input: the use's node, its artwork's input and the value's expression (empty
             * for the default). Place: the artwork's name, page id and input expressions. */
            if (count || !payload_name(&body, false, &command.style) ||
                !payload_name(&body, false, &command.input))
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.text = payload_rest(&body, &command.length);
            }
        }
        else if (op == LITRYN_APP_OP_FREE_MOVE)
        {
            /* Its index among its story's figures, the grip dragged (0 its box: a move; else the
             * edge held across in bits 0-1 and down in bits 2-3, 1 the left or top and 2 the right
             * or bottom, Alt in bit 4, Shift in bit 5), the pointer's displacement across and down
             * in a gesture's steps (LITRYN_LIVE_STEPS), then its story's id. */
            const litryn_u64 grip = payload_length > 32 ? decode(payload + 8, 8) : 64;
            if (count || payload_length <= 32 || decode(payload, 8) >= SIZE_MAX || grip > 63)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.from = (size_t)decode(payload, 8);
                command.to = (size_t)grip;
                command.text = payload + 16;
                command.length = payload_length - 16;
            }
        }
        else if (op == LITRYN_APP_OP_PARAGRAPH_KIND)
        {
            /* A format's selection (its wrapper and state words zero), then the kind and a
             * heading's level: kind in bits 0 to 7, level in bits 8 to 15. */
            const litryn_u64 word = payload_length == 128 ? decode(payload + 120, 8) : 0;
            r = count || payload_length != 128 ? LITRYN_ERROR_INVALID_ARGUMENT
                                               : litryn_editor_read_format(payload, 120, &command);
            if (r == LITRYN_OK &&
                (command.wrapper || command.wrapper_state || word >> 16 ||
                 (word & 0xFF) > LITRYN_LIVE_KIND_BODY ||
                 ((word & 0xFF) == LITRYN_LIVE_KIND_HEADING) != ((word >> 8) != 0) ||
                 (word >> 8) > 6))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (r == LITRYN_OK)
            {
                command.paragraph_kind = (litryn_live_paragraph_kind)(word & 0xFF);
                command.level = (unsigned)(word >> 8);
            }
        }
        else if (op == LITRYN_APP_OP_PARAGRAPH_LEVEL)
        {
            /* A format's selection (its wrapper and state words zero), then what it acts on in bits
             * 0 to 7 and bit 8 for one level in. */
            const litryn_u64 word = payload_length == 128 ? decode(payload + 120, 8) : 0;
            r = count || payload_length != 128 ? LITRYN_ERROR_INVALID_ARGUMENT
                                               : litryn_editor_read_format(payload, 120, &command);
            if (r == LITRYN_OK && (command.wrapper || command.wrapper_state || word >> 9 ||
                                   (word & 0xFF) > LITRYN_LIVE_LEVEL_HEADING))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            command.level_of =
                r == LITRYN_OK ? (litryn_live_level_of)(word & 0xFF) : LITRYN_LIVE_LEVEL_EITHER;
            command.deeper = word >> 8;
        }
        else if (op == LITRYN_APP_OP_TABLE_EDIT)
        {
            /* A format's selection (its wrapper and state words zero), then the operation. */
            const litryn_u64 operation = payload_length == 128 ? decode(payload + 120, 8) : 0;
            r = count || payload_length != 128 ? LITRYN_ERROR_INVALID_ARGUMENT
                                               : litryn_editor_read_format(payload, 120, &command);
            if (r == LITRYN_OK && (command.wrapper || command.wrapper_state ||
                                   operation > (litryn_u64)LITRYN_TABLE_TURN_RIGHT))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            command.table_operation =
                r == LITRYN_OK ? (litryn_table_operation)operation : LITRYN_TABLE_JOIN;
        }
        else if (op == LITRYN_APP_OP_ELEMENT_STYLE)
        {
            /* A format's selection and one style name, empty to take it away. */
            const unsigned char *words = payload_words(&body, 120);
            const char *style = NULL;
            if (count || !words || !payload_name(&body, true, &style) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                r = litryn_editor_read_format(words, 120, &command);
                if (r == LITRYN_OK && (command.wrapper || command.wrapper_state))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                command.text = style;
                command.length = strlen(style);
            }
        }
        else if (op == LITRYN_APP_OP_LINK_EDIT)
        {
            /* A format's selection (its wrapper and state words zero), 1 to take the links away,
             * else 0 and their target. */
            const litryn_u64 away = payload_length >= 128 ? decode(payload + 120, 8) : 2;
            r = count || away > 1 || (away && payload_length > 128)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_editor_read_format(payload, 120, &command);
            if (r == LITRYN_OK && (command.wrapper || command.wrapper_state))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            command.take_away = away == 1;
            command.text = r == LITRYN_OK ? payload + 128 : NULL;
            command.length = r == LITRYN_OK ? payload_length - 128 : 0;
        }
        else if (op == LITRYN_APP_OP_REFERENCE)
        {
            /* The format selection, the target to name (both zero for one
             * with an id), what to show, then its id or a proposed name. */
            const unsigned char *words = payload_words(&body, 144);
            const char *name = NULL;
            if (count || !words || !payload_name(&body, false, &name) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                const litryn_u64 from = decode(words + 120, 8);
                const litryn_u64 to = decode(words + 128, 8);
                const litryn_u64 show = decode(words + 136, 8);
                r = litryn_editor_read_format(words, 120, &command);
                if (r == LITRYN_OK &&
                    (command.wrapper || command.wrapper_state || to > SIZE_MAX ||
                     ((from || to) && from >= to) || show > LITRYN_LIVE_REFERENCE_PAGE))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (r == LITRYN_OK)
                {
                    command.reference =
                        (litryn_live_reference){.from = (size_t)from,
                                                .to = (size_t)to,
                                                .show = (litryn_live_reference_show)show};
                    command.text = name;
                    command.length = strlen(name);
                }
            }
        }
        else if (op == LITRYN_APP_OP_INSERT)
        {
            r = count ? LITRYN_ERROR_INVALID_ARGUMENT : insert_request(&body, &command, false);
        }
        else if (op == LITRYN_APP_OP_PARAGRAPH_LEAVE)
        {
            /* Where the caret or selection now is: a format's selection, its wrapper and state
             * words zero, or nothing for one in no text. */
            command.from = command.to = SIZE_MAX;
            r = count            ? LITRYN_ERROR_INVALID_ARGUMENT
                : payload_length ? litryn_editor_read_format(payload, payload_length, &command)
                                 : LITRYN_OK;
            r = r == LITRYN_OK && (command.wrapper || command.wrapper_state)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : r;
        }
        else if (op == LITRYN_APP_OP_TEXT_OBJECT_MOVE)
        {
            /* Its index among its story's figures, the text position as a collapsed visual target
             * (ten ids, as a visual edit's), then its story's id. */
            litryn_u64 v[11] = {0};
            for (size_t i = 0; payload_length > 88 && i < 11; ++i)
            {
                v[i] = decode(payload + i * 8, 8);
            }
            if (count || payload_length <= 88 || v[0] >= SIZE_MAX || v[8] > SIZE_MAX ||
                v[9] > SIZE_MAX || v[10] > SIZE_MAX)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.from = (size_t)v[0];
                command.target = (litryn_live_edit_target){
                    v[1], v[2], v[3],         v[4],         v[5],
                    v[6], v[7], (size_t)v[8], (size_t)v[9], (size_t)v[10]};
                command.text = payload + 88;
                command.length = payload_length - 88;
            }
        }
        else if (op == LITRYN_APP_OP_TEXT_OBJECT_DELETE)
        {
            /* Its index among its story's figures, 1 when the last key chose it standing apart
             * (else 0), its publication, then its story's id. */
            if (count || payload_length <= 24 || decode(payload, 8) >= SIZE_MAX ||
                decode(payload + 8, 8) > 1 || !decode(payload + 16, 8))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.from = (size_t)decode(payload, 8);
                command.taking = decode(payload + 8, 8) == 1;
                command.target.publication = decode(payload + 16, 8);
                command.text = payload + 24;
                command.length = payload_length - 24;
            }
        }
        else if (op == LITRYN_APP_OP_TEXT_OBJECT_SET)
        {
            /* Its index among its story's figures, then its story's id and each option's name
             * and spelling, NUL-ended. */
            if (count || payload_length <= 8 || decode(payload, 8) >= SIZE_MAX)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.from = (size_t)decode(payload, 8);
                command.text = payload + 8;
                command.length = payload_length - 8;
            }
        }
        else if (op == LITRYN_APP_OP_VALUE_SET)
        {
            /* The value's name, then its expression's bytes. */
            if (count || !payload_name(&body, false, &command.style) || body.at == body.end)
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.text = payload_rest(&body, &command.length);
            }
        }
        else if (op == LITRYN_APP_OP_FONT_ADD)
        {
            /* Each held font file's project path, NUL after each. */
            if (count || payload_length == 0 || payload[payload_length - 1] != 0)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = payload;
                command.length = payload_length;
            }
        }
        else if (op == LITRYN_APP_OP_VALUE_FIX)
        {
            if (count || payload_length == 0 || (payload_length) % 8 ||
                payload_length > (size_t)16 * 8)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = payload;
                command.length = payload_length;
            }
        }
        else if (op == LITRYN_APP_OP_LABEL_RENAME)
        {
            const char *to = NULL;
            if (count || !payload_name(&body, false, &command.style) ||
                !payload_name(&body, false, &to) || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                command.text = to;
                command.length = strlen(to);
            }
        }
        else if (op == LITRYN_APP_OP_STORY_COMPOSITION)
        {
            /* The story, then a composition field, inherit and its value word, as a style's. */
            const char *story = NULL;
            const unsigned char *words = count ? NULL : payload_named(&body, false, &story, 24);
            if (!words || !payload_done(&body))
            {
                r = payload_refusal(&body);
            }
            else
            {
                const litryn_u64 field = decode(words, 8);
                const litryn_u64 inherit = decode(words + 8, 8);
                long value = 0;
                if (field >= LITRYN_COMPOSITION_FIELD_COUNT || inherit > 1 ||
                    !composition_word(decode(words + 16, 8), &value) || (inherit && value))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else
                {
                    command.text = story;
                    command.length = strlen(story);
                    command.composition_field = (litryn_composition_field)field;
                    command.composition_inherit = inherit != 0;
                    command.composition_amount = value;
                }
            }
        }
        else if (op == LITRYN_APP_OP_NON_PRINTING)
        {
            /* Count document layers by index, a word each, however many. */
            r = count > payload_length / 8 || payload_length != 8 * count
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_vector_init(&changes, allocator, sizeof(size_t), _Alignof(size_t));
            r = r == LITRYN_OK ? litryn_vector_reserve_exact(&changes, (size_t)count) : r;
            for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
            {
                const litryn_u64 layer = decode(payload + 8 * k, 8);
                const size_t index = (size_t)layer;
                r = layer > SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT
                                     : litryn_vector_append(&changes, &index, 1);
            }
            command.layers = changes.data;
            command.layer_count = (size_t)count;
        }
        else if (op == LITRYN_APP_OP_SET_LANGUAGE)
        {
            const bool visual = payload_length >= 8 && decode(payload, 8) == 1;
            const size_t language_prefix = visual ? 88 : 8;
            if (count || payload_length <= language_prefix || decode(payload, 8) > 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                command.text = payload + language_prefix;
                command.length = payload_length - language_prefix;
                command.format_visual = visual;
                if (visual)
                {
                    litryn_u64 target[10];
                    for (size_t i = 0; i < 10; ++i)
                    {
                        target[i] = decode(payload + 8 + 8 * i, 8);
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
        else if (op == LITRYN_APP_OP_SET_COMPOSITION || op == LITRYN_APP_OP_COMPOSITION_RECORD)
        {
            /* SET_COMPOSITION: one field and its value. COMPOSITION_RECORD: the fields' count,
             * then (field, value) pairs. Either may end with the visual target it formats. */
            long amount = 0;
            const bool record = op == LITRYN_APP_OP_COMPOSITION_RECORD;
            const litryn_u64 fields = record ? decode(payload, 8) : 0;
            const size_t base =
                record && fields <= LITRYN_COMPOSITION_FIELD_COUNT ? 8 + (size_t)fields * 16 : 16;
            if (count || (payload_length != base && payload_length != base + 80) ||
                (record ? fields > LITRYN_COMPOSITION_FIELD_COUNT ||
                              !composition_fields(payload + 8, fields, &wire)
                        : decode(payload, 8) >= LITRYN_COMPOSITION_FIELD_COUNT ||
                              !composition_word(decode(payload + 8, 8), &amount)))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                if (record)
                {
                    command.composition_fields = wire.fields;
                    command.composition_values = wire.values;
                    command.composition_count = (size_t)fields;
                }
                else
                {
                    command.composition_field = (litryn_composition_field)decode(payload, 8);
                    command.composition_amount = amount;
                }
                if (payload_length == base + 80)
                {
                    command.format_visual = true;
                    litryn_u64 target[10];
                    for (size_t i = 0; i < 10; ++i)
                    {
                        target[i] = decode(payload + base + i * 8, 8);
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
        else if (op == LITRYN_APP_OP_MARK_SNAPSHOT && !count && payload_length == 16 &&
                 decode(payload + 8, 8) <= 1)
        {
            command.snapshot = decode(payload, 8);
            command.saved = decode(payload + 8, 8) != 0;
        }
        else if ((op == LITRYN_APP_OP_FORMAT_STATE || op == LITRYN_APP_OP_SET_FORMAT ||
                  op == LITRYN_APP_OP_REVEAL_SOURCE || op == LITRYN_APP_OP_REVEAL_COMPONENT) &&
                 !count && (op == LITRYN_APP_OP_SET_FORMAT || !sequence))
        {
            r = litryn_editor_read_format(payload, payload_length, &command);
        }
        else if (count || (op != LITRYN_APP_OP_VISUAL_EDIT && payload_length != 0))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (op == LITRYN_APP_OP_VISUAL_EDIT)
        {
            r = litryn_editor_read_visual(payload, payload_length, &typed_formats, &changes,
                                          &command);
        }
        if (r == LITRYN_OK)
        {
            const litryn_u64 command_start = litryn_native_cpu_now();
            r = (op == LITRYN_APP_OP_REVEAL_SOURCE || op == LITRYN_APP_OP_REVEAL_COMPONENT)
                    ? litryn_editor_session_reveal(session, &command, &receipt)
                : op == LITRYN_APP_OP_FORMAT_STATE
                    ? litryn_editor_session_format_query(session, &command, &receipt)
                    : litryn_editor_session_execute(session, &command, &receipt);
            report.command_cpu_us =
                litryn_native_cpu_elapsed(command_start, litryn_native_cpu_now());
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
            r == LITRYN_OK &&
                    (op == LITRYN_APP_OP_LAYOUT_FACTS || op == LITRYN_APP_OP_OUTLINE ||
                     op == LITRYN_APP_OP_EXPLAIN || op == LITRYN_APP_OP_INSPECTION ||
                     op == LITRYN_APP_OP_LIBRARY_STATE || op == LITRYN_APP_OP_PARAGRAPH_SETTINGS ||
                     op == LITRYN_APP_OP_VALUE_GIVEN || op == LITRYN_APP_OP_TEXT_OBJECTS ||
                     op == LITRYN_APP_OP_FIND || op == LITRYN_APP_OP_LANGUAGE)
                ? &facts
                : NULL,
            r == LITRYN_OK && op == LITRYN_APP_OP_PREFLIGHT ? &preflight : NULL,
            r == LITRYN_OK && (op == LITRYN_APP_OP_PROOF_PDF || op == LITRYN_APP_OP_PROOF_SVG ||
                               op == LITRYN_APP_OP_PROOF_PDFX || op == LITRYN_APP_OP_PROOF_EPUB ||
                               op == LITRYN_APP_OP_PROOF_HTML)
                ? &proof
                : NULL,
            w->native.publication_reuse != LITRYN_PUBLICATION_REUSE_OFF ? &w->transport : NULL,
            &w->sources, write_all, NULL) &&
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
    litryn_held_text_destroy(&names);
    litryn_vector_destroy(&typed_formats);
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
    litryn_editor_source_transport_destroy(&w->sources);
    litryn_editor_session_destroy(w->session);
    litryn_vector_destroy(&w->licensed);
    litryn_program_files_release(&w->program);
    litryn_font_opentype_destroy(w->native.fonts);
    if (w->native.math_font.length)
    {
        litryn_deallocate(w->allocator, (void *)w->native.math_font.bytes,
                          w->native.math_font.length, 1);
    }
    if (w->native.catalogue)
    {
        litryn_font_catalogue_release(w->allocator, w->native.catalogue);
        litryn_deallocate(w->allocator, w->native.catalogue,
                          litryn_font_catalogue_face_count() * sizeof(litryn_font_resource),
                          _Alignof(litryn_font_resource));
    }
    if (w->catalogue_unavailable)
    {
        litryn_deallocate(w->allocator, w->catalogue_unavailable,
                          litryn_font_catalogue_family_count() * sizeof(bool), _Alignof(bool));
    }
}
#endif

#ifdef __EMSCRIPTEN__
/* Makes the file at `path` present in the module's file system, fetching it on first use
 * (apps/editor/browser/engine.mjs checks its bytes); nonzero when it is there. */
EM_JS(int, browser_fetch_file, (const char *path),
      { return globalThis.litrynFetchFile(UTF8ToString(path)) ? 1 : 0; })
#endif

/* The policy's maths-face loader: reads the face the first time a document holding maths needs
 * it, so a browser fetches it only then. A face that cannot be had (the file unreadable or not
 * fetched) is not tried again until the browser is back online or an opened project supplies it
 * (litryn_worker_online): maths stays refused where it stands, as in a worker without one; a
 * refused allocation leaves it to the next document that needs it. */
static void load_math_font(void *user)
{
    worker *const w = user;
    if (!w->math_font_path || w->math_font_unavailable)
    {
        return;
    }
#ifdef __EMSCRIPTEN__
    if (!browser_fetch_file(w->math_font_path))
    {
        w->math_font_unavailable = true;
        return;
    }
#endif
    litryn_vector bytes = {0};
    litryn_result r =
        litryn_platform_read_file(w->allocator, w->math_font_path, SIZE_MAX, &bytes, NULL);
    if (r == LITRYN_OK)
    {
        r = bytes.length ? litryn_vector_shrink_exact(&bytes) : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        w->math_font_unavailable = r != LITRYN_ERROR_OUT_OF_MEMORY;
        return;
    }
    w->native.math_font = (litryn_font_resource){.bytes = bytes.data, .length = bytes.length};
}

/* The policy's catalogue loader: reads a family's faces the first time a document names it, so a
 * browser fetches them only then, each checked against the release's digest. A family that cannot
 * be had is not tried again until the host reports it is online (litryn_worker_online): its text
 * is set in what stands in for it, a missing font (3421). */
static void load_catalogue(void *user, size_t family)
{
    worker *const w = user;
    if (w->catalogue_unavailable[family])
    {
        return;
    }
    const char *const directory =
        litryn_font_catalogue_directory(family, w->catalogue_path, w->bundle_path);
#ifdef __EMSCRIPTEN__
    const litryn_font_catalogue_family *f = litryn_font_catalogue_family_at(family);
    for (size_t i = 0; i < f->count; ++i)
    {
        char path[4096];
        const int n = snprintf(path, sizeof(path), "%s/%s", directory,
                               litryn_font_catalogue_face_at(f->first + i)->path);
        if (n < 0 || (size_t)n >= sizeof(path) || !browser_fetch_file(path))
        {
            w->catalogue_unavailable[family] = true;
            return;
        }
    }
#endif
    size_t failed = SIZE_MAX;
    const litryn_result r =
        litryn_font_catalogue_read(w->allocator, directory, family, w->native.catalogue, &failed);
    w->catalogue_unavailable[family] = r != LITRYN_OK && r != LITRYN_ERROR_OUT_OF_MEMORY;
}

/* Fills a zeroed worker in place: its allocators and the session's policy point into it. */
static bool worker_init(worker *w, char **argv)
{
    /* No fixed quota on either route (DEVELOPMENT "No artificial limits"): the producer is bounded
     * by the memory the platform gives it, read when the worker starts (litryn_native_memory_quota:
     * available memory less a headroom, or a WebAssembly module's maximum), so a document past it
     * is refused, never ended by the system; LITRYN_MEMORY (a size, as `litryn compile --memory`)
     * overrides it. The quota counts live and peak bytes as the indicator. */
    size_t limit = litryn_native_memory_quota();
    const char *memory = getenv("LITRYN_MEMORY");
    if (memory && !litryn_native_memory_size(memory, &limit))
    {
        fputs("LITRYN_MEMORY must be a size: bytes, or a whole number with K, M, G or T\n", stderr);
        return false;
    }
    w->q = (quota){.system = litryn_allocator_system(), .limit = limit};
    w->allocator = (litryn_allocator){&w->q, allocate, release};
    litryn_live_native_policy *native = &w->native;
    /* The language's default flow body, which a project profile records as `defaults.flowBody`.
     * These are only the fallback scalars of a publication with no story graph; a story composes
     * against its own frames and pages. */
    if (!litryn_native_default_body(&native->measure, &native->page_extent) ||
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
    /* The fast path's same-build control (litryn_live_native_policy.paragraph_edits_full). */
    const char *paragraph_edits = getenv("LITRYN_PARAGRAPH_EDITS");
    if (paragraph_edits && strcmp(paragraph_edits, "on") && strcmp(paragraph_edits, "full"))
    {
        fputs("LITRYN_PARAGRAPH_EDITS must be on or full\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    native->paragraph_edits_full = paragraph_edits && !strcmp(paragraph_edits, "full");
    const char *profile = getenv("LITRYN_OPTIMIZER_PROFILE");
    native->profile_optimizer = profile && !strcmp(profile, "1");
#ifdef __EMSCRIPTEN__
    w->serialization = serialization_enabled() != 0;
#else
    const char *serialization_option = getenv("LITRYN_SERIALIZATION_PROFILE");
    w->serialization = serialization_option && !strcmp(serialization_option, "1");
#endif
    /* What a publication leaves to the next is counted apart from the producer's bytes. They share
     * its memory, so the producer's live bytes count against their limit, never the other way
     * round. The output's pages are among them: without room for one the output is refused, as
     * without room at the producer; without room for what is only kept, less is reused. No fixed
     * bound (DEVELOPMENT "No artificial limits"). */
    w->retained = (quota){.system = litryn_allocator_system(), .limit = limit, .peer = &w->q};
    const litryn_allocator retained_allocator = {&w->retained, allocate, release};
    native->retention_allocator = retained_allocator;
    if (litryn_editor_section_transport_init(&w->transport, retained_allocator) != LITRYN_OK ||
        litryn_editor_source_transport_init(&w->sources, retained_allocator) != LITRYN_OK)
    {
        fputs("Native transport initialization refused\n", stderr);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    /* The verify control also proves every reference the transport sends. */
    w->transport.verify = native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    /* The inspection module moves carets and hit-tests from the packet; these indexes locate. */
    native->queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    w->math_font_path = argv[6] && argv[6][0] ? argv[6] : NULL;
    native->load_math_font = load_math_font;
    native->load_math_font_user = w;
    if (litryn_program_files_find(w->allocator, &w->program) != LITRYN_OK)
    {
        fputs("Native file places refused\n", stderr);
        litryn_editor_section_transport_destroy(&w->transport);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    /* The release's font catalogue, each family read when a document first names it: CATALOGUE, or
     * the program's own. */
    w->catalogue_path = argv[6] && argv[7] && argv[8] ? argv[8] : w->program.fonts;
    /* The font bundle, the release fallback's faces: BUNDLE, or the program's own. */
    w->bundle_path = argv[6] && argv[7] && argv[8] && argv[9] ? argv[9] : w->program.font_bundle;
    const size_t faces = litryn_font_catalogue_face_count();
    const size_t families = litryn_font_catalogue_family_count();
    if (litryn_allocate(w->allocator, faces * sizeof(litryn_font_resource),
                        _Alignof(litryn_font_resource), (void **)&native->catalogue) != LITRYN_OK ||
        litryn_allocate(w->allocator, families * sizeof(bool), _Alignof(bool),
                        (void **)&w->catalogue_unavailable) != LITRYN_OK)
    {
        fputs("Native font catalogue initialization refused\n", stderr);
        litryn_editor_section_transport_destroy(&w->transport);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    memset(native->catalogue, 0, faces * sizeof(litryn_font_resource));
    memset(w->catalogue_unavailable, 0, families * sizeof(bool));
    native->load_catalogue = load_catalogue;
    native->load_catalogue_user = w;
    /* The release's hyphenation packs, each read when a document first needs it: HYPHENATION, or
     * the program's own. */
    if (litryn_native_hyphenation_create(w->allocator,
                                         argv[6] && argv[7] ? argv[7] : w->program.hyphenation,
                                         &native->hyphenation) != LITRYN_OK)
    {
        fputs("Native hyphenation initialization refused\n", stderr);
        litryn_editor_section_transport_destroy(&w->transport);
        litryn_font_opentype_destroy(native->fonts);
        return false;
    }
    w->policy.native = native;
    w->policy.editable = true;
    w->policy.document.baseline.font_family = argv[1];
    w->policy.document.baseline.font_family_length = strlen(argv[1]);
    w->policy.document.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
    return true;
}

/* A request frame's length before the frame itself, as the stdio prefix states it. Only its
 * four-byte prefix bounds it (DEVELOPMENT "No artificial limits"). */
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

EM_JS(void, browser_languages, (const char *tags, size_t length),
      { globalThis.litrynLanguages = UTF8ToString(tags, length); })

/* The packs of the current document's declared languages (litryn_editor_session_languages) that
 * the engine has not yet asked for, each by the tag its lookup finds, left in
 * globalThis.litrynLanguages separated by spaces (a pack two languages find, twice):
 * apps/editor/browser/engine.mjs fetches them together before the page composes, which begins
 * with the graph that names them. */
EMSCRIPTEN_KEEPALIVE int litryn_worker_languages(void);

EMSCRIPTEN_KEEPALIVE int litryn_worker_languages(void)
{
    if (!browser_ready || !browser_worker.session)
    {
        return 0;
    }
    litryn_vector tags, wanted;
    litryn_vector_init(&tags, browser_worker.allocator, 1, 1);
    litryn_vector_init(&wanted, browser_worker.allocator, 1, 1);
    litryn_result r = litryn_editor_session_languages(browser_worker.session, &tags);
    for (size_t at = 0; r == LITRYN_OK && at < tags.length;)
    {
        const char *tag = (const char *)tags.data + at;
        const size_t length = strlen(tag);
        at += length + 1;
        const char *pack = litryn_native_hyphenation_wanted(
            browser_worker.policy.native->hyphenation, tag, length);
        if (pack)
        {
            r = wanted.length ? litryn_vector_append(&wanted, " ", 1) : LITRYN_OK;
            r = r == LITRYN_OK ? litryn_vector_append(&wanted, pack, strlen(pack)) : r;
        }
    }
    if (r == LITRYN_OK)
    {
        browser_languages(wanted.length ? wanted.data : "", wanted.length);
    }
    litryn_vector_destroy(&wanted);
    litryn_vector_destroy(&tags);
    return r == LITRYN_OK ? 1 : 0;
}

/* The page is online again, or an opened project supplied a release face (apps/editor/browser/
 * engine.mjs): each hyphenation pack, catalogue family and the maths face that could not be had is
 * asked for again by the next composition needing it. 1 when one was, so that the page
 * republishes. */
EMSCRIPTEN_KEEPALIVE int litryn_worker_online(void);

EMSCRIPTEN_KEEPALIVE int litryn_worker_online(void)
{
    if (!browser_ready)
    {
        return 0;
    }
    /* Families that could not be fetched are asked for again, as packs are. */
    bool again = litryn_native_hyphenation_retry(browser_worker.policy.native->hyphenation);
    for (size_t f = 0; f < litryn_font_catalogue_family_count(); ++f)
    {
        again = again || browser_worker.catalogue_unavailable[f];
        browser_worker.catalogue_unavailable[f] = false;
    }
    again = again || browser_worker.math_font_unavailable;
    browser_worker.math_font_unavailable = false;
    return again ? 1 : 0;
}
#endif

int main(int argc, char **argv)
{
    /* Frames are bytes, and paths UTF-8, on every system. */
    litryn_platform_binary_streams();
    argv = litryn_platform_arguments(argc, argv);
    if (!argv)
    {
        fputs("litryn_editor_worker: cannot read the arguments\n", stderr);
        return 2;
    }
    /* Positional arguments only; evaluation trust is each document's (a session's `trust`). */
    bool usage = argc < 6 || argc > 10;
    for (int i = 1; i < argc && !usage; ++i)
    {
        usage = argv[i][0] == '-';
    }
    if (usage)
    {
        fputs("Usage: litryn_editor_worker FAMILY REGULAR BOLD ITALIC BOLD_ITALIC [MATHS "
              "[HYPHENATION [CATALOGUE [BUNDLE]]]]\n",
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
     * a request is waiting is exactly what the platform says.
     */
    mallopt(M_MMAP_MAX, 0);
    mallopt(M_TRIM_THRESHOLD, INT_MAX);
    setvbuf(stdin, NULL, _IONBF, 0);
#endif
    for (;;)
    {
#ifdef WORKER_HEAP_REUSE
        if (litryn_platform_input_waiting(10000) == 0)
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
