#include "typesetting.h"
#include "litryn/vector.h"
#include "typesetting_analysis.h"
#include "typesetting_digits.h"
#include "typesetting_marks.h"
#include "typesetting_rows.h"
#include "typesetting_run_text.h"
#include "typesetting_shape.h"
#include "typesetting_window.h"
#include "utf8.h"

#include <stdint.h>
#include <string.h>
#include <utf8proc.h>

struct string_list;
struct run_lists;

struct litryn_typesetting_result
{
    litryn_allocator allocator;
    const litryn_text_itemization *itemization;
    /* While shaping, the records shaped and not yet divided among rows (place_rows), and the
     * paragraphs made of them (litryn_shape_part). */
    litryn_vector parts, runs, scalars, graphemes, glyphs, clusters;
    litryn_blocks rows; /* Then what its view reads (litryn_shape_row), shared between results. */
    /* Where its views' reads last stood: what they read does not depend on it. */
    litryn_typesetting_near near;
    /* With request->retain, each paragraph's exact shaping inputs (litryn_shape_mark). */
    litryn_blocks marks;
    /* When made from `previous`, the runs of paragraphs made again, those told of and of these
     * those whose records may be others (litryn_typesetting_report.changes, texts, records). */
    litryn_vector changes, texts, records;
    /* With request->retain, the identity of the typography store its signatures were made against,
     * held (litryn_typography_store_identity): a later shaping against a store with this identity,
     * that store, keeps a paragraph whose chunk, place and contexts are the same without signing it
     * again (same_identity). */
    const litryn_typography_identity *store;
    /* With request->retain, its request's environment, which `previous` must equal. */
    litryn_vector environment;
    /* With request->retain, the strings of the typography store its runs' keys name by offset
     * (litryn_typography_store_strings), held: the first `string_count` of the list, in its first
     * `string_bytes` bytes. A later shaping keeps its runs' keys as they are where its own store
     * holds these, and reads them again otherwise (join). */
    struct string_list *strings;
    size_t string_count, string_bytes;
    struct run_lists *lists; /* What its runs name, held. */
    litryn_typesetting_direction direction;
    litryn_u64 generation;
    litryn_u64 epoch;
    litryn_edit_lineage lineage;
    bool retained;
    /* What its paragraphs' results were last filled under: of the shaping it was made of, until
     * they are filled again. */
    litryn_paragraph_filled filled[LITRYN_PARAGRAPH_SLOTS];
};

/* The strings of one store's records in order (litryn_typography_store_strings). It only grows,
 * as they do, so results made against stores sharing those records hold it together, each
 * knowing how much of it was told when it was made. */
typedef struct string_list
{
    litryn_allocator allocator;
    size_t references, count;
    litryn_vector bytes;
} string_list;

/* A digit read where the text is shown before the glyphs that show it are known (name_digits). */
#define UNNAMED UINT16_MAX

/* What the runs of results name, held by those results together: the tab stop lists of their tabs
 * (litryn_typesetting_run.tab_stops), their faces (litryn_shape_row.faces) and the glyphs of the
 * numbers' digits (litryn_typesetting_scalar.digits). They only grow, so a kept record's handle and
 * a kept row's bits stay good in the result that keeps them. */
typedef struct run_lists
{
    litryn_allocator allocator;
    size_t references;
    litryn_tab_table table;
    litryn_vector faces;  /* litryn_u64 */
    litryn_vector digits; /* litryn_typesetting_digit_glyphs, each once, */
    litryn_vector pairs;  /* and their litryn_typesetting_digit_pair. */
} run_lists;

typedef litryn_shape_probe probe;

/* The start and the end of a paragraph shaped again. */
enum
{
    HEAD,
    TAIL,
    ENDS
};

/* The paragraphs of the earlier shaping a changed one may have an end of (shape_range). */
enum
{
    CANDIDATES = 3
};

/* What it keeps there of an earlier shaping's paragraph: `bytes` of its text, which now stand
 * `moved` bytes and `items` items further on (modulo the width); and their records up to `edge`,
 * at least `reach` bytes into them, none where it is not `open`. A drop cap, that paragraph's
 * first `cap` bytes, is kept whole or not at all. */
typedef struct paragraph_end
{
    litryn_typesetting_paragraph was;
    size_t bytes, moved, items, reach, cap;
    litryn_shape_edge edge;
    bool open;
} paragraph_end;

/* The result's paragraphs in order, those made and those kept of an earlier shaping: matching pairs
 * name runs of paragraphs with one shift of items, and the paragraphs made fresh have none. `from`
 * indexes the old or the freshly shaped paragraphs, `at` the result's. */
typedef struct row_stretch
{
    size_t from, at, count, item;
    bool made;
} row_stretch;

/* The result's rows being laid (place_rows): up to which of the segments, and how many of that
 * one's paragraphs; the shaping the kept ones are of; and where its runs' keys are others, the
 * block they read them from and how many have. */
typedef struct row_places
{
    const row_stretch *segments;
    size_t count, at, done;
    litryn_typesetting_view old;
    litryn_shape_run_block *keys;
    size_t key;
} row_places;

/* The records shaped are divided among rows once there are this many scalars of them, so that
 * they never hold the whole text's. */
enum
{
    SHAPED_AT_ONCE = 16384
};

typedef struct builder
{
    const litryn_typesetting_request *request;
    litryn_text_itemization_view input;
    litryn_text_cursor item_at;
    litryn_text_cursor key_item_at; /* key_at's own: it runs between the other walks. */
    litryn_text_cursor place_at;    /* The signatures'. */
    litryn_text_cursor text_at;     /* text_of's. */
    litryn_typesetting_result *result;
    /* Where its tabs' lists go: the result's, or the one its paragraphs join (join). */
    litryn_tab_table *tab_lists;
    litryn_typesetting_report report;
    /* The paragraph being shaped: the window of it analysed, from its character number `analysed`
     * on, and how far on in the earlier shaping the characters before and after it are numbered,
     * modular (take_analysis); what it keeps at its ends. Where the edge of one did not hold
     * (`failed`: 1 << HEAD, 1 << TAIL), it is shaped again with an edge further in. */
    litryn_shape_analysis analysis;
    size_t analysed, beside[ENDS];
    paragraph_end ends[ENDS];
    litryn_vector items[2]; /* litryn_shape_item: of two texts compared (find_end). */
    litryn_shape_output output;
    /* Whether key_at reads the paragraph's items' first-line twins (LANGUAGE §4); and in a
     * first-line probe, whether the style can give a letter another face than its plain text has,
     * whether none so far has one (litryn_typesetting_paragraph.first_line_face_kept), and whether
     * all of its first segment is styled. */
    bool twin, face_asked, face_kept, whole;
    bool same_strings;
    bool has_cap;
    bool choosing; /* `previous` is the probes', this very request's. */
    /* The shaping this one is made from, and its view where the stores share their records, so
     * that its paragraphs' text can be compared and its runs' keys stand. */
    const litryn_typesetting_result *previous;
    const litryn_typesetting_view *prior;
    /* The paragraph's drop cap being shaped: the face and size its letters' own text has. */
    litryn_typesetting_face cap_text_face;
    litryn_quantity_length cap_text_size;
    /* The paragraph being shaped: where its first line's styled text ends, its start for none. */
    size_t first_line_end;
    /* The first lines the caller chose (litryn_typesetting_choose), from the next one on. */
    const litryn_typesetting_first_line *chosen;
    size_t chosen_count;
    /* The last prose script decided (script_glyphs): its owner, text and face, and the feature its
     * glyphs take, FEATURE_COUNT when synthesized. */
    size_t script_context;
    size_t script_start, script_end;
    litryn_typesetting_face script_face;
    unsigned script_feature;
    unsigned failed; /* Of `ends`, those whose edge did not hold. */

    /* The last small-capital decisions (small_capital): face, query, scalar and its answer, a
     * cache of a pure function of the three, so it never changes what is decided. */
    struct
    {
        litryn_u64 face;
        litryn_u32 scalar;
        unsigned query, feature;
    } small[16];

    /* The texts last asked for the glyphs of the ten digits (digits_of), and the answers. */
    struct
    {
        litryn_typesetting_key key;
        litryn_typesetting_face face;
        litryn_typesetting_script script;
        litryn_marker_text marker; /* Empty for other text. */
        litryn_u16 digits;
    } digits[8];

    size_t digits_asked;
    litryn_shape_output ten;
    bool numbered; /* The paragraph being shaped has digits read where they are shown, */
    bool marker;   /* and is a list's marker. */

    /* The inline maths object being shaped, laid out once for all its pieces' runs. */
    litryn_math_layout math;
    const litryn_text_object *math_object; /* NULL for none. */
    litryn_u64 math_told;                  /* What is told of it (LITRYN_TYPESETTING_FACE_TOLD). */
    /* The last face asked for its maths face, which it may have none of. */
    litryn_math_face math_face;
    litryn_u64 math_face_of;
    bool math_face_found;

    /* A run's text and the margin notes it joins, as its shaper reads them, and what of the run is
     * still to be set, its parts in reverse (finish_joined). */
    litryn_shape_joined joined;
    litryn_vector parts;
    litryn_vector held; /* A run's text that lies in more than one chunk (with_text). */
    /* What sign_one signed of each values record it met (put_values), by its address. */
    struct context_memo *memo;
    /* With request->retain, the marks made for the paragraphs shaped (litryn_shape_mark *, each the
     * builder's), in order: paragraph i's is the (i - signed_from)th while it is shaped. And
     * what one paragraph is signed into: its pieces (litryn_shape_link, each the builder's too),
     * and a piece's or its own bytes, a piece's suppliers' styles, their scopes (supplier_scopes)
     * and its objects' spans. */
    litryn_vector marks, pieces, signing, styles, scopes, objects;
    size_t signed_from;
    /* Whether `previous` was signed against a store sharing this one's records, which then holds
     * its strings at their offsets (litryn_typography_identity_shares). */
    bool shares;
    bool sparse; /* Keep marks outside the changes even across record pools. */
    row_places places;
} builder;

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->failed || b->report.outcome != LITRYN_TYPESETTING_SHAPED) \
        { \
            return status_; \
        } \
    } while (0)

/* For helpers without a builder. */
#define TRY_PLAIN(expression) \
    do \
    { \
        litryn_result plain_ = (expression); \
        if (plain_ != LITRYN_OK) \
        { \
            return plain_; \
        } \
    } while (0)

/* Where the text kept at an end of the paragraph being shaped stands from or up to now. */
static size_t edge_of(const builder *b, size_t end)
{
    return b->ends[end].edge.cut.byte + b->ends[end].moved;
}

static litryn_result refuse(builder *b, litryn_typesetting_outcome outcome, size_t start,
                            size_t length)
{
    b->report.outcome = outcome;
    b->report.logical_start = start;
    b->report.logical_length = length;
    return LITRYN_OK;
}

static bool script_equal(litryn_typesetting_script a, litryn_typesetting_script c)
{
    return memcmp(a.tag, c.tag, 4) == 0;
}

static litryn_result nested_script(builder *b, size_t at, litryn_typesetting_key *key);
static litryn_typesetting_view view_of(const litryn_typesetting_result *r);
static litryn_result place_rows(builder *b);

static litryn_result key_at(builder *b, size_t item, litryn_typesetting_key *out)
{
    size_t at = litryn_text_item_at(&b->input, &b->key_item_at, item).context;
    const litryn_typography_context *context = litryn_text_context_at(&b->input, at);
    if (context && b->twin && context->first_line.held)
    {
        at = litryn_typography_twin(b->input.contexts, context, at) - 1;
        context = litryn_text_context_at(&b->input, at);
    }
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_typesetting_key_of(context->values);
    return context->script_depth > 1 ? nested_script(b, at, out) : LITRYN_OK;
}

static litryn_result key_text(builder *b, litryn_typesetting_key key, const char **family,
                              const char **language)
{
    TRY(litryn_typography_get_text(b->input.typography, key.family, family));
    return litryn_typography_get_text(b->input.typography, key.language, language);
}

/* The bytes [at, at + length) of the text, of one grapheme, one item or one script. */
static const unsigned char *text_of(builder *b, size_t at, size_t length)
{
    return litryn_text_bytes_at(&b->input, &b->text_at, at, length);
}

/* The request with its run's text, and what stands at hand around that. */
static litryn_result with_text(builder *b, litryn_typesetting_shape_request *q)
{
    size_t to = q->context_start + q->context_length;
    const litryn_result s = litryn_text_sequence_around(
        b->input.chunks, &b->text_at, q->logical_start, q->logical_start + q->logical_length,
        &q->context_start, &to, &b->held, &q->utf8);
    q->context_length = to - q->context_start;
    return s;
}

/* A paragraph's text [start, end), which starts a grapheme in item `item`, as scalars and
 * graphemes, counted by `text`. What shows a digit read where the text is shown is not known before
 * its run is shaped (name_digits). */
static litryn_result decode(builder *b, const litryn_text_paragraph *input, size_t start,
                            size_t end, size_t item, litryn_typesetting_paragraph *text)
{
    litryn_typesetting_result *r = b->result;
    litryn_utf8_decoder decoder = {.valid = true};
    utf8proc_int32_t state = 0;
    utf8proc_int32_t previous = 0;
    bool after_object = false;
    const size_t items_end = input->first_item + input->item_count;
    /* The item scalars are in, read once each as the scan passes it. */
    litryn_text_item current = {0};
    if (item < items_end)
    {
        current = litryn_text_item_at(&b->input, &b->item_at, item);
    }
    const size_t first = start;
    /* The bytes from `piece` to `past`, of one chunk, and the numbers' digits among them, which the
     * chunk holds in its own bytes. */
    const unsigned char *bytes = NULL;
    const litryn_text_chunk *chunk = NULL;
    size_t piece = first;
    size_t past = first;
    size_t chunk_start = 0;
    size_t next = 0;
    b->numbered = false;
    b->marker = input->record->list_marker;
    text->first_scalar = r->scalars.length;
    text->first_grapheme = r->graphemes.length;
    size_t grapheme = r->graphemes.length;
    for (size_t offset = start; offset < end; ++offset)
    {
        if (offset == past)
        {
            size_t held;
            bytes = litryn_text_sequence_piece(b->input.chunks, &b->text_at, offset, end - offset,
                                               &held);
            if (!held)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            piece = offset;
            past = offset + held;
            chunk = b->text_at.at.chunk;
            chunk_start = b->text_at.at.logical;
            next = litryn_text_chunk_digits(chunk, offset - chunk_start);
            b->numbered |= chunk->digits_count != 0;
        }
        if (!litryn_utf8_decode_byte(&decoder, bytes[offset - piece]))
        {
            if (!decoder.valid)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        while (item < items_end && current.logical_start + current.logical_length <= start)
        {
            if (++item < items_end)
            {
                current = litryn_text_item_at(&b->input, &b->item_at, item);
            }
        }
        if (item == items_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_u32 value = litryn_utf8_decoded_scalar(&decoder);
        /* An object is a grapheme of its own: it has no glyph a mark after it could stand on. */
        const litryn_text_item_kind kind = litryn_text_item_kind_at(current.kind, value);
        const bool object = kind == LITRYN_TEXT_ITEM_OBJECT;
        const bool breaks = start == first || utf8proc_grapheme_break_stateful(
                                                  previous, (utf8proc_int32_t)value, &state);
        const bool boundary = breaks || object || after_object;
        after_object = object;
        const size_t at = start - chunk_start;
        next += next < chunk->digits_count &&
                chunk->digits[next].start + chunk->digits[next].length <= at;
        const bool digit = next < chunk->digits_count && chunk->digits[next].start <= at;
        previous = (utf8proc_int32_t)value;
        if (boundary)
        {
            grapheme = r->graphemes.length;
            const litryn_typesetting_grapheme record = {
                .logical_start = (litryn_u32)start,
                .first_scalar = (litryn_u32)r->scalars.length,
                .hard_break = current.kind == LITRYN_TEXT_ITEM_HARD_BREAK};
            TRY(litryn_vector_push(&r->graphemes, &record, sizeof(record)));
        }
        litryn_typesetting_grapheme *g =
            &((litryn_typesetting_grapheme *)r->graphemes.data)[grapheme];
        ++g->scalar_count;
        /* Each below the story's byte count, checked against 32 bits at the start. */
        g->logical_length = (litryn_u32)(offset + 1 - g->logical_start);
        const litryn_typesetting_scalar scalar = {.value = value,
                                                  .logical_start = (litryn_u32)start,
                                                  .logical_length =
                                                      (litryn_u32)(offset + 1 - start),
                                                  .item = (litryn_u32)item,
                                                  .grapheme = (litryn_u32)grapheme,
                                                  .kind = kind,
                                                  .digits = digit ? UNNAMED : 0};
        TRY(litryn_vector_push(&r->scalars, &scalar, sizeof(scalar)));
        start = offset + 1;
    }
    if (decoder.have != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    text->scalar_count = r->scalars.length - text->first_scalar;
    text->grapheme_count = r->graphemes.length - text->first_grapheme;
    b->report.work.logical_bytes += end - first;
    b->report.work.scalars += text->scalar_count;
    b->report.work.graphemes += text->grapheme_count;
    if (text->scalar_count > b->report.work.peak_paragraph_scalars)
    {
        b->report.work.peak_paragraph_scalars = text->scalar_count;
    }
    return LITRYN_OK;
}

/* A window of a paragraph's text: from its start, or a letter before what changed that settles what
 * stands before the letter and what after it, to its end or such a letter after the change. Its
 * bytes in the paragraph, and those letters in the earlier shaping, SIZE_MAX for none: they stand
 * in the same bracket pairs, so many. */
typedef struct text_window
{
    size_t byte[ENDS], letter[ENDS], open;
} text_window;

/* Whether what a paragraph keeps at its two ends was one paragraph's. */
static bool ends_one(const builder *b)
{
    return b->ends[HEAD].bytes && b->ends[TAIL].bytes &&
           b->ends[HEAD].was.input_paragraph == b->ends[TAIL].was.input_paragraph;
}

static text_window changed_window(const builder *b, const litryn_text_paragraph *input)
{
    const bool one = ends_one(b);
    text_window w = {.byte = {0, input->logical_length},
                     .letter = {SIZE_MAX, SIZE_MAX},
                     .open = one ? SIZE_MAX : 0};
    size_t edge[ENDS]; /* What changed lies between these bytes of the earlier shaping. */
    for (size_t k = 0; k < ENDS; ++k)
    {
        const paragraph_end *end = &b->ends[k];
        edge[k] = end->was.logical_start +
                  (k == HEAD ? end->bytes : end->was.logical_length - end->bytes);
    }
    /* Where one letter stands in fewer pairs than the other does, there is another further on. */
    size_t agreed = 0;
    for (size_t k = HEAD; agreed < ENDS; k = k == HEAD ? TAIL : HEAD)
    {
        const size_t open = w.open;
        if (b->ends[k].bytes)
        {
            w.letter[k] = litryn_shape_rows_settled(&b->previous->rows, b->ends[k].was.base_level,
                                                    edge[one ? HEAD : k], edge[one ? TAIL : k],
                                                    k == HEAD, &w.open);
        }
        agreed = w.open < open ? 1 : agreed + 1;
    }
    if (w.letter[HEAD] != SIZE_MAX && b->ends[HEAD].was.base_level != b->ends[TAIL].was.base_level)
    {
        w.letter[TAIL] = SIZE_MAX; /* Its text goes on with one in the other direction now. */
    }
    for (size_t k = 0; k < ENDS; ++k)
    {
        if (w.letter[k] != SIZE_MAX)
        {
            const litryn_typesetting_paragraph *was = &b->ends[k].was;
            const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(b->prior, w.letter[k]);
            const size_t before = s.logical_start - was->logical_start;
            w.byte[k] = k == HEAD ? before
                                  : input->logical_length -
                                        (was->logical_length - before - s.logical_length);
        }
    }
    return w;
}

/* The window's text read, and analysed as if it were a paragraph's. */
static litryn_result analyze_window(builder *b, const litryn_text_paragraph *input,
                                    const text_window *w, litryn_typesetting_direction policy)
{
    litryn_shape_analysis *a = &b->analysis;
    const size_t at = w->byte[HEAD];
    const size_t length = w->byte[TAIL] - at;
    unsigned char letters = 0;
    litryn_vector_clear(&a->codepoints);
    size_t held;
    for (size_t read = 0; read < length; read += held)
    {
        const unsigned char *bytes = litryn_text_sequence_piece(
            b->input.chunks, &b->text_at, input->logical_start + at + read, length - read, &held);
        if (!held)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY_PLAIN(litryn_shape_read(a, bytes, held));
    }
    TRY_PLAIN(litryn_shape_pair(a));
    b->report.work.analysed += a->codepoints.length;
    return policy != LITRYN_TYPESETTING_RTL &&
                   litryn_shape_plain(a->codepoints.data, a->codepoints.length, &letters)
               ? litryn_shape_analyze_plain(a, letters)
               : litryn_shape_analyze(a, policy);
}

/* Whether the window's text stands in its paragraph as analysed, and the text beside it as it did:
 * in one direction, and with nothing loose on one side of a letter that something on its other side
 * could join. Nothing is loose in it, or between brackets that close, where pairs stand around it.
 */
static bool window_stands(const builder *b, const text_window *w)
{
    const litryn_shape_loose *in = &b->analysis.loose;
    litryn_shape_loose beside[ENDS] = {{0}, {0}};
    for (size_t k = 0; k < ENDS; ++k)
    {
        const litryn_typesetting_paragraph *was = &b->ends[k].was;
        if (w->letter[k] == SIZE_MAX)
        {
            continue;
        }
        if (was->base_level != b->analysis.base_level)
        {
            return false;
        }
        beside[k] = litryn_shape_rows_loose(&b->previous->rows, was->input_paragraph);
    }
    const litryn_shape_loose *before = &beside[HEAD];
    const litryn_shape_loose *after = &beside[TAIL];
    const bool one = ends_one(b);
    return !in->far && !before->far && !after->far && !(before->opens && in->closes) &&
           !(in->opens && after->closes) && (one || !(before->opens && after->closes)) &&
           !(w->open && (in->opens || in->closes || before->closes)) &&
           before->open + in->open + (one ? 0 : after->open) + LITRYN_SHAPE_NESTED <=
               LITRYN_SHAPE_OPEN_MOST;
}

/* What of a paragraph's end has the levels, scripts and bracket pairs it had: what lies past the
 * window, and of the window what goes on so. */
static void keep_analysed(builder *b, const litryn_text_paragraph *input, const text_window *w,
                          size_t which)
{
    paragraph_end *end = &b->ends[which];
    const litryn_shape_analysis *a = &b->analysis;
    const size_t bytes = end->bytes;
    size_t i =
        which == HEAD ? end->was.first_scalar : end->was.first_scalar + end->was.scalar_count - 1;
    i = w->letter[which] == SIZE_MAX ? i : w->letter[which];
    size_t at = which == HEAD ? 0 : a->codepoints.length - 1;
    end->bytes = which == HEAD ? w->byte[HEAD] : input->logical_length - w->byte[TAIL];
    litryn_typesetting_reader r = litryn_typesetting_read(b->prior, LITRYN_TYPESETTING_SCALARS);
    while (end->bytes < bytes)
    {
        const litryn_typesetting_scalar s =
            litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&r, i), i);
        if (s.level != ((const unsigned char *)a->levels.data)[at] ||
            s.paired != ((const bool *)a->paired.data)[at] ||
            !script_equal(s.script, ((const litryn_typesetting_script *)a->scripts.data)[at]))
        {
            return;
        }
        end->bytes += s.logical_length;
        i = which == HEAD ? i + 1 : i - 1;
        at = which == HEAD ? at + 1 : at - 1;
    }
}

/* The levels, scripts and bracket pairs of a paragraph's text (take_analysis), its ends left with
 * what has those it had. */
static litryn_result analyze(builder *b, const litryn_text_paragraph *input,
                             litryn_typesetting_paragraph *paragraph)
{
    text_window w = changed_window(b, input);
    const litryn_typesetting_paragraph *was = &b->ends[HEAD].was;
    TRY_PLAIN(analyze_window(b, input, &w,
                             w.letter[HEAD] == SIZE_MAX ? paragraph->policy
                             : was->base_level          ? LITRYN_TYPESETTING_RTL
                                                        : LITRYN_TYPESETTING_LTR));
    if ((w.letter[HEAD] != SIZE_MAX || w.letter[TAIL] != SIZE_MAX) && !window_stands(b, &w))
    {
        w = (text_window){.byte = {0, input->logical_length}, .letter = {SIZE_MAX, SIZE_MAX}};
        TRY_PLAIN(analyze_window(b, input, &w, paragraph->policy));
    }
    paragraph->base_level = b->analysis.base_level;
    b->analysed = w.letter[HEAD] == SIZE_MAX ? 0 : w.letter[HEAD] - was->first_scalar;
    b->beside[HEAD] = was->first_scalar;
    b->beside[TAIL] = w.letter[TAIL] + 1 - (b->analysed + b->analysis.codepoints.length);
    for (size_t k = 0; k < ENDS; ++k)
    {
        if (b->ends[k].bytes)
        {
            keep_analysed(b, input, &w, k);
        }
    }
    return LITRYN_OK;
}

/* A formula with breaks reads from the left in any text: the pieces it is set in, each an object
 * that takes the direction of the text around it, stand a level above a right-to-left one. */
static void level_formula(const builder *b, litryn_typesetting_scalar *s)
{
    if ((s->level & 1u) && s->kind == LITRYN_TEXT_ITEM_OBJECT)
    {
        const litryn_text_object *o =
            litryn_text_sequence_object_holding(b->input.chunks, s->logical_start, NULL);
        s->level = (unsigned char)(s->level + (o && o->math_breaks ? 1 : 0));
    }
}

/* The paragraph's characters from number `first` on take what they were analysed to be, and those
 * before and after the window what the earlier shaping has for them. */
static litryn_result take_analysis(const builder *b, size_t first, litryn_typesetting_scalar *out,
                                   size_t count)
{
    const litryn_shape_analysis *a = &b->analysis;
    const size_t analysed = a->codepoints.length;
    litryn_typesetting_reader r = litryn_typesetting_read(b->prior, LITRYN_TYPESETTING_SCALARS);
    for (size_t i = 0; i < count; ++i)
    {
        const size_t number = first + i;
        const size_t at = number - b->analysed;
        if (at < analysed)
        {
            out[i].level = ((const unsigned char *)a->levels.data)[at];
            out[i].script = ((const litryn_typesetting_script *)a->scripts.data)[at];
            out[i].paired = ((const bool *)a->paired.data)[at];
            level_formula(b, &out[i]);
            continue;
        }
        const size_t was = number + b->beside[number < b->analysed ? HEAD : TAIL];
        if (!b->prior || was >= b->prior->scalar_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_typesetting_scalar s =
            litryn_typesetting_scalar_in(litryn_typesetting_reader_piece(&r, was), was);
        out[i].level = s.level;
        out[i].script = s.script;
        out[i].paired = s.paired;
    }
    return LITRYN_OK;
}

/* One operation-local pending run retains a resolver token only until shaping.
 * Later result records contain only face value IDs and copied design-unit data. */
typedef struct pending_run
{
    bool active;
    litryn_typesetting_shape_request request;
    size_t first_scalar, scalar_count;
    size_t context;     /* The typography context its key was read from. */
    bool first_line;    /* Read from its twin (builder.twin). */
    bool tab;           /* A tab, always a run of its own (LANGUAGE §4). */
    bool object;        /* An inline object, always a run of its own (LANGUAGE §5). */
    unsigned char cap;  /* A drop cap's letters, never with others: the lines it drops. */
    bool small;         /* Synthesized small capitals (small_capital), never with others. */
    size_t notes;       /* The margin notes its text joins (note_joins), shaped with it. */
    bool joined, apart; /* As its record has them (finish_joined). */
    /* It goes on with the run the kept start ends in, whose record stands; and its text past the
     * edge the kept end starts at only shows how the two join there. */
    bool on, probe;
} pending_run;

/* left op right, exactly, or LITRYN_ERROR_LIMIT. */
static litryn_result exact(litryn_quantity left, litryn_quantity right,
                           litryn_authored_operator operation, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    litryn_quantity value;
    TRY_PLAIN(litryn_quantity_binary(left, right, operation, &outcome, &value));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = value;
    return LITRYN_OK;
}

/* A script in a script (LANGUAGE §12), synthesized from the one holding it: each level 7/12 of
 * the size of the text outside it, its baseline raised 1/3 or lowered 1/6 of that size from that
 * text's. `key` holds its text's size; it takes the innermost level's size and its shift, as a
 * coefficient of that size: the sum over the levels of each one's step times (12/7)^k, k counting
 * from 1 at the innermost. One level is synthesized_script's. The levels inside the
 * SCRIPT_LEVELSth, where 10pt is less than a millionth of an inch, stand as that one. */
static litryn_result nested_script(builder *b, size_t at, litryn_typesetting_key *key)
{
    enum
    {
        SCRIPT_LEVELS = 24
    };

    const litryn_typography_result *typography = b->input.typography;
    litryn_quantity_outcome outcome;
    litryn_quantity scale;
    litryn_quantity grow;
    litryn_quantity up;
    litryn_quantity down;
    litryn_quantity shift;
    litryn_quantity multiplier;
    TRY_PLAIN(litryn_quantity_scalar(7, 12, false, &outcome, &scale));
    TRY_PLAIN(litryn_quantity_scalar(12, 7, false, &outcome, &grow));
    TRY_PLAIN(litryn_quantity_scalar(1, 3, false, &outcome, &up));
    TRY_PLAIN(litryn_quantity_scalar(1, 6, true, &outcome, &down));
    TRY_PLAIN(litryn_quantity_scalar(0, 1, false, &outcome, &shift));
    multiplier = grow;
    bool outer = false; /* A level outside the innermost: (12/7)^k, k > 1. */
    litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size};
    const litryn_typography_context *c = litryn_typography_context_at(typography, at);
    size_t skip = c && c->script_depth > SCRIPT_LEVELS ? c->script_depth - SCRIPT_LEVELS : 0;
    while (c && c->script_depth)
    {
        const size_t above =
            litryn_typography_parent(litryn_typography_store_of(typography), c, at);
        const litryn_typography_context *parent =
            above < at ? litryn_typography_context_at(typography, above) : NULL;
        if ((!parent || c->script_depth > parent->script_depth) && skip)
        {
            --skip;
        }
        else if (!parent || c->script_depth > parent->script_depth)
        {
            litryn_quantity step;
            if (outer)
            {
                TRY_PLAIN(exact(multiplier, grow, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &multiplier));
            }
            outer = true;
            TRY_PLAIN(
                exact(c->values->position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT ? up : down,
                      multiplier, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &step));
            TRY_PLAIN(exact(shift, step, LITRYN_AUTHORED_OPERATOR_ADD, &shift));
            TRY_PLAIN(exact(size, scale, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
            size = litryn_quantity_shorten(size);
            shift = litryn_quantity_shorten(shift);
            multiplier = litryn_quantity_shorten(multiplier);
        }
        if (!parent)
        {
            break;
        }
        at = above;
        c = parent;
    }
    if (size.kind != LITRYN_QUANTITY_LENGTH || shift.kind != LITRYN_QUANTITY_SCALAR ||
        !shift.as.scalar.numerator)
    {
        return LITRYN_ERROR_LIMIT;
    }
    key->size = size.as.length;
    key->shift = shift.as.scalar;
    return LITRYN_OK;
}

/* A face's metrics, or none (zero) without the callback. */
static litryn_result face_metrics(builder *b, litryn_typesetting_face face,
                                  litryn_typesetting_face_metrics *out)
{
    *out = (litryn_typesetting_face_metrics){0};
    if (b->request->face_metrics)
    {
        TRY(b->request->face_metrics(b->request->face_metrics_user, face, out));
    }
    if (out->units_per_em && (out->cap_height < 0 || out->ascent < 0 || out->descent < 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* `size` times `design` / units per em: a metric of a face at a size. */
static litryn_result scaled(litryn_quantity_length size, int64_t design, litryn_u32 units,
                            litryn_quantity *out)
{
    litryn_quantity ratio;
    litryn_quantity_outcome outcome;
    TRY_PLAIN(litryn_quantity_scalar((litryn_u64)design, units, false, &outcome, &ratio));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return exact((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
                 LITRYN_AUTHORED_OPERATOR_MULTIPLY, out);
}

/* The larger of two lengths. */
static litryn_result larger(litryn_quantity a, litryn_quantity c, litryn_quantity *out)
{
    litryn_quantity_order order;
    TRY_PLAIN(litryn_quantity_compare(a, c, &order));
    if (order.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = order.order >= 0 ? a : c;
    return LITRYN_OK;
}

/* A drop cap's size (LANGUAGE §4), exactly: its cap height, in its own face, runs from its
 * text's cap height on the first line to the baseline `lines` - 1 pitches below, a pitch being the
 * height of a line of its text: its text's leading, or its text's font where that reaches further.
 * A face without a cap height is taken as 0.7 em. */
static litryn_result cap_size(builder *b, unsigned lines, litryn_typesetting_face face,
                              litryn_quantity_length *out)
{
    litryn_typesetting_strut strut = {0};
    TRY(b->request->strut(b->request->strut_user, b->report.paragraph, &b->cap_text_size, &strut));
    litryn_typesetting_face_metrics text;
    litryn_typesetting_face_metrics cap;
    TRY(face_metrics(b, b->cap_text_face, &text));
    TRY(face_metrics(b, face, &cap));
    const litryn_quantity zero = {.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = {{0, 1, false}, {0, 1, false}}};
    litryn_quantity above = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = strut.above};
    litryn_quantity below = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = strut.below};
    litryn_quantity reach;
    litryn_quantity pitch;
    litryn_quantity step;
    litryn_quantity count;
    litryn_quantity size;
    litryn_quantity metric = zero;
    if (text.units_per_em)
    {
        TRY_PLAIN(scaled(b->cap_text_size, text.ascent, text.units_per_em, &metric));
        TRY_PLAIN(larger(above, metric, &above));
        TRY_PLAIN(scaled(b->cap_text_size, text.descent, text.units_per_em, &metric));
        TRY_PLAIN(larger(below, metric, &below));
    }
    TRY_PLAIN(exact(above, below, LITRYN_AUTHORED_OPERATOR_ADD, &pitch));
    const bool own = text.units_per_em && text.cap_height;
    TRY_PLAIN(
        scaled(b->cap_text_size, own ? text.cap_height : 7, own ? text.units_per_em : 10, &reach));
    litryn_quantity_outcome outcome;
    TRY_PLAIN(litryn_quantity_scalar(lines - 1, 1, false, &outcome, &count));
    TRY_PLAIN(exact(pitch, count, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &step));
    TRY_PLAIN(exact(reach, step, LITRYN_AUTHORED_OPERATOR_ADD, &reach));
    /* Its size is that reach over its own face's cap height in ems. */
    const bool capped = cap.units_per_em && cap.cap_height;
    litryn_quantity ratio;
    TRY_PLAIN(litryn_quantity_scalar(capped ? (litryn_u64)cap.cap_height : 7,
                                     capped ? cap.units_per_em : 10, false, &outcome, &ratio));
    TRY_PLAIN(exact(reach, ratio, LITRYN_AUTHORED_OPERATOR_DIVIDE, &size));
    if (size.kind != LITRYN_QUANTITY_LENGTH || size.as.length.em.numerator ||
        size.as.length.absolute.negative || !size.as.length.absolute.numerator)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = size.as.length;
    return LITRYN_OK;
}

/* The stops of a tab of the paragraph being shaped: its `tab-size` and `tab-stops`, leaders
 * included, its list one of the result's. */
static litryn_result tab_stops_of(builder *b, litryn_tab_held *out)
{
    *out = litryn_publishing_tab_stops(
        litryn_text_paragraph_of(&b->input, b->report.paragraph)->paragraph_defaults);
    return litryn_tab_table_translate(
        b->tab_lists, litryn_typography_tab_lists(b->input.typography), out->list, &out->list);
}

/* The itemization's items as a script's text reads them (litryn_run_items). */
typedef struct item_reader
{
    const litryn_text_itemization_view *input;
    litryn_text_cursor at;
} item_reader;

static litryn_text_item read_item(void *user, size_t i)
{
    item_reader *r = user;
    return litryn_text_item_at(r->input, &r->at, i);
}

/* A prose script's glyphs (LANGUAGE §12), decided once for its whole text and the run's face
 * before any line is broken: the feature whose glyphs every character has, or FEATURE_COUNT, which
 * synthesizes it (synthesized_script). Each item names its ordinary context also when the first
 * line takes that context's twin. */
static litryn_result script_glyphs(builder *b, const pending_run *pending, unsigned *out)
{
    *out = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    const litryn_typesetting_shape_request *q = &pending->request;
    if (!b->request->script_glyphs)
    {
        return LITRYN_OK;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&b->input, b->report.paragraph);
    item_reader reader = {&b->input, b->key_item_at};
    const litryn_run_items items = {.read = read_item,
                                    .user = &reader,
                                    .first = p.first_item,
                                    .end = p.first_item + p.item_count};
    const size_t item =
        ((const litryn_typesetting_scalar *)b->result->scalars.data)[pending->first_scalar].item;
    litryn_run_script script;
    TRY(litryn_run_script_of(b->input.typography, &b->input.near->contexts, &items, item, &script));
    if (b->script_context == script.body && b->script_start == script.start &&
        b->script_end == script.end && b->script_face.value == q->face.value)
    {
        *out = b->script_feature;
        return LITRYN_OK;
    }
    /* A script holding inline maths is synthesized whole: the face's superior and inferior
     * glyphs set no maths, which takes the script's size and baseline as its text does. */
    bool synthesize = script.nested;
    if (script.objects)
    {
        for (litryn_text_object_cursor o =
                 litryn_text_sequence_object(b->input.chunks, script.start);
             !synthesize && o.object && o.logical_start < script.end; litryn_text_object_next(&o))
        {
            synthesize = o.object->math;
        }
    }
    unsigned feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    if (!synthesize)
    {
        const size_t length = script.end - script.start;
        TRY(litryn_run_script_feature(b->request->script_glyphs, b->request->script_glyphs_user,
                                      q->face, q->key.position, text_of(b, script.start, length),
                                      length, &feature));
    }
    b->script_context = script.body;
    b->script_start = script.start;
    b->script_end = script.end;
    b->script_face = q->face;
    b->script_feature = feature;
    *out = feature;
    return LITRYN_OK;
}

/* A synthesized prose script (LANGUAGE §12): 7/12 of its text's size, a superscript's baseline
 * raised 1/3 of that size (4/7 of its own) and a subscript's lowered 1/6 (2/7 of its own). */
static litryn_result synthesized_script(litryn_typesetting_key *key)
{
    litryn_quantity ratio;
    litryn_quantity size;
    litryn_quantity_outcome outcome;
    TRY_PLAIN(litryn_quantity_scalar(7, 12, false, &outcome, &ratio));
    TRY_PLAIN(exact((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size},
                    ratio, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
    if (size.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    key->size = size.as.length;
    key->shift = key->position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT
                     ? (litryn_quantity_rational){4, 7, false}
                     : (litryn_quantity_rational){2, 7, true};
    return LITRYN_OK;
}

/* A length of `grid` units of a maths layout set at `size` in a face of `upem` units:
 * size * grid / (upem * LITRYN_MATH_GRID), exact. */
static litryn_result math_length(litryn_quantity_length size, int64_t grid, litryn_u32 upem,
                                 litryn_quantity_length *out)
{
    litryn_quantity ratio;
    litryn_quantity product;
    litryn_quantity_outcome outcome;
    const litryn_u64 magnitude = grid < 0 ? (litryn_u64)(-(grid + 1)) + 1u : (litryn_u64)grid;
    TRY_PLAIN(litryn_quantity_scalar(magnitude, (litryn_u64)upem * (litryn_u64)LITRYN_MATH_GRID,
                                     grid < 0, &outcome, &ratio));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY_PLAIN(exact((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
                    LITRYN_AUTHORED_OPERATOR_MULTIPLY, &product));
    if (product.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = product.as.length;
    return LITRYN_OK;
}

/* A face's maths face, or NULL when it has no MATH table. */
static litryn_result math_face_at(builder *b, litryn_typesetting_face face,
                                  const litryn_math_face **out)
{
    if (b->math_face_of != face.value)
    {
        b->math_face_of = 0;
        b->math_face_found = false;
        TRY(b->request->math_face(b->request->math_face_user, face, &b->math_face,
                                  &b->math_face_found));
        b->math_face_of = face.value;
    }
    *out = b->math_face_found ? &b->math_face : NULL;
    return LITRYN_OK;
}

/* The face maths is set in, its space `blank` too (LANGUAGE §12): its `math-font`'s, a declared
 * family, else the release's (LANGUAGE §6). The release's too where its own is no family there is
 * or has no MATH table, which is told (LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY). Not found where
 * the release's has none either. */
static litryn_result math_font(builder *b, const litryn_text_object *held,
                               litryn_typesetting_shape_request text,
                               const litryn_typesetting_scalar *blank,
                               litryn_typesetting_face before, litryn_typesetting_font *font)
{
    const struct
    {
        const char *family;
        size_t length;
    } asked[2] = {{(const char *)held->notation + held->math_length, held->math_family_length},
                  {b->request->math_family, b->request->math_family_length}};

    text.key.weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
    text.key.width = LITRYN_TYPOGRAPHY_NORMAL_WIDTH;
    text.key.style = LITRYN_TYPOGRAPHY_NORMAL_STYLE;
    *font = (litryn_typesetting_font){0};
    const litryn_math_face *face = NULL;
    for (size_t k = 0; b->request->math_face && !face && k < 2; ++k)
    {
        if (!asked[k].length)
        {
            continue;
        }
        text.family = asked[k].family;
        text.key.family.length = asked[k].length;
        TRY(litryn_run_font(b->request->resolve_font, b->request->font_user, &text,
                            (const unsigned char *)" ", blank, 1, before, font));
        if (font->found)
        {
            TRY(math_face_at(b, font->face, &face));
        }
        font->face.value |=
            face && k && asked[0].length ? LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY : 0;
    }
    font->found = face != NULL;
    return LITRYN_OK;
}

/* A maths run's extent, and but for a space's its piece's height and depth, at its size. */
static litryn_result math_extent(litryn_typesetting_run *run, const litryn_math_piece *piece,
                                 int64_t start, int64_t end)
{
    const litryn_quantity_length size = run->key.size;
    const litryn_u32 upem = run->units_per_em;
    TRY_PLAIN(math_length(size, start, upem, &run->math_start));
    TRY_PLAIN(math_length(size, end, upem, &run->math_end));
    TRY_PLAIN(math_length(size, end - start, upem, &run->object_width));
    run->object_height = run->object_depth = (litryn_quantity_length){0};
    if (!run->math_gap)
    {
        TRY_PLAIN(math_length(size, piece->height, upem, &run->object_height));
        TRY_PLAIN(math_length(size, piece->depth, upem, &run->object_depth));
    }
    return LITRYN_OK;
}

/* An inline maths object's run (LANGUAGE §12): its notation laid out in its run's maths face
 * (math_layout.h), once per object, and the run's piece of it (or the space between two pieces):
 * its glyphs after its space's in its one cluster, each advancing nothing, its place from its
 * piece's start as its offsets and its level and size in its flags; each rule as two glyph records
 * of glyph 0 (LITRYN_TYPESETTING_GLYPH_MATH_RULE), its corner then its extent. The run's extent,
 * height and depth are its piece's at its text's size; one piece is the whole box. */
static litryn_result math_run(builder *b, const litryn_text_object *box, size_t box_start,
                              litryn_typesetting_run *run)
{
    if (b->math_object != box)
    {
        litryn_math_layout_destroy(&b->math);
        b->math_object = NULL;
        const litryn_math_face *face = NULL;
        TRY(math_face_at(b, run->face, &face));
        if (!face || face->units_per_em != run->units_per_em)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Chosen for having one (math_font). */
        }
        litryn_math_tree tree = {0};
        litryn_math_parse_report parsed = {0};
        TRY(litryn_math_parse(b->result->allocator, box->notation, box->math_length, box->display,
                              &tree, &parsed));
        litryn_math_layout_report laid = {0};
        /* Notation that does not read is told where the text is evaluated, and not set. */
        litryn_result s =
            parsed.problem == LITRYN_MATH_PARSED ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        if (s == LITRYN_OK)
        {
            s = litryn_math_layout_build(b->result->allocator, &tree, box->notation, face,
                                         box->display, &b->math, &laid);
        }
        litryn_math_tree_destroy(&tree);
        TRY(s);
        b->math_told = laid.problem == LITRYN_MATH_LAYOUT_GLYPH    ? LITRYN_TYPESETTING_FACE_LACKS
                       : laid.problem == LITRYN_MATH_LAYOUT_EXTENT ? LITRYN_TYPESETTING_FACE_CUT
                                                                   : 0;
        if (b->math.piece_count != box->math_breaks + 1)
        {
            litryn_math_layout_destroy(&b->math);
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Itemization cut it otherwise. */
        }
        b->math_object = box;
    }
    run->face.value |= b->math_told;
    const litryn_math_layout *layout = &b->math;
    const size_t at = (run->logical_start - box_start) / 3u;
    const size_t index = at / 2u;
    const bool gap = at % 2u != 0;
    if (index >= layout->piece_count || (gap && index + 1 >= layout->piece_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_math_piece *piece = &layout->pieces[index];
    const size_t g0 = gap ? piece->glyph_end : index ? layout->pieces[index - 1].glyph_end : 0;
    const size_t g1 = piece->glyph_end;
    const size_t r0 = gap ? piece->rule_end : index ? layout->pieces[index - 1].rule_end : 0;
    const size_t r1 = piece->rule_end;
    const int64_t start = gap ? piece->end : piece->start;
    const int64_t end = gap ? layout->pieces[index + 1].start : piece->end;
    /* Its stretchable spaces (litryn_math_glue): a glyph or rule after k of them moves with them.
     */
    size_t u0 = 0;
    for (size_t past = layout->glue_count; u0 < past;)
    {
        const size_t mid = u0 + (past - u0) / 2;
        const litryn_math_glue *glue = &layout->glues[mid];
        if (glue->piece < index || (glue->piece == index && !glue->gap && gap))
        {
            u0 = mid + 1;
        }
        else
        {
            past = mid;
        }
    }
    size_t u1 = u0;
    while (u1 < layout->glue_count && layout->glues[u1].piece == index &&
           layout->glues[u1].gap == gap)
    {
        ++u1;
    }
    /* Glyphs by level, then rules: a reader finds each's size without another table. */
    const size_t before = b->result->glyphs.length;
    litryn_result s = LITRYN_OK;
    for (unsigned level = 0; s == LITRYN_OK && level < 3; ++level)
    {
        for (size_t i = g0; s == LITRYN_OK && i < g1; ++i)
        {
            const litryn_math_glyph *g = &layout->glyphs[i];
            if (g->level != level)
            {
                continue;
            }
            litryn_u32 segment = 0;
            while (u0 + segment < u1 && layout->glues[u0 + segment].glyph <= i)
            {
                ++segment;
            }
            const litryn_typesetting_glyph out = {
                .glyph = g->glyph,
                .x_offset = (int32_t)(g->x - start),
                .y_offset = (int32_t)g->y,
                .flags = LITRYN_TYPESETTING_GLYPH_MATH |
                         (litryn_u32)layout->percent[level]
                             << LITRYN_TYPESETTING_GLYPH_PERCENT_SHIFT |
                         segment << LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT,
                .cluster = (litryn_u32)run->first_cluster};
            s = litryn_vector_append(&b->result->glyphs, &out, 1);
        }
    }
    for (size_t i = r0; s == LITRYN_OK && i < r1; ++i)
    {
        const litryn_math_rule *r = &layout->rules[i];
        litryn_u32 segment = 0;
        while (u0 + segment < u1 && layout->glues[u0 + segment].rule <= i)
        {
            ++segment;
        }
        const litryn_u32 flags =
            LITRYN_TYPESETTING_GLYPH_MATH_RULE | segment << LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT;
        const litryn_typesetting_glyph pair[2] = {{.x_offset = (int32_t)(r->x - start),
                                                   .y_offset = (int32_t)r->y,
                                                   .flags = flags,
                                                   .cluster = (litryn_u32)run->first_cluster},
                                                  {.x_offset = (int32_t)r->width,
                                                   .y_offset = (int32_t)r->height,
                                                   .flags = flags,
                                                   .cluster = (litryn_u32)run->first_cluster}};
        s = litryn_vector_append(&b->result->glyphs, pair, 2);
    }
    for (size_t i = u0; s == LITRYN_OK && i < u1; ++i)
    {
        const litryn_typesetting_glyph glue = {.x_offset = (int32_t)layout->glues[i].stretch,
                                               .y_offset = (int32_t)layout->glues[i].shrink,
                                               .flags = LITRYN_TYPESETTING_GLYPH_MATH_GLUE,
                                               .cluster = (litryn_u32)run->first_cluster};
        s = litryn_vector_append(&b->result->glyphs, &glue, 1);
    }
    TRY(s);
    const size_t added = b->result->glyphs.length - before;
    litryn_typesetting_cluster *cluster =
        &((litryn_typesetting_cluster *)b->result->clusters.data)[run->first_cluster];
    if (added > UINT32_MAX - cluster->glyph_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    cluster->glyph_count += (litryn_u32)added;
    run->math = true;
    run->math_gap = gap;
    run->math_penalty = gap ? piece->penalty : 0;
    return math_extent(run, piece, start, end);
}

/* Whether logical byte `byte` starts a grapheme cluster of the text read so far, searching its
 * scalars from `from`; a byte past them (its paragraph's end) is a boundary. */
static bool grapheme_starts(const builder *b, size_t from, size_t byte)
{
    const litryn_typesetting_scalar *s = b->result->scalars.data;
    size_t low = from;
    size_t high = b->result->scalars.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (s[mid].logical_start < byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == b->result->scalars.length || s[low].logical_start != byte)
    {
        return true;
    }
    const litryn_typesetting_grapheme *g = b->result->graphemes.data;
    return g[s[low].grapheme].first_scalar == low;
}

/* A run as its shaper answered: refused where it stands, or shaped, holding at the edges it lies
 * across or not. A part of a run never says how all of it is refused. */
static litryn_result answered(builder *b, const pending_run *pending,
                              litryn_typesetting_outcome outcome)
{
    const litryn_typesetting_shape_request *q = &pending->request;
    const bool crosses[ENDS] = {pending->on, pending->probe};
    if (outcome != LITRYN_TYPESETTING_SHAPED && !pending->on && !pending->probe)
    {
        return refuse(b, outcome, q->logical_start, q->logical_length);
    }
    for (size_t k = 0; k < ENDS; ++k)
    {
        if (crosses[k] && (outcome != LITRYN_TYPESETTING_SHAPED ||
                           !litryn_shape_certified(&b->output, edge_of(b, k) - q->logical_start,
                                                   LITRYN_SHAPE_EDGE_HAZARDS)))
        {
            b->failed |= 1u << k;
        }
    }
    return LITRYN_OK;
}

/* Whether two digits' glyphs, of these pairs, are the same and stand so. */
static bool glyphs_equal(const litryn_typesetting_digit_glyphs *x, const litryn_vector *x_pairs,
                         const litryn_typesetting_digit_glyphs *y, const litryn_vector *y_pairs)
{
    return !memcmp(x->glyph, y->glyph, sizeof(x->glyph)) &&
           !memcmp(x->place, y->place, sizeof(x->place)) && x->pair_count == y->pair_count &&
           (!x->pair_count ||
            !memcmp((const litryn_typesetting_digit_pair *)x_pairs->data + x->first_pair,
                    (const litryn_typesetting_digit_pair *)y_pairs->data + y->first_pair,
                    x->pair_count * sizeof(litryn_typesetting_digit_pair)));
}

/* What shows the ten digits as text of `q` sets them, marker `m` where it holds any characters: one
 * more than the place of their glyphs among the lists'. */
static litryn_result digits_of(builder *b, const litryn_typesetting_shape_request *q,
                               const litryn_marker_text *m, litryn_u16 *out)
{
    const size_t held = sizeof(b->digits) / sizeof(*b->digits);
    for (size_t i = 0; i < b->digits_asked && i < held; ++i)
    {
        if (b->digits[i].face.value == q->face.value &&
            script_equal(b->digits[i].script, q->script) &&
            litryn_typesetting_same_key(&b->digits[i].key, &q->key) &&
            !memcmp(&b->digits[i].marker, m, sizeof(*m)))
        {
            *out = b->digits[i].digits;
            return LITRYN_OK;
        }
    }
    litryn_typesetting_digit_glyphs glyphs;
    litryn_vector *all = &b->result->lists->digits;
    litryn_vector *pairs = &b->result->lists->pairs;
    const size_t had = pairs->length;
    bool set = false;
    ++b->report.work.digit_sets;
    TRY(m->count ? litryn_typesetting_marker_set(&b->ten, q, b->request->shape,
                                                 b->request->shape_user, m, &glyphs, pairs, &set)
                 : LITRYN_OK);
    if (!set)
    {
        pairs->length = had;
        TRY(litryn_typesetting_digits_set(&b->ten, q, b->request->shape, b->request->shape_user,
                                          &glyphs));
    }
    size_t place = 0;
    while (place < all->length &&
           !glyphs_equal((const litryn_typesetting_digit_glyphs *)all->data + place, pairs, &glyphs,
                         pairs))
    {
        ++place;
    }
    if (place == all->length)
    {
        if (place + 1 >= UNNAMED)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_append(all, &glyphs, 1));
    }
    else
    {
        pairs->length = had;
    }
    *out = (litryn_u16)(place + 1);
    const size_t slot = b->digits_asked++ % held;
    b->digits[slot].key = q->key;
    b->digits[slot].face = q->face;
    b->digits[slot].script = q->script;
    b->digits[slot].marker = *m;
    b->digits[slot].digits = *out;
    return LITRYN_OK;
}

/* What shows the digits read where they are shown in the run `pending` names, as it was shaped. */
static litryn_result name_digits(builder *b, const pending_run *pending)
{
    litryn_typesetting_scalar *scalars =
        (litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar;
    litryn_marker_text marker = {.count = 0};
    for (size_t i = 0; b->numbered && b->marker && i < pending->scalar_count &&
                       pending->scalar_count <= LITRYN_MARKER_CHARACTERS;
         ++i)
    {
        marker.value[i] = scalars[i].value;
        marker.digits |= scalars[i].digits ? UINT32_C(1) << i : 0;
        ++marker.count;
    }
    litryn_u16 digits = 0;
    for (size_t i = 0; b->numbered && i < pending->scalar_count; ++i)
    {
        if (scalars[i].digits)
        {
            TRY(digits ? LITRYN_OK : digits_of(b, &pending->request, &marker, &digits));
            scalars[i].digits = digits;
        }
    }
    return LITRYN_OK;
}

/* The run `pending` names, shaped into b->output.wire (answered). */
static litryn_result shape_pending(builder *b, pending_run *pending, bool *synthesized_out)
{
    /* A prose script takes its face's glyphs, shaped with their feature, or is synthesized from
     * its shaped text. A tab, an object or a drop cap in one is set as text around it is; inline
     * maths in one is set at the script's size on its baseline (the script synthesized). */
    bool synthesized = false;
    const litryn_text_object *held =
        pending->object ? litryn_text_sequence_object_holding(b->input.chunks,
                                                              pending->request.logical_start, NULL)
                        : NULL;
    if (pending->request.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
        (pending->tab || (pending->object && !(held && held->math)) || pending->cap))
    {
        pending->request.key.position = LITRYN_TYPOGRAPHY_POSITION_NORMAL;
        if (pending->request.key.shift.numerator)
        {
            /* In a nested script: its text's own size, unshifted (nested_script). */
            const litryn_typography_context *c =
                litryn_text_context_at(&b->input, pending->context);
            if (c && pending->first_line && c->first_line.held)
            {
                c = litryn_text_context_at(
                    &b->input, litryn_typography_twin(b->input.contexts, c, pending->context) - 1);
            }
            if (!c)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            pending->request.key.size = c->values->font_size;
            pending->request.key.shift = (litryn_quantity_rational){0};
        }
    }
    if (pending->request.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
        !pending->request.key.shift.numerator)
    {
        unsigned feature;
        TRY(script_glyphs(b, pending, &feature));
        synthesized = feature == LITRYN_TYPOGRAPHY_FEATURE_COUNT;
        if (!synthesized)
        {
            pending->request.key.features_on |= UINT64_C(1) << feature;
            pending->request.key.features_off &= ~(UINT64_C(1) << feature);
        }
    }
    const litryn_typesetting_shape_request *q = &pending->request;
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    /* An inline object is shaped as one space of its text's font: a glyph the font has, which
     * advances nothing (LANGUAGE §5). */
    static const unsigned char space[] = " ";
    const litryn_typesetting_scalar blank = {.value = ' ', .logical_length = 1};
    litryn_typesetting_shape_request set = *q;
    if (pending->object)
    {
        set.utf8 = space;
        set.logical_start = set.context_start = 0;
        set.logical_length = set.context_length = 1;
        set.beginning = set.ending = true;
    }
    else
    {
        TRY(with_text(b, &set));
    }
    b->report.work.shaper_bytes = litryn_stage_sum(b->report.work.shaper_bytes, set.logical_length);
    TRY(litryn_shape_collect(
        &b->output, &set,
        pending->object
            ? &blank
            : (const litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar,
        pending->object ? 1 : pending->scalar_count, sizeof(litryn_typesetting_scalar),
        offsetof(litryn_typesetting_scalar, logical_start), sizeof(litryn_u32), b->request->shape,
        b->request->shape_user, &outcome));
    *synthesized_out = synthesized;
    return answered(b, pending, outcome);
}

/* The size of object `o` of the text, at its byte `at`. */
static litryn_result object_size(const builder *b, const litryn_text_object *o, size_t at,
                                 litryn_quantity_length size[2])
{
    const litryn_typesetting_request *q = b->request;
    size[0] = o->width;
    size[1] = o->height;
    return o->share.denominator && q->object_size
               ? q->object_size(q->object_size_user,
                                litryn_text_sequence_object(b->input.chunks, at).chunk.at.paragraph,
                                o, size)
               : LITRYN_OK;
}

/* The run `pending` names, published from its shaped glyphs (`count` of `wire`, cluster starts
 * from its start), but for a probe's. */
static litryn_result publish_pending(builder *b, const pending_run *pending, bool synthesized,
                                     const litryn_typesetting_shaper_glyph *wire, size_t count)
{
    const litryn_typesetting_shape_request *q = &pending->request;
    size_t length = q->logical_length;
    if (pending->probe)
    {
        length = edge_of(b, TAIL) - q->logical_start;
        for (; count && q->direction == LITRYN_TYPESETTING_RTL && wire->cluster_start >= length;
             ++wire)
        {
            --count;
        }
        while (count && wire[count - 1].cluster_start >= length)
        {
            --count;
        }
    }
    litryn_typesetting_run run = {.logical_start = (litryn_u32)q->logical_start,
                                  .opens = q->beginning,
                                  .key = q->key,
                                  .face = q->face,
                                  .level = q->level,
                                  .direction = q->direction,
                                  .script = q->script,
                                  .units_per_em = b->output.units_per_em,
                                  .capabilities = b->output.capabilities,
                                  .drop_cap = pending->cap,
                                  .joined = pending->joined,
                                  .apart = pending->apart};
    if (synthesized)
    {
        TRY(synthesized_script(&run.key));
    }
    if (pending->cap)
    {
        /* Shaping is in design units: the cap's size is its key's alone. */
        TRY(cap_size(b, pending->cap, q->face, &run.key.size));
        litryn_typesetting_face_metrics text;
        TRY(face_metrics(b, b->cap_text_face, &text));
        run.cap_text_face = b->cap_text_face;
        run.cap_text_units_per_em = text.units_per_em;
        run.cap_text_size = b->cap_text_size;
    }
    TRY(litryn_shape_publish(wire, count, b->result->runs.length + !pending->on, length, &run,
                             &b->result->glyphs, &b->result->clusters));
    const size_t clusters_end = b->result->clusters.length;
    {
        litryn_typesetting_cluster *clusters = b->result->clusters.data;
        for (size_t i = run.first_cluster; i < clusters_end; ++i)
        {
            if (clusters[i].logical_length == 1 && *text_of(b, clusters[i].logical_start, 1) == '.')
            {
                clusters[i].flags |= LITRYN_TYPESETTING_CLUSTER_DECIMAL;
            }
            if (!pending->object &&
                !grapheme_starts(b, pending->first_scalar,
                                 (size_t)clusters[i].logical_start + clusters[i].logical_length))
            {
                clusters[i].flags |= LITRYN_TYPESETTING_CLUSTER_JOINED;
            }
        }
    }
    if (pending->tab)
    {
        litryn_typesetting_cluster *clusters = b->result->clusters.data;
        for (size_t i = run.first_cluster; i < clusters_end; ++i)
        {
            clusters[i].flags |= LITRYN_TYPESETTING_CLUSTER_TAB;
        }
        litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
        for (size_t i = run.first_glyph; i < b->result->glyphs.length; ++i)
        {
            run.tab_space += glyphs[i].x_advance;
            glyphs[i].x_advance = 0;
        }
        TRY(tab_stops_of(b, &run.tab_stops));
    }
    if (pending->object)
    {
        size_t box_start = 0;
        const litryn_text_object *box =
            litryn_text_sequence_object_holding(b->input.chunks, run.logical_start, &box_start);
        if (!box || clusters_end - run.first_cluster != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_typesetting_cluster *cluster =
            &((litryn_typesetting_cluster *)b->result->clusters.data)[run.first_cluster];
        /* A margin note shaped with the text either side (finish_joined) keeps what its shaper
         * says of a splice at its start, as text does: a pair across it is unsafe to cut there.
         * Shaped alone, its space says nothing. */
        const litryn_u32 unsafe =
            LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
        cluster->flags = LITRYN_TYPESETTING_CLUSTER_OBJECT | (cluster->flags & unsafe);
        litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
        for (size_t i = run.first_glyph; i < b->result->glyphs.length; ++i)
        {
            glyphs[i].x_advance = glyphs[i].y_advance = glyphs[i].x_offset = glyphs[i].y_offset = 0;
            glyphs[i].flags &= unsafe;
        }
        run.object = true;
        /* A margin note's cell and box in its line are empty: it moves no text (LANGUAGE §5). */
        run.object_margin = box->margin != 0;
        run.object_width = run.object_height = (litryn_quantity_length){0};
        if (!run.object_margin)
        {
            litryn_quantity_length size[2];
            TRY(object_size(b, box, run.logical_start, size));
            run.object_width = size[0];
            run.object_height = size[1];
        }
        if (box->math)
        {
            TRY(math_run(b, box, box_start, &run));
        }
    }
    b->report.work.glyphs += b->result->glyphs.length - run.first_glyph;
    b->report.work.clusters += clusters_end - run.first_cluster;
    b->has_cap |= run.drop_cap != 0;
    if (!pending->on)
    {
        TRY(litryn_vector_append(&b->result->runs, &run, 1));
    }
    ++b->report.work.shape_runs;
    return name_digits(b, pending);
}

static litryn_result finish_run(builder *b, pending_run *pending);

/* Scalars of a run joining margin notes: a note taken out of it, or its text with the notes it
 * still joins. */
typedef struct joined_part
{
    size_t from, to;
    bool apart;
} joined_part;

/* Scalars [from, to) of the run `pending` names, whose first is at `scalars`, as a run: a note
 * alone, or text with the notes in it. */
static pending_run part_of(const pending_run *pending, const litryn_typesetting_scalar *scalars,
                           size_t from, size_t to)
{
    const size_t start = scalars[from].logical_start;
    const size_t end = scalars[to - 1].logical_start + scalars[to - 1].logical_length;
    const bool first = from == 0;
    const bool last = to == pending->scalar_count;
    pending_run part = *pending;
    part.object = scalars[from].kind == LITRYN_TEXT_ITEM_OBJECT;
    part.notes = 0;
    for (size_t i = from; !part.object && i < to; ++i)
    {
        part.notes += scalars[i].kind == LITRYN_TEXT_ITEM_OBJECT;
    }
    part.first_scalar += from;
    part.scalar_count = to - from;
    part.request.logical_start = start;
    part.request.logical_length = end - start;
    part.request.beginning = pending->request.beginning && first;
    part.request.ending = pending->request.ending && last;
    part.on = pending->on && first;
    part.probe = pending->probe && last;
    return part;
}

/* A run and the notes it joins, shaped into b->output.wire as one buffer, each note as U+2060. */
static litryn_result shape_joined(builder *b, const pending_run *pending)
{
    const size_t start = pending->request.logical_start;
    const size_t length = pending->request.logical_length;
    litryn_typesetting_shape_request q = pending->request;
    TRY(with_text(b, &q));
    TRY(litryn_shape_joined_request(&b->joined,
                                    (const litryn_typesetting_scalar *)b->result->scalars.data +
                                        pending->first_scalar,
                                    pending->scalar_count, start, start + length, &q));
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    b->report.work.shaper_bytes = litryn_stage_sum(b->report.work.shaper_bytes, q.logical_length);
    TRY(litryn_shape_collect(&b->output, &q, b->joined.starts.data, b->joined.starts.length,
                             sizeof(litryn_u32), 0, sizeof(litryn_u32), b->request->shape,
                             b->request->shape_user, &outcome));
    return answered(b, pending, outcome);
}

/* The first of the `count` glyphs of left-to-right text whose cluster starts at `byte` or past
 * it. */
static size_t wire_lower(const litryn_typesetting_shaper_glyph *wire, size_t count, size_t byte)
{
    size_t low = 0;
    while (low < count)
    {
        const size_t mid = low + (count - low) / 2;
        if (wire[mid].cluster_start < byte)
        {
            low = mid + 1;
        }
        else
        {
            count = mid;
        }
    }
    return low;
}

static bool wire_starts(const litryn_vector *output, size_t byte)
{
    const litryn_typesetting_shaper_glyph *wire = output->data;
    const size_t g = wire_lower(wire, output->length, byte);
    return g < output->length && wire[g].cluster_start == byte;
}

/* A run and the notes it joins as shaped (shape_joined), as a run for each piece of its text and
 * each note between two, each piece's glyphs starting a cluster. */
static litryn_result publish_joined(builder *b, const pending_run *pending)
{
    const litryn_typesetting_scalar *scalars =
        (const litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar;
    const size_t start = pending->request.logical_start;
    litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    size_t g = 0;
    for (size_t i = 0; i < pending->scalar_count;)
    {
        const size_t from = i++;
        while (i < pending->scalar_count && scalars[from].kind != LITRYN_TEXT_ITEM_OBJECT &&
               scalars[i].kind != LITRYN_TEXT_ITEM_OBJECT)
        {
            ++i;
        }
        pending_run part = part_of(pending, scalars, from, i);
        part.joined = from != 0;
        const size_t before = part.request.logical_start - start;
        const size_t first = g;
        while (g < b->output.wire.length &&
               wire[g].cluster_start < before + part.request.logical_length)
        {
            wire[g++].cluster_start -= before;
        }
        TRY(publish_pending(b, &part, false, wire + first, g - first));
    }
    ++b->report.work.joined_notes;
    return LITRYN_OK;
}

/* A run joining margin notes (pending->notes), shaped as one buffer, each note as U+2060, and
 * published as a run per piece: its text before each note, the note (an object's run, as
 * shaping it alone gives), the text after. A note the shaper does not set apart from the text
 * either side, as when a ligature reaches across it or the face removes U+2060, is taken out of
 * the run: it is shaped on its own, as one no text joins is, and so is what stands on each side,
 * with the notes left there. */
static litryn_result finish_joined(builder *b, pending_run *pending)
{
    const litryn_typesetting_scalar *scalars =
        (const litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar;
    const joined_part whole = {.to = pending->scalar_count};
    litryn_vector_clear(&b->parts);
    TRY(litryn_vector_append(&b->parts, &whole, 1));
    while (b->parts.length)
    {
        const joined_part part = ((const joined_part *)b->parts.data)[--b->parts.length];
        pending_run run = part_of(pending, scalars, part.from, part.to);
        run.apart = part.apart;
        if (!run.notes)
        {
            TRY(finish_run(b, &run));
            continue;
        }
        TRY(shape_joined(b, &run));
        const size_t start = run.request.logical_start;
        size_t to = part.to;
        for (size_t i = part.to; i-- > part.from;)
        {
            /* Text stands on each side of a note a run joins. */
            if (scalars[i].kind == LITRYN_TEXT_ITEM_OBJECT &&
                !(wire_starts(&b->output.wire, scalars[i].logical_start - start) &&
                  wire_starts(&b->output.wire, scalars[i + 1].logical_start - start)))
            {
                const joined_part after[] = {{i + 1, to, false}, {i, i + 1, true}};
                TRY(litryn_vector_append(&b->parts, after, 2));
                to = i;
            }
        }
        if (to == part.to)
        {
            TRY(publish_joined(b, &run));
            continue;
        }
        const joined_part before = {part.from, to, false};
        TRY(litryn_vector_append(&b->parts, &before, 1));
    }
    pending->active = false;
    return LITRYN_OK;
}

static litryn_result finish_run(builder *b, pending_run *pending)
{
    if (!pending->active)
    {
        return LITRYN_OK;
    }
    /* One that ended before the text showing how it goes on did; or the run before the text being
     * shaped, which none of it went on with. */
    b->failed |= (unsigned)(pending->probe &&
                            pending->request.logical_start + pending->request.logical_length !=
                                b->ends[TAIL].edge.probe + b->ends[TAIL].moved)
                 << TAIL;
    if (!pending->scalar_count || b->failed)
    {
        pending->active = false;
        return LITRYN_OK;
    }
    if (pending->notes)
    {
        return finish_joined(b, pending);
    }
    bool synthesized = false;
    TRY(shape_pending(b, pending, &synthesized));
    TRY(publish_pending(b, pending, synthesized, b->output.wire.data, b->output.wire.length));
    pending->active = false;
    return LITRYN_OK;
}

litryn_result litryn_typesetting_key_features(const litryn_typography_result *typography,
                                              const litryn_typesetting_key *key,
                                              const unsigned char **out)
{
    *out = NULL;
    const char *bytes = NULL;
    if (key->features.length)
    {
        TRY_PLAIN(litryn_typography_get_text(typography, key->features, &bytes));
        *out = (const unsigned char *)bytes;
    }
    return LITRYN_OK;
}

litryn_result litryn_typesetting_grapheme_starts(const unsigned char *utf8, size_t length,
                                                 bool *starts)
{
    if ((!utf8 || !starts) && length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    utf8proc_int32_t state = 0;
    utf8proc_int32_t previous = 0;
    size_t start = 0;
    for (size_t i = 0; i < length; ++i)
    {
        starts[i] = false;
        if (!litryn_utf8_decode_byte(&decoder, utf8[i]))
        {
            if (!decoder.valid)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        const utf8proc_int32_t value = (utf8proc_int32_t)litryn_utf8_decoded_scalar(&decoder);
        starts[start] = start == 0 || utf8proc_grapheme_break_stateful(previous, value, &state);
        previous = value;
        start = i + 1;
    }
    return start == length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_u32 litryn_typesetting_capital(litryn_u32 scalar)
{
    if (scalar > 0x10FFFF || (scalar >= 0xD800 && scalar <= 0xDFFF))
    {
        return scalar;
    }
    const utf8proc_int32_t upper = utf8proc_toupper((utf8proc_int32_t)scalar);
    return upper > 0 ? (litryn_u32)upper : scalar;
}

unsigned litryn_typesetting_small_capital(const litryn_typesetting_key *key, litryn_u32 scalar)
{
    const bool smcp = key->features_on >> LITRYN_TYPOGRAPHY_FEATURE_SMCP & 1u;
    const bool c2sc = key->features_on >> LITRYN_TYPOGRAPHY_FEATURE_C2SC & 1u;
    if (!smcp && !c2sc)
    {
        return 0;
    }
    if (litryn_typesetting_capital(scalar) != scalar)
    {
        return smcp ? LITRYN_TYPESETTING_GLYPHS_SMCP : 0;
    }
    return c2sc && utf8proc_tolower((utf8proc_int32_t)scalar) != (utf8proc_int32_t)scalar
               ? LITRYN_TYPESETTING_GLYPHS_C2SC
               : 0;
}

/* Small capitals (LANGUAGE §6, InDesign's rule): a letter takes the face's small capital
 * (`smcp` for a lowercase letter, `c2sc` for a capital under `all-small`) where the face has one
 * for it, else is synthesized: its capital at 7/10 of its size, the features asked of it off and
 * FEATURE_CAPITALS and _SMALL_CAPITALS on, an em baseline shift kept at the text's own em. A
 * decision for the face and the grapheme's first scalar alone, so every run, line and kept
 * paragraph reaches the same one (rekey). Without script_glyphs, nothing is synthesized. */
static litryn_result small_capital(builder *b, const litryn_typesetting_grapheme *g,
                                   litryn_typesetting_face face, litryn_typesetting_key *key,
                                   bool *synthesized)
{
    *synthesized = false;
    const litryn_u64 smcp = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP;
    const litryn_u64 c2sc = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_C2SC;
    if (!b->request->script_glyphs)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_scalar *first =
        &((const litryn_typesetting_scalar *)b->result->scalars.data)[g->first_scalar];
    const litryn_u32 scalar = first->value;
    const unsigned query = litryn_typesetting_small_capital(key, scalar);
    if (!query)
    {
        return LITRYN_OK;
    }
    const size_t slot = (scalar ^ (size_t)face.value * 7u) % 16u;
    unsigned feature;
    if (b->small[slot].face == face.value && b->small[slot].scalar == scalar &&
        b->small[slot].query == query)
    {
        feature = b->small[slot].feature;
    }
    else
    {
        TRY(b->request->script_glyphs(b->request->script_glyphs_user, face, query,
                                      text_of(b, first->logical_start, first->logical_length),
                                      first->logical_length, &feature));
        b->small[slot].face = face.value;
        b->small[slot].scalar = scalar;
        b->small[slot].query = query;
        b->small[slot].feature = feature;
    }
    if (feature != LITRYN_TYPOGRAPHY_FEATURE_COUNT)
    {
        return LITRYN_OK;
    }
    litryn_quantity ratio;
    litryn_quantity size;
    litryn_quantity_outcome outcome;
    TRY_PLAIN(litryn_quantity_scalar(7, 10, false, &outcome, &ratio));
    TRY_PLAIN(exact((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size},
                    ratio, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
    if (size.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    key->size = size.as.length;
    if (key->baseline_shift.em.numerator)
    {
        /* The shift's em part stays the text's own em, not the letters' smaller one. */
        litryn_quantity back;
        litryn_quantity shift;
        TRY_PLAIN(litryn_quantity_scalar(10, 7, false, &outcome, &back));
        TRY_PLAIN(exact((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH,
                                          .as.length = {.absolute = {0, 1, false},
                                                        .em = key->baseline_shift.em}},
                        back, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &shift));
        if (shift.kind != LITRYN_QUANTITY_LENGTH)
        {
            return LITRYN_ERROR_LIMIT;
        }
        key->baseline_shift.em = shift.as.length.em;
    }
    key->features_on = (key->features_on & ~(smcp | c2sc)) |
                       (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_CAPITALS) |
                       (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMALL_CAPITALS);
    key->features_off &= ~(smcp | c2sc);
    *synthesized = true;
    return LITRYN_OK;
}

/* Finishes `pending`, then the margin note it was to join (`note`), as a run of its own. */
static litryn_result finish_both(builder *b, pending_run *pending, pending_run *note)
{
    TRY(finish_run(b, pending));
    return finish_run(b, note);
}

/* A letter or digit set one to a cell, as the line breaker reads alphabetic and numeric text
 * (UAX #14 AL, HL, NU), never between ideographs, kana or Hangul, which break apart. */
static bool alphanumeric(litryn_u32 scalar)
{
    const utf8proc_category_t c = utf8proc_category((utf8proc_int32_t)scalar);
    return c >= UTF8PROC_CATEGORY_LU && c <= UTF8PROC_CATEGORY_LO
               ? utf8proc_charwidth((utf8proc_int32_t)scalar) == 1
               : (c >= UTF8PROC_CATEGORY_ND && c <= UTF8PROC_CATEGORY_NO) &&
                     utf8proc_charwidth((utf8proc_int32_t)scalar) == 1;
}

static bool opening(litryn_u32 scalar)
{
    return scalar == '(' || scalar == '[' || scalar == '{';
}

/* A margin note in its line joins the text either side of it into one shaping (LANGUAGE §5;
 * litryn_typesetting_run.joined) only where no line can break at either of its edges, so a
 * reshape never starts or ends at one: the line breaker reads it as a combining mark (UAX #14
 * LB9), which no break precedes after a letter, a digit or an opening bracket (note_before), and
 * none follows where its text goes on with a letter or digit after a letter or digit (LB23, LB28),
 * after an opening bracket (LB14), or with a closing bracket, an exclamation or question mark, a
 * comma, full stop, colon, semicolon, slash or quotation mark (LB13, LB19: note_after). */
static bool note_before(litryn_u32 before)
{
    return alphanumeric(before) || opening(before);
}

static bool note_after(litryn_u32 before, litryn_u32 after)
{
    static const litryn_u32 closing[] = {')', ']', '}', '!', '?',  ',',    '.',
                                         ':', ';', '/', '"', '\'', 0x2019, 0x201D};
    for (size_t i = 0; i < sizeof(closing) / sizeof(closing[0]); ++i)
    {
        if (after == closing[i])
        {
            return true;
        }
    }
    return opening(before) || (alphanumeric(before) && alphanumeric(after));
}

/* The run before the text being shaped, with none of it yet: what follows goes on with it where
 * the kept start ends inside it, and else may take its face (font_request.prefer). */
static pending_run run_before(const builder *b)
{
    const paragraph_end *head = &b->ends[HEAD];
    const litryn_typesetting_run *r = head->open ? head->edge.before : NULL;
    if (!r)
    {
        return (pending_run){0};
    }
    return (pending_run){.active = true,
                         .context = SIZE_MAX, /* None: its key is compared by value. */
                         .small = litryn_typesetting_small_capitals(&r->key),
                         .on = head->edge.inside,
                         .request = {.key = r->key,
                                     .face = r->face,
                                     .level = r->level,
                                     .direction = r->direction,
                                     .script = r->script}};
}

/* The font of grapheme g by itself in a key. */
static litryn_result font_alone(builder *b, const litryn_typesetting_grapheme *g,
                                litryn_typesetting_key key, litryn_typesetting_face before,
                                litryn_typesetting_font *out)
{
    litryn_typesetting_shape_request text = {.key = key};
    TRY(key_text(b, key, &text.family, &text.language));
    ++b->report.work.fallback_calls;
    return litryn_run_font(b->request->resolve_font, b->request->font_user, &text,
                           text_of(b, g->logical_start, g->logical_length),
                           (const litryn_typesetting_scalar *)b->result->scalars.data +
                               g->first_scalar,
                           g->scalar_count, before, out);
}

/* Whether a paragraph has a drop cap (LANGUAGE §4). */
static bool capped(const litryn_text_paragraph *input)
{
    const litryn_publishing_paragraph *p = input->record->paragraph_defaults;
    return (p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && p->drop_cap;
}

/* The runs of a paragraph's text as read: all of it, or what stands between the edges of its kept
 * ends, with what shows how it joins them. */
static litryn_result shape_paragraph(builder *b, const litryn_typesetting_paragraph *paragraph)
{
    litryn_typesetting_result *r = b->result;
    litryn_typesetting_scalar *scalars = r->scalars.data;
    litryn_typesetting_grapheme *graphemes = r->graphemes.data;
    const paragraph_end *head = &b->ends[HEAD];
    const paragraph_end *tail = &b->ends[TAIL];
    pending_run pending = run_before(b);
    pending_run note = {0}; /* A margin note the pending run's text may join (note_joins). */
    size_t context_start =
        head->open ? head->edge.context_start + head->moved : paragraph->logical_start;
    size_t context_end = context_start;
    size_t scan = paragraph->first_scalar;
    /* Its drop cap (LANGUAGE §4): up to drop-cap-letters grapheme clusters of text from its
     * start (past suppressed spaces), before any space, tab, break or other item. */
    const size_t end = paragraph->first_grapheme + paragraph->grapheme_count;
    const litryn_text_paragraph input =
        litryn_text_paragraph_get(&b->input, paragraph->input_paragraph);
    const litryn_publishing_paragraph *defaults = input.record->paragraph_defaults;
    size_t cap_first = end;
    size_t cap_end = end;
    unsigned cap_lines = 0;
    const litryn_typography_context *cap_context = NULL;
    if (capped(&input) && !head->open)
    {
        const unsigned letters = defaults->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS)
                                     ? defaults->drop_cap_letters
                                     : 1;
        size_t i = paragraph->first_grapheme;
        while (i < end && !graphemes[i].hard_break &&
               scalars[graphemes[i].first_scalar].kind == LITRYN_TEXT_ITEM_SUPPRESSED_ORDINARY)
        {
            ++i;
        }
        cap_first = i;
        while (i < end && i - cap_first < letters && !graphemes[i].hard_break &&
               scalars[graphemes[i].first_scalar].kind == LITRYN_TEXT_ITEM_TEXT &&
               *text_of(b, graphemes[i].logical_start, 1) != '\t')
        {
            ++i;
        }
        cap_end = i;
        if (tail->open && (i == end || graphemes[i].logical_start > edge_of(b, TAIL)))
        {
            b->failed |= 1u << TAIL; /* It may take more letters than stand before the kept end. */
            return LITRYN_OK;
        }
        if (cap_end == cap_first)
        {
            cap_first = cap_end = end;
        }
        else if (!b->request->strut)
        {
            /* A cap is sized by its paragraph's strut: without one, refused where it stands. */
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
                          graphemes[cap_first].logical_start,
                          graphemes[cap_end - 1].logical_start +
                              graphemes[cap_end - 1].logical_length -
                              graphemes[cap_first].logical_start);
        }
        else
        {
            cap_lines = defaults->drop_cap;
            cap_context =
                litryn_typography_cap_context(b->input.typography, defaults, input.context);
            if (defaults->cap_from_scope && !cap_context)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    for (size_t i = paragraph->first_grapheme; i < end; ++i)
    {
        litryn_typesetting_grapheme *g = &graphemes[i];
        const litryn_typesetting_scalar first = scalars[g->first_scalar];
        const bool cap = i >= cap_first && i < cap_end;
        if (g->hard_break)
        {
            TRY(finish_both(b, &pending, &note));
            context_start = g->logical_start + g->logical_length;
            scan = g->first_scalar + g->scalar_count;
            context_end = context_start;
            continue;
        }
        /* Each scalar participates in context-boundary discovery once. */
        if (context_end == context_start)
        {
            while (scan < paragraph->first_scalar + paragraph->scalar_count &&
                   scalars[scan].kind != LITRYN_TEXT_ITEM_HARD_BREAK)
            {
                ++scan;
            }
            context_end = scan < paragraph->first_scalar + paragraph->scalar_count
                              ? scalars[scan].logical_start
                          : tail->open ? tail->edge.context_end + tail->moved
                                       : paragraph->logical_start + paragraph->logical_length;
        }
        /* Its first line's text takes its contexts' twins (LANGUAGE §4). */
        b->twin = g->logical_start < b->first_line_end;
        /* A soft hyphen (U+00AD) is set in the style of the text before it, its word's left part,
         * so the hyphen it shows at a line's end takes that part's face (LANGUAGE §6): past a
         * tab, an object, a cap, a script, raised or lowered text or the paragraph's start, its
         * own, so the hyphen stands on the line's baseline at the text's size. */
        size_t item = first.item;
        if (first.value == 0xad && g->scalar_count == 1 && first.kind == LITRYN_TEXT_ITEM_TEXT &&
            i > paragraph->first_grapheme && !(i - 1 >= cap_first && i - 1 < cap_end))
        {
            const litryn_typesetting_grapheme *left = &graphemes[i - 1];
            const litryn_typesetting_scalar before = scalars[left->first_scalar];
            if (!left->hard_break && before.kind == LITRYN_TEXT_ITEM_TEXT &&
                *text_of(b, left->logical_start, 1) != '\t')
            {
                litryn_typesetting_key left_key;
                TRY(key_at(b, before.item, &left_key));
                const litryn_quantity_length raised = left_key.baseline_shift;
                if (left_key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
                    !left_key.shift.numerator && !raised.absolute.numerator && !raised.em.numerator)
                {
                    item = before.item;
                }
            }
        }
        /* One context gives one key: only a different context is compared by value. */
        const size_t context = litryn_text_item_at(&b->input, &b->item_at, item).context;
        litryn_typesetting_key key;
        TRY(key_at(b, item, &key));
        if (head->open && i == paragraph->first_grapheme &&
            head->edge.run->key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
            key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL)
        {
            b->failed |= 1u << HEAD;
            return LITRYN_OK;
        }
        /* A grapheme is set whole in its first scalar's key, level and script: a mark whose style
         * differs from its base's (a span whose text opens with it) is shaped with its base, in the
         * base's face and size, so the face's mark attachment keeps the two together
         * (TEXT_COMPOSITION "Paragraph analysis"), and a letter of another script goes with the
         * sign that takes it in (an Arabic number sign). */
        if (cap && i == cap_first)
        {
            /* The cap's text: the face and size its letters have on their own. */
            litryn_typesetting_font text_font;
            TRY(font_alone(b, g, key, (litryn_typesetting_face){0}, &text_font));
            if (!text_font.found)
            {
                TRY(finish_both(b, &pending, &note));
                return refuse(b, LITRYN_TYPESETTING_FONT_UNAVAILABLE, g->logical_start,
                              g->logical_length);
            }
            b->cap_text_face = text_font.face;
            b->cap_text_size = key.size;
        }
        if (cap && cap_context)
        {
            /* Its style's text over the paragraph's; its size is the cap's own. */
            const litryn_typography_values *v = cap_context->values;
            key = (litryn_typesetting_key){.family = v->font_family,
                                           .language = v->language,
                                           .size = key.size,
                                           .weight = v->weight,
                                           .width = v->width,
                                           .style = v->style,
                                           .features_on = v->features_on,
                                           .features_off = v->features_off,
                                           .features = v->features};
        }
        /* Small capitals the face lacks are synthesized letter by letter (small_capital). */
        bool small = false;
        if (!cap && first.kind == LITRYN_TEXT_ITEM_TEXT && g->logical_length &&
            *text_of(b, g->logical_start, 1) != '\t' &&
            (key.features_on & ((UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP) |
                                (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_C2SC))))
        {
            litryn_typesetting_font own_font;
            TRY(font_alone(b, g, key, (litryn_typesetting_face){0}, &own_font));
            if (own_font.found)
            {
                TRY(small_capital(b, g, own_font.face, &key, &small));
            }
        }
        /* Whether it is of the pending run's text. */
        bool alike = false;
        if (pending.active)
        {
            const litryn_run_text before = {pending.context, &pending.request.key,
                                            pending.request.level, pending.request.script};
            const bool same = pending.context == context && pending.first_line == b->twin &&
                              pending.small == small;
            const litryn_run_text text = {context, same ? before.key : &key, first.level,
                                          first.script};
            TRY(litryn_run_goes_on(b->input.typography, &b->input.near->contexts, &before, &text,
                                   &alike));
        }
        /* A tab is a run of its own, so its line can set its advance alone; so is an inline
         * object, whose advance is its width. */
        const bool tab = g->logical_length == 1 && *text_of(b, g->logical_start, 1) == '\t';
        const bool object = first.kind == LITRYN_TEXT_ITEM_OBJECT;
        /* A margin note in its line between letters of one run's text joins it (note_joins). */
        const litryn_text_object *held =
            object ? litryn_text_sequence_object_holding(b->input.chunks, g->logical_start, NULL)
                   : NULL;
        const bool joining =
            held && held->margin && alike && !note.active && !cap && !small && !pending.tab &&
            !pending.object && !pending.cap && !pending.small && first.level % 2 == 0 &&
            pending.request.key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
            g->logical_length == 3 && note_before(scalars[g->first_scalar - 1].value);
        const bool goes_on = alike && !tab && !pending.tab && (!object || joining) &&
                             !pending.object && (pending.cap != 0) == cap;
        const litryn_typesetting_face before =
            goes_on && !object ? pending.request.face : (litryn_typesetting_face){0};
        if (pending.active && !goes_on)
        {
            TRY(finish_both(b, &pending, &note));
        }
        pending_run fresh = {.active = true,
                             .first_line = b->twin,
                             .tab = tab,
                             .object = object,
                             .cap = cap ? (unsigned char)cap_lines : 0,
                             .small = small,
                             .context = context,
                             .first_scalar = g->first_scalar,
                             /* Its text is read when it is shaped (with_text). */
                             .request = {.logical_start = g->logical_start,
                                         .context_start = context_start,
                                         .context_length = context_end - context_start,
                                         .beginning = g->logical_start == context_start,
                                         .key = key,
                                         .level = first.level,
                                         .direction = first.level % 2 == 0 ? LITRYN_TYPESETTING_LTR
                                                                           : LITRYN_TYPESETTING_RTL,
                                         .script = first.script}};
        TRY(key_text(b, key, &fresh.request.family, &fresh.request.language));
        TRY(litryn_typesetting_key_features(b->input.typography, &key, &fresh.request.features));
        litryn_typesetting_font font;
        ++b->report.work.fallback_calls;
        if (object)
        {
            /* Its font is its text's for a space (finish_run shapes it as one). */
            litryn_typesetting_scalar blank = scalars[g->first_scalar];
            blank.value = ' ';
            blank.kind = LITRYN_TEXT_ITEM_TEXT;
            blank.logical_length = 1;
            litryn_typesetting_shape_request text = fresh.request;
            if (held && held->math)
            {
                TRY(math_font(b, held, text, &blank, before, &font));
            }
            else
            {
                TRY(litryn_run_font(b->request->resolve_font, b->request->font_user, &text,
                                    (const unsigned char *)" ", &blank, 1, before, &font));
            }
        }
        else
        {
            TRY(litryn_run_font(b->request->resolve_font, b->request->font_user, &fresh.request,
                                text_of(b, g->logical_start, g->logical_length),
                                scalars + g->first_scalar, g->scalar_count, before, &font));
        }
        if (!font.found)
        {
            TRY(finish_both(b, &pending, &note));
            return refuse(b,
                          held && held->math ? LITRYN_TYPESETTING_MATH_UNAVAILABLE
                                             : LITRYN_TYPESETTING_FONT_UNAVAILABLE,
                          g->logical_start, g->logical_length);
        }
        fresh.request.face = font.face;
        fresh.request.font_token = font.token;
        g->face = font.face;
        if (b->face_asked && b->twin && b->face_kept && !object && !cap &&
            first.kind == LITRYN_TEXT_ITEM_TEXT)
        {
            /* The face its plain text would take: an automatic hyphen at the first line's end
             * joins the two (the prose policy hyphenates within one face). */
            b->twin = false;
            litryn_typesetting_key plain;
            const litryn_result keyed = key_at(b, item, &plain);
            b->twin = true;
            TRY(keyed);
            litryn_typesetting_font own;
            TRY(font_alone(b, g, plain, before, &own));
            b->face_kept = own.found && own.face.value == font.face.value;
        }
        if (pending.active && font.face.value != pending.request.face.value)
        {
            TRY(finish_both(b, &pending, &note));
        }
        if (joining && pending.active)
        {
            /* Held until the text after it shows whether it joins (note_after). */
            note = fresh;
            note.scalar_count = g->scalar_count;
            note.request.logical_length = g->logical_length;
            note.request.ending = g->logical_start + g->logical_length == context_end;
            continue;
        }
        if (note.active)
        {
            if (note_after(scalars[note.first_scalar - 1].value, first.value))
            {
                ++pending.notes;
                pending.scalar_count += note.scalar_count;
                note.active = false;
            }
            else
            {
                TRY(finish_both(b, &pending, &note));
            }
        }
        const bool kept = tail->open && g->logical_start == edge_of(b, TAIL);
        if (kept &&
            (pending.active != tail->edge.inside || font.face.value != tail->edge.run->face.value))
        {
            b->failed |= 1u << TAIL;
            return LITRYN_OK;
        }
        if (kept && !pending.active)
        {
            return LITRYN_OK;
        }
        if (!pending.active)
        {
            pending = fresh;
        }
        else if (!pending.scalar_count)
        {
            pending = fresh; /* The run the kept start ends in goes on. */
            pending.on = true;
        }
        pending.probe |= kept;
        pending.scalar_count += g->scalar_count;
        pending.request.logical_length =
            g->logical_start + g->logical_length - pending.request.logical_start;
        pending.request.ending = g->logical_start + g->logical_length == context_end;
    }
    b->failed |= (unsigned)(tail->open && !pending.probe) << TAIL;
    return b->failed ? LITRYN_OK : finish_both(b, &pending, &note);
}

/* The mark made for paragraph i, one of those being shaped; NULL for none. */
static litryn_shape_mark *mark_of(const builder *b, size_t i)
{
    const size_t at = i - b->signed_from;
    return i >= b->signed_from && at < b->marks.length
               ? ((litryn_shape_mark *const *)b->marks.data)[at]
               : NULL;
}

/* Whether paragraph i sets its first line in a style (LANGUAGE §4): text in a scope with one,
 * not a list's marker, an object or an empty line. */
static bool first_lined(const builder *b, size_t i)
{
    const litryn_text_paragraph p_at = litryn_text_paragraph_get(&b->input, i);
    const litryn_text_paragraph *p = &p_at;
    return p->record->paragraph_defaults->first_line_from_scope &&
           p->record->kind == LITRYN_TEXT_PARAGRAPH_TEXT && !p->record->list_marker &&
           !p->record->object && !p->record->transient;
}

/* A paragraph's direction (LANGUAGE §6): its composition's `direction` where one is written,
 * else the request's. */
static litryn_typesetting_direction paragraph_direction(const builder *b,
                                                        const litryn_text_paragraph *input)
{
    const litryn_composition_spec *c = &input->record->paragraph_composition;
    if (!c->present || c->direction == LITRYN_COMPOSITION_FROM_TEXT)
    {
        return b->request->direction;
    }
    return c->direction == LITRYN_COMPOSITION_RTL ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
}

/* How much of paragraph `p` its drop cap takes, from its start; zero for none. */
static size_t cap_of(const litryn_typesetting_view *v, const litryn_typesetting_paragraph *p)
{
    size_t first;
    size_t end;
    litryn_typesetting_cap_runs(v, p, &first, &end);
    if (first == end)
    {
        return 0;
    }
    const litryn_typesetting_run_view last = litryn_typesetting_run_at(v, end - 1);
    return last.logical_start + last.logical_length - p->logical_start;
}

/* How much of a paragraph stands in its first line's style, from its start. */
static size_t styled_of(const litryn_typesetting_paragraph *p)
{
    return p->first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE ? 0 : p->first_line;
}

/* What paragraph `p`, `input` now, keeps at end k of paragraph `was` of the earlier shaping,
 * SIZE_MAX for none: the text it has in common with it, in one style only. A drop cap is kept at
 * the paragraph's start alone, where both have the same. A list's marker is kept whole or not at
 * all: what shows one of its digits depends on the characters beside it (name_digits). */
static litryn_result end_of(builder *b, const litryn_text_paragraph *input,
                            const litryn_typesetting_paragraph *p, size_t k, size_t was,
                            paragraph_end *end)
{
    *end = (paragraph_end){0};
    const litryn_shape_mark *mark = mark_of(b, p->input_paragraph);
    if (!b->prior || !mark || !input->logical_length || was == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_shape_mark *old = litryn_shape_mark_at(&b->previous->marks, was);
    const litryn_typesetting_paragraph from = litryn_typesetting_paragraph_at(b->prior, was);
    const bool same_cap = old->cap_length == mark->cap_length &&
                          !memcmp(old->bytes + old->cap, mark->bytes + mark->cap, mark->cap_length);
    if (old->epoch != mark->epoch || !from.run_count || from.policy != p->policy ||
        (k == HEAD && !same_cap))
    {
        return LITRYN_OK;
    }
    const size_t cap = cap_of(b->prior, &from);
    size_t left = from.logical_length;
    size_t most = input->logical_length;
    if (k == TAIL)
    {
        /* Past what the start keeps, a cap and the first lines' styles. */
        const paragraph_end *head = &b->ends[HEAD];
        const size_t start = head->bytes && head->was.input_paragraph == was ? head->bytes : 0;
        const size_t own = cap > styled_of(&from) ? cap : styled_of(&from);
        left -= start > own ? start : own;
        most -= head->bytes > styled_of(p) ? head->bytes : styled_of(p);
        most -= most && !same_cap && capped(input); /* A letter at least for its own. */
    }
    litryn_shape_text texts[2];
    TRY_PLAIN(litryn_shape_text_of(old, &b->items[0], &texts[0]));
    TRY_PLAIN(litryn_shape_text_of(mark, &b->items[1], &texts[1]));
    size_t apart[2];
    *end = (paragraph_end){.was = from,
                           .cap = cap,
                           .moved = input->logical_start - from.logical_start,
                           .bytes = litryn_shape_text_common(&texts[0], &texts[1], k == TAIL, false,
                                                             left < most ? left : most, apart)};
    end->items = input->first_item - from.first_item;
    if (k == TAIL)
    {
        end->moved += input->logical_length - from.logical_length;
        end->items += input->item_count - apart[1] - old->item_count + apart[0];
    }
    if (input->record->list_marker &&
        (end->bytes < input->logical_length || end->bytes < from.logical_length))
    {
        *end = (paragraph_end){0};
    }
    return LITRYN_OK;
}

/* What it keeps at end k: of paragraphs `was` of the earlier shaping, that of the one it has most
 * in common with there. */
static litryn_result find_end(builder *b, const litryn_text_paragraph *input,
                              const litryn_typesetting_paragraph *p, size_t k,
                              const size_t was[CANDIDATES])
{
    b->ends[k] = (paragraph_end){0};
    for (size_t c = 0; c < CANDIDATES && b->ends[k].bytes < input->logical_length; ++c)
    {
        size_t before = 0;
        while (was[before] != was[c])
        {
            ++before;
        }
        if (before < c)
        {
            continue; /* It was compared. */
        }
        paragraph_end end;
        TRY_PLAIN(end_of(b, input, p, k, was[c], &end));
        b->ends[k] = !c || end.bytes > b->ends[k].bytes ? end : b->ends[k];
    }
    return LITRYN_OK;
}

/* ---- First lines in a style of their own (LANGUAGE §4). ---- */

/* How much of its opening a probe styles at first, and after one that showed too little. */
#define OPENING 1024u

static size_t farther(size_t styled)
{
    return styled > SIZE_MAX / 4 ? SIZE_MAX : 4 * styled;
}

/* Where an opening of `least` bytes or more ends, from the paragraph's start: at a place apart
 * (litryn_shape_apart), or where the paragraph's first segment ends, after its first hard break or
 * with it (`whole`). */
static size_t opening_end(builder *b, const litryn_text_paragraph *input, size_t least, bool *whole)
{
    litryn_utf8_decoder decoder = {.valid = true};
    litryn_u32 before = 0;
    size_t start = 0;
    size_t at = 0;
    *whole = true;
    for (size_t k = 0; k < input->item_count; ++k)
    {
        const litryn_text_item item =
            litryn_text_item_at(&b->input, &b->item_at, input->first_item + k);
        const unsigned char *bytes = text_of(b, item.logical_start, item.logical_length);
        const size_t first = item.logical_start - input->logical_start;
        const size_t end = first + item.logical_length;
        for (; at < end; ++at)
        {
            if (litryn_utf8_decode_byte(&decoder, bytes[at - first]))
            {
                const litryn_u32 c = litryn_utf8_decoded_scalar(&decoder);
                if (start >= least && litryn_shape_apart(before, c))
                {
                    *whole = false;
                    return start;
                }
                before = c;
                start = at + 1;
            }
        }
        if (item.kind == LITRYN_TEXT_ITEM_HARD_BREAK)
        {
            return end;
        }
    }
    return input->logical_length;
}

/* Paragraph `p` is a probe, `least` bytes of its opening or more in its first line's style. It is
 * shaped from its start, where every letter's face is asked for. */
static void probe_opening(builder *b, const litryn_text_paragraph *input, size_t least,
                          litryn_typesetting_paragraph *p)
{
    const litryn_shape_mark *mark = mark_of(b, p->input_paragraph);
    b->face_asked = !mark || mark->refaced;
    p->first_line = opening_end(b, input, least, &b->whole);
    p->first_line_probe = true;
    const size_t past = input->logical_length - p->first_line;
    b->ends[HEAD] = (paragraph_end){0};
    if (b->ends[TAIL].bytes > past)
    {
        b->ends[TAIL].bytes = past;
        b->ends[TAIL].open = false;
    }
}

/* How much of its text chose the line the caller chose in a probe (litryn_shape_mark.read); zero
 * where what follows the text styled could still have a say. */
static size_t chosen_by(const litryn_typesetting_view *v,
                        const litryn_typesetting_paragraph *probed,
                        const litryn_typesetting_first_line *line)
{
    if (line->styled == LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return 0;
    }
    const size_t read = litryn_shape_decided(v, probed, probed->logical_start + line->read);
    if (read <= probed->first_line)
    {
        return read;
    }
    if (probed->first_line == probed->logical_length)
    {
        return SIZE_MAX;
    }
    const size_t last =
        litryn_typesetting_scalar_lower(v, probed->logical_start + probed->first_line) - 1;
    return litryn_typesetting_scalar_at(v, last).kind == LITRYN_TEXT_ITEM_HARD_BREAK
               ? probed->first_line
               : 0;
}

/* Whether the first line's end that the kept start of paragraph i had stands: the text up to
 * where it was chosen by is there, in the same styles, and so is all else it was chosen by. */
static bool line_stands(const builder *b, const litryn_text_paragraph *input, size_t i)
{
    const paragraph_end *head = &b->ends[HEAD];
    const litryn_shape_mark *mark = mark_of(b, i);
    if (!head->bytes || mark->form == SIZE_MAX || !styled_of(&head->was) ||
        head->was.first_line_probe)
    {
        return false;
    }
    const litryn_shape_mark *old =
        litryn_shape_mark_at(&b->previous->marks, head->was.input_paragraph);
    const bool all =
        head->bytes == input->logical_length && head->bytes == head->was.logical_length;
    return (all || head->bytes >= old->read) && (old->refaced || !mark->refaced) &&
           old->line_length == mark->line_length &&
           !memcmp(old->bytes + old->line, mark->bytes + mark->line, mark->line_length);
}

/* Where paragraph `p` sets its first line in a style: to the end the caller chose, or the one that
 * stands; else it is a probe. What it keeps at its start ends where the two styles part. */
static litryn_result set_first_line(builder *b, const litryn_text_paragraph *input,
                                    litryn_typesetting_paragraph *p)
{
    const size_t i = p->input_paragraph;
    paragraph_end *head = &b->ends[HEAD];
    b->face_asked = false;
    if (first_lined(b, i))
    {
        litryn_shape_mark *mark = mark_of(b, i);
        if (!b->request->first_line)
        {
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY, input->logical_start,
                          input->logical_length);
        }
        if (b->request->retain && (!mark || mark->form == SIZE_MAX))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t least = OPENING;
        size_t shown = SIZE_MAX;
        size_t read = 0;
        if (b->chosen_count && b->chosen->paragraph == i)
        {
            const litryn_typesetting_first_line line = *b->chosen++;
            --b->chosen_count;
            const litryn_typesetting_view v = view_of(b->previous);
            const litryn_typesetting_paragraph probed = litryn_typesetting_paragraph_at(&v, i);
            read = chosen_by(&v, &probed, &line);
            shown = probed.first_line;
            least = farther(shown);
            p->first_line = line.styled;
            if (read && line.styled > shown)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (line_stands(b, input, i))
        {
            read = litryn_shape_mark_at(&b->previous->marks, head->was.input_paragraph)->read;
            p->first_line = head->was.first_line;
        }
        if (!read)
        {
            probe_opening(b, input, least, p);
            /* With all of its first segment styled there is a line to choose. */
            return p->first_line == shown ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
        }
        if (mark)
        {
            mark->read = read;
        }
    }
    const size_t was = styled_of(&head->was);
    const size_t now = styled_of(p);
    if (was != now && head->bytes > (was < now ? was : now))
    {
        head->bytes = was < now ? was : now;
    }
    return LITRYN_OK;
}

/* An edge for each end of paragraph `now` that has some text and none yet, or one that did not
 * hold: the next then lies at least twice as far in. */
static void find_edges(builder *b, const litryn_text_paragraph *input,
                       const litryn_typesetting_paragraph *now)
{
    for (size_t k = 0; k < ENDS; ++k)
    {
        paragraph_end *end = &b->ends[k];
        const litryn_typesetting_paragraph *p = &end->was;
        const size_t limit =
            p->logical_start + (k == HEAD ? end->bytes : p->logical_length - end->bytes);
        if (b->failed >> k & 1u)
        {
            const size_t byte = end->edge.cut.byte;
            const size_t reached = k == HEAD ? limit - byte : byte - limit;
            end->reach = reached < 8 ? 16 : 2 * reached;
        }
        else if (end->open || !end->bytes)
        {
            continue;
        }
        else if (k == TAIL && (end->bytes == p->logical_length - styled_of(p) ||
                               end->bytes == input->logical_length - styled_of(now)))
        {
            end->reach = 1; /* Where a first line's style ends, one text alone starts a run. */
        }
        unsigned char beside = 0;
        if (end->bytes < input->logical_length)
        {
            const size_t at = k == HEAD ? end->bytes : input->logical_length - end->bytes - 1;
            beside = *text_of(b, input->logical_start + at, 1);
        }
        end->open =
            k == HEAD ? litryn_shape_edge_before(b->prior, p, limit, end->reach, beside, &end->edge)
                      : litryn_shape_edge_after(b->prior, p, limit, end->reach, beside, &end->edge);
        if (k == HEAD && end->cap && end->open && end->edge.cut.byte <= p->logical_start + end->cap)
        {
            end->open = false;
            end->bytes = 0;
        }
    }
    b->failed = 0;
}

/* The first scalar supplies a grapheme's language, even where a soft hyphen
 * takes the preceding face. Index only the records being made, including the
 * edges copied from the old text. A kept row has already proved these values. */
static void group_languages(builder *b, const litryn_typesetting_paragraph *p)
{
    litryn_typesetting_grapheme *graphemes = b->result->graphemes.data;
    const litryn_typesetting_scalar *scalars = b->result->scalars.data;
    size_t next = 0;
    litryn_u32 n = 0;
    for (size_t i = p->first_grapheme + p->grapheme_count; i > p->first_grapheme;)
    {
        litryn_typesetting_grapheme *g = &graphemes[--i];
        if (g->hard_break)
        {
            n = 0;
            g->language_count = 1;
            continue;
        }
        const size_t item = scalars[g->first_scalar].item;
        const size_t context = litryn_text_item_at(&b->input, &b->item_at, item).context;
        n = context == next ? n + 1 : 1;
        g->language_count = n;
        next = context;
    }
}

/* A paragraph's text shaped but for what its open ends keep (b->failed: where their edges hold),
 * its records those made and those copied from the rows its edges cut, as `part`. */
static litryn_result shape_between(builder *b, const litryn_text_paragraph *input,
                                   litryn_typesetting_paragraph text, litryn_shape_part *part)
{
    litryn_typesetting_result *r = b->result;
    litryn_vector *const records[] = {&r->scalars, &r->graphemes, &r->glyphs, &r->clusters};
    const paragraph_end *head = &b->ends[HEAD];
    const paragraph_end *tail = &b->ends[TAIL];
    const size_t end = input->logical_start + input->logical_length;
    litryn_shape_cut copied[ENDS] = {{0}, {0}};
    *part = (litryn_shape_part){.made = text};
    litryn_typesetting_paragraph *made = &part->made;
    made->first_scalar = r->scalars.length;
    made->first_grapheme = r->graphemes.length;
    made->first_run = r->runs.length;
    made->first_glyph = r->glyphs.length;
    made->first_cluster = r->clusters.length;
    if (head->open || tail->open)
    {
        litryn_shape_rows_around(&b->previous->rows, head->open ? &head->edge.cut : NULL,
                                 head->was.input_paragraph, tail->open ? &tail->edge.cut : NULL,
                                 tail->was.input_paragraph, part, copied);
        part->before.item += head->items;
        part->after.item += tail->items;
    }
    size_t start = input->logical_start;
    size_t item = input->first_item;
    size_t character = 0;
    if (head->open)
    {
        made->logical_start = copied[HEAD].byte + head->moved;
        part->on = copied[HEAD].run
                       ? litryn_typesetting_run_at(b->prior, copied[HEAD].run - 1).record
                       : NULL;
        TRY(litryn_shape_copy(b->prior, &copied[HEAD], &head->edge.cut, head->moved, head->items,
                              &r->runs, records));
        start = edge_of(b, HEAD);
        item = head->edge.cut.item + head->items;
        /* The first changed character may now belong to the item before it. */
        if (start == input->logical_start + head->bytes && item > input->first_item)
        {
            --item;
        }
        character = head->edge.cut.record[LITRYN_TYPESETTING_SCALARS] - head->was.first_scalar;
    }
    TRY(decode(b, input, start, tail->open ? tail->edge.probe + tail->moved : end, item, &text));
    TRY(take_analysis(b, character,
                      (litryn_typesetting_scalar *)r->scalars.data + text.first_scalar,
                      text.scalar_count));
    b->first_line_end = input->logical_start + styled_of(&text);
    b->face_kept = text.first_line_probe;
    b->has_cap = false;
    const litryn_result shaped = shape_paragraph(b, &text);
    made->has_cap = head->open ? head->was.has_cap : b->has_cap;
    made->first_line_face_kept = b->face_kept;
    b->twin = false;
    TRY(shaped);
    size_t made_end = end;
    if (tail->open)
    {
        /* What showed how the text joins its kept end is there. */
        const size_t edge = edge_of(b, TAIL);
        const litryn_typesetting_grapheme *graphemes = r->graphemes.data;
        while (graphemes[r->graphemes.length - 1].logical_start >= edge)
        {
            r->scalars.length = graphemes[--r->graphemes.length].first_scalar;
        }
        TRY(litryn_shape_copy(b->prior, &tail->edge.cut, &copied[TAIL], tail->moved, tail->items,
                              &r->runs, records));
        made_end = copied[TAIL].byte + tail->moved;
    }
    made->logical_length = made_end - made->logical_start;
    made->scalar_count = r->scalars.length - made->first_scalar;
    made->grapheme_count = r->graphemes.length - made->first_grapheme;
    made->run_count = r->runs.length - made->first_run;
    made->glyph_count = r->glyphs.length - made->first_glyph;
    made->cluster_count = r->clusters.length - made->first_cluster;
    group_languages(b, made);
    return LITRYN_OK;
}

const litryn_typesetting_origin *litryn_typesetting_origin_at(const litryn_typesetting_result *r,
                                                              size_t i)
{
    return i < r->marks.count ? &litryn_shape_mark_at(&r->marks, i)->origin : NULL;
}

litryn_result litryn_typesetting_hold(const litryn_typesetting_result *r,
                                      litryn_typesetting_held *out)
{
    *out = (litryn_typesetting_held){0};
    litryn_result status = litryn_blocks_init_shared(&out->rows, &r->rows);
    if (status == LITRYN_OK && r->marks.count)
    {
        status = litryn_blocks_init_shared(&out->marks, &r->marks);
    }
    if (status != LITRYN_OK)
    {
        litryn_typesetting_let_go(out);
    }
    return status;
}

void litryn_typesetting_let_go(litryn_typesetting_held *held)
{
    litryn_blocks_destroy(&held->rows);
    litryn_blocks_destroy(&held->marks);
    *held = (litryn_typesetting_held){0};
}

litryn_u64 litryn_typesetting_held_id(const litryn_typesetting_held *held, size_t i)
{
    return i < held->marks.count ? litryn_shape_mark_at(&held->marks, i)->origin.id : 0;
}

/* The records taken from one end of the earlier paragraph, whether shared or copied. Of a probe,
 * which no other shaping is made from, those that it took itself, as that one's. */
static void kept_extent(const builder *b, size_t which, litryn_shape_kept rows,
                        litryn_typesetting_extent *out)
{
    const paragraph_end *end = &b->ends[which];
    if (!end->open)
    {
        return;
    }
    const litryn_typesetting_paragraph *p = &end->was;
    const litryn_shape_cut *cut = &end->edge.cut;
    const size_t first[] = {p->first_scalar, p->first_grapheme, p->first_glyph, p->first_cluster,
                            p->first_run};
    const size_t count[] = {p->scalar_count, p->grapheme_count, p->glyph_count, p->cluster_count,
                            p->run_count};
    for (size_t k = 0; k <= LITRYN_TYPESETTING_KINDS; ++k)
    {
        const size_t n = (k == LITRYN_TYPESETTING_KINDS ? cut->run : cut->record[k]) - first[k];
        if (n > count[k] || (which == TAIL ? count[k] - n : n) > UINT32_MAX)
        {
            return; /* No proof. The record comparison remains exact. */
        }
        out->count[k] = (litryn_u32)(which == TAIL ? count[k] - n : n);
    }
    out->rows = rows.to - rows.from > UINT32_MAX ? 0 : (litryn_u32)(rows.to - rows.from);
    const litryn_typesetting_origin *origin =
        &litryn_shape_mark_at(&b->previous->marks, p->input_paragraph)->origin;
    out->id = origin->id;
    if (b->choosing)
    {
        const litryn_typesetting_extent *of = which == HEAD ? &origin->head : &origin->tail;
        out->id = of->id;
        out->rows = out->rows < of->rows ? out->rows : of->rows;
        for (size_t k = 0; k <= LITRYN_TYPESETTING_KINDS; ++k)
        {
            out->count[k] = out->count[k] < of->count[k] ? out->count[k] : of->count[k];
        }
    }
}

/* The earlier rows that the records made for a part take the place of, where the paragraph's text
 * is theirs but for which digits it has: a number in it became another one. */
static litryn_result find_said(builder *b, const litryn_text_paragraph *input, size_t i,
                               litryn_shape_part *part)
{
    const paragraph_end *head = &b->ends[HEAD];
    const paragraph_end *tail = &b->ends[TAIL];
    const litryn_shape_mark *mark = mark_of(b, i);
    const size_t was = head->was.input_paragraph;
    const size_t length = input->logical_length;
    if (!mark || !length || head->was.logical_length != length ||
        tail->was.logical_length != length || tail->was.input_paragraph != was)
    {
        return LITRYN_OK;
    }
    litryn_shape_text texts[2];
    size_t apart[2];
    TRY_PLAIN(litryn_shape_text_of(litryn_shape_mark_at(&b->previous->marks, was), &b->items[0],
                                   &texts[0]));
    TRY_PLAIN(litryn_shape_text_of(mark, &b->items[1], &texts[1]));
    if (litryn_shape_text_common(&texts[0], &texts[1], false, true, length, apart) == length)
    {
        const litryn_blocks *rows = &b->previous->rows;
        part->said_from = head->open ? part->before.to : litryn_shape_rows_paragraph(rows, was);
        part->said_to = tail->open ? part->after.from : litryn_shape_rows_paragraph(rows, was + 1);
    }
    return LITRYN_OK;
}

/* Paragraph i, made of what it keeps at its ends (find_end) and the text between them, shaped
 * again until its edges hold. */
static litryn_result shape_one(builder *b, const litryn_text_paragraph *input,
                               litryn_typesetting_paragraph p, litryn_shape_part *part)
{
    litryn_typesetting_result *r = b->result;
    litryn_vector *const records[] = {&r->runs, &r->scalars, &r->graphemes, &r->glyphs,
                                      &r->clusters};
    size_t lengths[sizeof(records) / sizeof(*records)];
    for (size_t k = 0; k < sizeof(records) / sizeof(*records); ++k)
    {
        lengths[k] = records[k]->length;
    }
    size_t *kept = &b->report.work.kept_clusters;
    for (size_t k = 0; k < ENDS; ++k)
    {
        const paragraph_end *end = &b->ends[k];
        if (input->logical_length && end->bytes == input->logical_length &&
            end->bytes == end->was.logical_length &&
            end->items == input->first_item - end->was.first_item && !p.first_line_probe &&
            !end->was.first_line_probe && styled_of(&end->was) == styled_of(&p))
        {
            /* The same text in the same items and styles, whatever else of it is another. */
            const litryn_blocks *rows = &b->previous->rows;
            const size_t was = end->was.input_paragraph;
            *part = (litryn_shape_part){.before = {.from = litryn_shape_rows_paragraph(rows, was),
                                                   .to = litryn_shape_rows_paragraph(rows, was + 1),
                                                   .item = input->first_item}};
            mark_of(b, p.input_paragraph)->origin =
                litryn_shape_mark_at(&b->previous->marks, was)->origin;
            *kept += end->was.cluster_count;
            return LITRYN_OK;
        }
    }
    b->failed = 0;
    do
    {
        find_edges(b, input, &p);
        for (size_t k = 0; k < sizeof(records) / sizeof(*records); ++k)
        {
            records[k]->length = lengths[k];
        }
        TRY_PLAIN(shape_between(b, input, p, part));
        /* Whether an automatic hyphen may end a first line every letter of its segment says, unless
         * none can have another face. */
        if (!b->failed && b->report.outcome == LITRYN_TYPESETTING_SHAPED && b->face_asked &&
            b->face_kept && !b->whole)
        {
            probe_opening(b, input, farther(p.first_line), &p);
            b->failed = 1u << ENDS;
        }
    } while (b->failed);
    TRY_PLAIN(find_said(b, input, p.input_paragraph, part));
    const paragraph_end *head = &b->ends[HEAD];
    const paragraph_end *tail = &b->ends[TAIL];
    litryn_shape_mark *mark = mark_of(b, p.input_paragraph);
    if (mark && b->request->ids)
    {
        TRY_PLAIN(litryn_record_id_take(b->request->ids, &mark->origin.id));
        kept_extent(b, HEAD, part->before, &mark->origin.head);
        kept_extent(b, TAIL, part->after, &mark->origin.tail);
    }
    const size_t clusters = LITRYN_TYPESETTING_CLUSTERS;
    *kept += head->open ? head->edge.cut.record[clusters] - head->was.first_cluster : 0;
    *kept += tail->open ? tail->was.first_cluster + tail->was.cluster_count -
                              tail->edge.cut.record[clusters]
                        : 0;
    return LITRYN_OK;
}

/* The paragraph of the shaping it is made of that the text's maker names as i's earlier one,
 * SIZE_MAX for none. */
static size_t named_before(const builder *b, size_t i)
{
    const litryn_edit_source *source = &b->request->source;
    const litryn_u64 from = b->result->lineage.from;
    return source->previous && from && from == b->previous->lineage.stamp
               ? source->previous(source->records, i)
               : SIZE_MAX;
}

/* The one of [first, end) as far from the last as number `left` from the last of those in their
 * place; SIZE_MAX for none. */
static size_t from_last(size_t first, size_t end, size_t left)
{
    return left <= end - first ? end - left : SIZE_MAX;
}

/* Paragraphs [from, to), which take the place of the earlier shaping's [prior, prior +
 * prior_count): as many of them each of its own; else each starts and ends as the one as far from
 * the first, the one as far from the last or the one named before it, whichever it has most in
 * common with there. Two joined start as the first and end as the second, and the words taken out
 * of a list's item are the item's again, whatever stood before them for its marker. */
static litryn_result shape_range(builder *b, size_t from, size_t to, size_t prior,
                                 size_t prior_count)
{
    const bool paired = prior_count == to - from;
    for (size_t i = from; i < to; ++i)
    {
        b->report.paragraph = i;
        const litryn_text_paragraph input = litryn_text_paragraph_get(&b->input, i);
        litryn_typesetting_paragraph p = {.input_paragraph = i,
                                          .logical_start = input.logical_start,
                                          .logical_length = input.logical_length,
                                          .policy = paragraph_direction(b, &input),
                                          .first_item = input.first_item,
                                          .first_line = LITRYN_TYPESETTING_FIRST_LINE_NONE};
        const size_t named = paired || !prior_count ? SIZE_MAX : named_before(b, i);
        const size_t was[CANDIDATES] = {
            i - from < prior_count ? prior + (i - from) : SIZE_MAX,
            paired ? SIZE_MAX : from_last(prior, prior + prior_count, to - i),
            named >= prior && named - prior < prior_count ? named : SIZE_MAX};
        litryn_shape_part part;
        TRY(find_end(b, &input, &p, HEAD, was));
        TRY(set_first_line(b, &input, &p));
        TRY(find_end(b, &input, &p, TAIL, was));
        TRY(analyze(b, &input, &p));
        if (styled_of(&p) && !p.first_line_probe && !b->choosing && !line_stands(b, &input, i))
        {
            probe_opening(b, &input, OPENING, &p); /* Other levels or scripts where it was read. */
        }
        if (p.first_line_probe)
        {
            ++b->report.work.first_line_probes;
            litryn_shape_mark *mark = mark_of(b, i);
            if (mark)
            {
                mark->bytes[mark->form] = 1; /* No later call keeps it for its signature. */
            }
        }
        TRY(shape_one(b, &input, p, &part));
        TRY(litryn_vector_append(&b->result->parts, &part, 1));
        ++b->report.work.paragraphs;
        if (b->result->scalars.length >= SHAPED_AT_ONCE)
        {
            TRY(place_rows(b));
        }
    }
    b->report.paragraph = LITRYN_TYPESETTING_NONE;
    return LITRYN_OK;
}

#define PUT(expression) \
    do \
    { \
        litryn_result put_ = (expression); \
        if (put_ != LITRYN_OK) \
        { \
            return put_; \
        } \
    } while (0)

/* What sign_all has signed of each values record it met, by its address, which within its one
 * typography store names one record (litryn_typography_context.values): `slots` an open-addressed
 * table, at most half full, of where in `bytes` each record's signature lies. */
typedef struct context_memo
{
    litryn_allocator allocator;

    struct memo_slot
    {
        const litryn_typography_values *values; /* NULL: empty. */
        size_t start, length;
    } *slots;

    size_t capacity, count;
    litryn_vector bytes;
} context_memo;

static void memo_destroy(context_memo *m)
{
    litryn_deallocate(m->allocator, m->slots, m->capacity * sizeof(*m->slots),
                      _Alignof(struct memo_slot));
    litryn_vector_destroy(&m->bytes);
}

static size_t memo_at(const context_memo *m, const litryn_typography_values *v)
{
    size_t at = (size_t)(((litryn_u64)(uintptr_t)v >> 4) * UINT64_C(0x9e3779b97f4a7c15) >> 32) &
                (m->capacity - 1);
    while (m->slots[at].values && m->slots[at].values != v)
    {
        at = (at + 1) & (m->capacity - 1);
    }
    return at;
}

/* Room for one more record: at most half full. */
static litryn_result memo_room(context_memo *m)
{
    if (m->count < m->capacity / 2)
    {
        return LITRYN_OK;
    }
    const size_t capacity = m->capacity ? m->capacity * 2 : 64;
    if (capacity > SIZE_MAX / sizeof(*m->slots))
    {
        return LITRYN_ERROR_LIMIT;
    }
    struct memo_slot *slots = NULL;
    PUT(litryn_allocate(m->allocator, capacity * sizeof(*slots), _Alignof(struct memo_slot),
                        (void **)&slots));
    memset(slots, 0, capacity * sizeof(*slots));
    const context_memo was = *m;
    m->slots = slots;
    m->capacity = capacity;
    for (size_t i = 0; i < was.capacity; ++i)
    {
        if (was.slots[i].values)
        {
            m->slots[memo_at(m, was.slots[i].values)] = was.slots[i];
        }
    }
    litryn_deallocate(m->allocator, was.slots, was.capacity * sizeof(*was.slots),
                      _Alignof(struct memo_slot));
    return LITRYN_OK;
}

/* A values record's shaping inputs by value (the typography store is rebuilt by every
 * realization): fonts, size, features, tracking, script position and transforms. */
static litryn_result sign_values(const builder *b, litryn_shape_signer *out,
                                 const litryn_typography_values *v)
{
    const char *family;
    const char *language;
    PUT(litryn_typography_get_text(b->input.typography, v->font_family, &family));
    PUT(litryn_typography_get_text(b->input.typography, v->language, &language));
    PUT(litryn_shape_sign_number(out, v->font_family.length));
    PUT(litryn_shape_sign_bytes(out, family, v->font_family.length));
    PUT(litryn_shape_sign_number(out, v->language.length));
    PUT(litryn_shape_sign_bytes(out, language, v->language.length));
    const litryn_quantity_rational size[] = {v->font_size.absolute, v->font_size.em};
    for (size_t k = 0; k < 2; ++k)
    {
        PUT(litryn_shape_sign_number(out, size[k].numerator));
        PUT(litryn_shape_sign_number(out, size[k].denominator));
        PUT(litryn_shape_sign_number(out, size[k].negative));
    }
    PUT(litryn_shape_sign_number(out, (litryn_u64)v->weight));
    PUT(litryn_shape_sign_number(out, (litryn_u64)v->width));
    PUT(litryn_shape_sign_number(out, (litryn_u64)v->style));
    PUT(litryn_shape_sign_number(out, v->features_on));
    PUT(litryn_shape_sign_number(out, v->features_off));
    /* Nor is tracking, but every width reads it. */
    PUT(litryn_shape_sign_number(out, v->tracking.numerator));
    PUT(litryn_shape_sign_number(out, v->tracking.denominator));
    PUT(litryn_shape_sign_number(out, v->tracking.negative));
    /* A prose script's position sets its glyphs or its size and shift. */
    PUT(litryn_shape_sign_number(out, v->position));
    /* The character transforms: a horizontal scale every width reads, the rest paint. */
    const litryn_quantity_rational transforms[] = {v->baseline_shift.absolute, v->baseline_shift.em,
                                                   v->horizontal_scale, v->vertical_scale,
                                                   v->slant};
    for (size_t k = 0; k < sizeof(transforms) / sizeof(*transforms); ++k)
    {
        PUT(litryn_shape_sign_number(out, transforms[k].numerator));
        PUT(litryn_shape_sign_number(out, transforms[k].denominator));
        PUT(litryn_shape_sign_number(out, transforms[k].negative));
    }
    /* Maths' face family (`math-font`) and the other OpenType features (`features`), each a
     * length and its bytes. */
    const litryn_typography_text texts[] = {v->math_font, v->features};
    for (size_t k = 0; k < 2; ++k)
    {
        const char *bytes = NULL;
        PUT(litryn_typography_get_text(b->input.typography, texts[k], &bytes));
        PUT(litryn_shape_sign_number(out, texts[k].length));
        PUT(litryn_shape_sign_bytes(out, bytes, texts[k].length));
    }
    return LITRYN_OK;
}

/* A values record's key by value (sign_values), signed once for every context pointing at it, as
 * its length and bytes. */
static litryn_result put_values(const builder *b, litryn_shape_signer *out,
                                const litryn_typography_values *values)
{
    context_memo *m = b->memo;
    PUT(memo_room(m));
    struct memo_slot *slot = &m->slots[memo_at(m, values)];
    if (!slot->values)
    {
        const size_t start = m->bytes.length;
        litryn_shape_signer w = {.out = &m->bytes};
        litryn_result made = sign_values(b, &w, values);
        made = made == LITRYN_OK ? litryn_shape_sign_end(&w) : made;
        if (made != LITRYN_OK)
        {
            m->bytes.length = start;
            return made;
        }
        *slot = (struct memo_slot){values, start, m->bytes.length - start};
        ++m->count;
    }
    PUT(litryn_shape_sign_number(out, slot->length));
    return litryn_shape_sign_bytes(out, (const unsigned char *)m->bytes.data + slot->start,
                                   slot->length);
}

/* A paragraph's tab stops, which its tabs carry (tab_stops_of), leaders included. */
static litryn_result sign_tabs(const builder *b, litryn_shape_signer *out,
                               const litryn_text_paragraph *input)
{
    litryn_tab_stops stops;
    if (!litryn_tab_table_stops(litryn_typography_tab_lists(b->input.typography),
                                litryn_publishing_tab_stops(input->record->paragraph_defaults),
                                &stops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_tab_words words = {0};
    for (litryn_u64 word = 0; litryn_tab_stops_word(&stops, &words, &word);)
    {
        PUT(litryn_shape_sign_number(out, word));
    }
    return LITRYN_OK;
}

/* What the line search keys a paragraph's plan by beyond its records, contexts and tab stops. */
static litryn_result sign_plan(litryn_shape_signer *out, const litryn_text_paragraph *input)
{
    PUT(litryn_shape_sign_number(out, (litryn_u64)input->record->kind |
                                          (litryn_u64)input->record->lone_placement << 16));
    const litryn_composition_spec *c = &input->record->paragraph_composition;
    PUT(litryn_shape_sign_number(out, c->present));
    if (c->present)
    {
        const litryn_u64 fields[] = {c->optimized,
                                     c->justify,
                                     (litryn_u64)c->placement | (c->left_page ? 8u : 0u),
                                     c->hyphenation,
                                     (litryn_u64)c->protrusion | (c->protrusion_amounts ? 2u : 0u),
                                     LITRYN_RANGE_STRETCH(c->word_spacing),
                                     LITRYN_RANGE_SHRINK(c->word_spacing),
                                     LITRYN_RANGE_STRETCH(c->glyph_scaling),
                                     LITRYN_RANGE_SHRINK(c->glyph_scaling),
                                     LITRYN_RANGE_STRETCH(c->letter_spacing),
                                     LITRYN_RANGE_SHRINK(c->letter_spacing),
                                     c->scoring[0],
                                     c->scoring[1],
                                     (litryn_u64)c->direction};
        PUT(litryn_shape_sign_numbers(out, fields, sizeof(fields) / sizeof(fields[0])));
        /* Desired values other than the defaults; a key without them is as it always was. */
        if (litryn_composition_desired(c))
        {
            const litryn_u64 desired[] = {
                (litryn_u64)(litryn_i64)c->word_spacing[LITRYN_RANGE_DESIRED],
                (litryn_u64)(litryn_i64)c->glyph_scaling[LITRYN_RANGE_DESIRED],
                (litryn_u64)(litryn_i64)c->letter_spacing[LITRYN_RANGE_DESIRED]};
            PUT(litryn_shape_sign_numbers(out, desired, sizeof(desired) / sizeof(desired[0])));
        }
        /* Its `protrusion-amounts` table by its content digest. */
        if (c->protrusion_amounts)
        {
            PUT(litryn_shape_sign_number(out, c->protrusion_amounts));
        }
    }
    return LITRYN_OK;
}

/* Its drop cap (LANGUAGE §4): its lines, letters and style, and its strut, which with its
 * fonts set the cap's size. */
static litryn_result sign_cap(const builder *b, const litryn_text_paragraph *input, size_t index,
                              litryn_shape_signer *out)
{
    const litryn_publishing_paragraph *p = input->record->paragraph_defaults;
    PUT(litryn_shape_sign_number(out, capped(input)));
    if (!capped(input))
    {
        return LITRYN_OK;
    }
    const litryn_u64 fields[] = {
        p->drop_cap,
        p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS) ? p->drop_cap_letters : 1};
    PUT(litryn_shape_sign_numbers(out, fields, 2));
    const litryn_typography_context *style =
        litryn_typography_cap_context(b->input.typography, p, input->context);
    PUT(litryn_shape_sign_number(out, style != NULL));
    if (style)
    {
        PUT(put_values(b, out, style->values));
    }
    litryn_typesetting_strut strut = {0};
    if (b->request->strut)
    {
        PUT(b->request->strut(b->request->strut_user, index, NULL, &strut));
    }
    const bool em = strut.leading.em.numerator != 0;
    const litryn_u64 words[] = {strut.above.absolute.numerator,
                                strut.above.absolute.denominator,
                                strut.above.em.numerator,
                                strut.below.absolute.numerator,
                                strut.below.absolute.denominator,
                                strut.below.em.numerator,
                                strut.leading.em.numerator,
                                em ? strut.leading.em.denominator : 0,
                                em ? strut.leading.absolute.numerator : 0,
                                em ? strut.leading.absolute.denominator : 0};
    return litryn_shape_sign_numbers(out, words, sizeof(words) / sizeof(words[0]));
}

/* The inline objects (LANGUAGE §5) of the text from `start` to `end`, whose items are one U+FFFC
 * each (inline maths with breaks, one per piece and space, all fixed by its notation, signed
 * here): each one's place in it, then its box and picture, which b->objects gets the span of. */
static litryn_result sign_objects(builder *b, size_t start, size_t end, litryn_shape_signer *out)
{
    litryn_text_object_cursor at = litryn_text_sequence_object(b->input.chunks, start);
    litryn_vector_clear(&b->objects);
    for (; at.object && at.logical_start < end; litryn_text_object_next(&at))
    {
        const litryn_text_object *o = at.object;
        litryn_quantity_length size[2];
        PUT(object_size(b, o, at.logical_start, size));
        const litryn_quantity_rational r[] = {size[0].absolute, size[0].em, size[1].absolute,
                                              size[1].em};
        PUT(litryn_shape_sign_number(out, 1 + at.logical_start - start));
        const size_t from = litryn_shape_signed(out);
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_u64 words[] = {r[k].numerator, r[k].denominator, r[k].negative};
            PUT(litryn_shape_sign_numbers(out, words, 3));
        }
        const size_t resource_length = o->resource ? strlen(o->resource) : 0;
        PUT(litryn_shape_sign_number(out, resource_length));
        PUT(litryn_shape_sign_bytes(out, o->resource, resource_length));
        if (!o->artwork)
        {
            /* An image is named by its bytes' digest, its resource name empty. */
            PUT(litryn_shape_sign_bytes(out, o->digest, sizeof(o->digest)));
        }
        const litryn_u64 picture[] = {o->artwork, o->fit, o->align, o->clip, o->margin};
        PUT(litryn_shape_sign_numbers(out, picture, 5));
        if (o->math)
        {
            /* Maths: its style, exact notation and the family of the face it is laid out in. */
            const litryn_u64 maths[] = {1u + o->display, o->math_length, o->math_family_length};
            PUT(litryn_shape_sign_numbers(out, maths, 3));
            PUT(litryn_shape_sign_bytes(out, o->notation, o->math_length + o->math_family_length));
        }
        if (litryn_shape_signed(out) > UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_shape_span span = {(litryn_u32)from, (litryn_u32)litryn_shape_signed(out)};
        PUT(litryn_vector_append(&b->objects, &span, 1));
    }
    return litryn_shape_sign_number(out, 0);
}

/* The values the text of the context numbered `at` has on a first line in a style (LANGUAGE §4),
 * NULL where its own go on. */
static const litryn_typography_values *twin_values(const builder *b, size_t at)
{
    const litryn_typography_context *c = litryn_text_context_at(&b->input, at);
    return c && c->first_line.held
               ? litryn_text_context_at(&b->input,
                                        litryn_typography_twin(b->input.contexts, c, at) - 1)
                     ->values
               : NULL;
}

/* Whether two values records ask for one face (litryn_typesetting_resolve_font_fn). */
static litryn_result asks_same_face(const builder *b, const litryn_typography_values *a,
                                    const litryn_typography_values *c, bool *same)
{
    const litryn_typography_text texts[][2] = {{a->font_family, c->font_family},
                                               {a->language, c->language}};
    *same = a->weight == c->weight && a->width == c->width && a->style == c->style;
    for (size_t k = 0; *same && k < sizeof(texts) / sizeof(*texts); ++k)
    {
        const char *x;
        const char *y;
        PUT(litryn_typography_get_text(b->input.typography, texts[k][0], &x));
        PUT(litryn_typography_get_text(b->input.typography, texts[k][1], &y));
        *same = texts[k][0].length == texts[k][1].length && !memcmp(x, y, texts[k][0].length);
    }
    return LITRYN_OK;
}

/* The values each supplier of the chunk at `place` has in its paragraph's first line's style
 * (LANGUAGE §4), and whether they can give a letter another face (litryn_shape_piece.refaced). */
static litryn_result sign_twins(const builder *b, const litryn_text_place *place,
                                litryn_shape_signer *out, bool *refaced)
{
    for (size_t k = 0; k < place->part->supplier_count; ++k)
    {
        const size_t at = litryn_text_place_context(place, k);
        const litryn_typography_values *twin = twin_values(b, at);
        PUT(litryn_shape_sign_number(out, twin != NULL));
        if (twin)
        {
            bool same = true;
            PUT(put_values(b, out, twin));
            PUT(asks_same_face(b, litryn_text_context_at(&b->input, at)->values, twin, &same));
            *refaced |= !same;
        }
    }
    return LITRYN_OK;
}

/* What the caller says chooses the break of paragraph i's first line in a style of its own
 * (litryn_shape_mark.line), and last its form byte, zero (litryn_shape_mark.form). */
static litryn_result sign_first_line(const builder *b, size_t i, bool lined,
                                     litryn_shape_signer *out, litryn_shape_mark *mark)
{
    PUT(litryn_shape_sign_number(out, lined));
    if (!lined)
    {
        return LITRYN_OK;
    }
    litryn_u64 words[LITRYN_TYPESETTING_FIRST_LINE_WORDS];
    size_t count = 0;
    PUT(b->request->first_line(b->request->first_line_user, i, words, &count));
    if (count > LITRYN_TYPESETTING_FIRST_LINE_WORDS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    mark->line = litryn_shape_signed(out);
    PUT(litryn_shape_sign_number(out, count));
    PUT(litryn_shape_sign_numbers(out, words, count));
    mark->line_length = litryn_shape_signed(out) - mark->line;
    mark->form = litryn_shape_signed(out);
    return litryn_shape_sign_number(out, 0);
}

/* The numbers of the contexts that are a supplier's scopes (litryn_shape_scope), SIZE_MAX for
 * none, and the first supplier of its chunk with each. */
typedef struct supplier_scopes
{
    size_t at[LITRYN_SHAPE_SCOPES];
    litryn_u32 first[LITRYN_SHAPE_SCOPES];
} supplier_scopes;

/* The first supplier in supplier k's scope of kind `kind`, itself where none before it is. A
 * context's number is above those of all text before it, so a scope above the `highest` met is
 * new; text back in one left for another inside it was in it shortly before. */
static litryn_u32 first_in(const supplier_scopes *scopes, size_t k, size_t kind, size_t *highest)
{
    const size_t at = scopes[k].at[kind];
    size_t j = k;
    if (at > *highest)
    {
        *highest = at;
        return (litryn_u32)k;
    }
    while (j != 0 && scopes[j - 1].at[kind] != at)
    {
        --j;
    }
    return j ? scopes[j - 1].first[kind] : (litryn_u32)k;
}

/* What the text of the context at `scope`'s LITRYN_SHAPE_OWN gives its shaping, in a paragraph with
 * a first line in a style of its own (`lined`) there too, but for its groups, whose contexts
 * `scope` gets. */
static litryn_shape_style style_of(const builder *b, supplier_scopes *scope, bool lined)
{
    const size_t at = scope->at[LITRYN_SHAPE_OWN];
    const litryn_typography_context *c = litryn_text_context_at(&b->input, at);
    litryn_shape_style style = {.values = c ? (litryn_u64)(uintptr_t)c->values : 0,
                                .twin = lined ? (litryn_u64)(uintptr_t)twin_values(b, at) : 0,
                                .depth = c ? c->script_depth : 0};
    litryn_typography_cursor *cursor = &b->input.near->contexts;
    const bool nobreak = c && c->nobreak;
    scope->at[LITRYN_SHAPE_SCRIPT] =
        style.depth ? litryn_typography_script_body(b->input.typography, cursor, at, &style.raised)
                    : SIZE_MAX;
    scope->at[LITRYN_SHAPE_NOBREAK] =
        nobreak ? litryn_typography_nobreak_body(b->input.typography, cursor, at) : SIZE_MAX;
    return style;
}

/* The styles of the suppliers of the chunk at `place` (litryn_shape_piece.styles), into b->styles,
 * and their scopes. No chunk is read. */
static litryn_result sign_styles(builder *b, const litryn_text_place *place, bool lined)
{
    const size_t count = place->part->supplier_count;
    if (count >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector_clear(&b->styles);
    litryn_vector_clear(&b->scopes);
    PUT(litryn_vector_reserve(&b->styles, count));
    PUT(litryn_vector_reserve(&b->scopes, count));
    litryn_shape_style *styles = b->styles.data;
    supplier_scopes *all = b->scopes.data;
    size_t highest[LITRYN_SHAPE_SCOPES] = {0};
    for (size_t k = 0; k < count; ++k)
    {
        all[k] = (supplier_scopes){.at = {litryn_text_place_context(place, k)}};
        litryn_shape_style style = style_of(b, &all[k], lined);
        for (size_t kind = 0; kind < LITRYN_SHAPE_SCOPES; ++kind)
        {
            if (all[k].at[kind] != SIZE_MAX)
            {
                all[k].first[kind] = first_in(all, k, kind, &highest[kind]);
            }
        }
        const supplier_scopes *own = &all[k];
        style.first = own->first[LITRYN_SHAPE_OWN];
        style.script =
            own->at[LITRYN_SHAPE_SCRIPT] != SIZE_MAX ? 1 + own->first[LITRYN_SHAPE_SCRIPT] : 0;
        style.nobreak =
            own->at[LITRYN_SHAPE_NOBREAK] != SIZE_MAX ? 1 + own->first[LITRYN_SHAPE_NOBREAK] : 0;
        styles[k] = style;
    }
    b->styles.length = count;
    b->scopes.length = count;
    return LITRYN_OK;
}

/* How the items of piece `p`, those of chunk `c` with the suppliers b->scopes has, join the item
 * before them (litryn_shape_link.joins), whose scopes are `last`, left the last one's. */
static unsigned join_items(const builder *b, const litryn_shape_piece *p,
                           const litryn_text_chunk *c, size_t last[LITRYN_SHAPE_SCOPES])
{
    const supplier_scopes *all = b->scopes.data;
    unsigned joins = 0;
    for (size_t k = 0; p->item_count && k < 2; ++k)
    {
        const litryn_text_item_record item =
            litryn_text_chunk_item(c, p->chunk_item + (k ? p->item_count - 1 : 0));
        const size_t supplier =
            item.mapping_count ? litryn_text_chunk_supplier(c, item.first_mapping) : SIZE_MAX;
        for (size_t kind = 0; kind < LITRYN_SHAPE_SCOPES; ++kind)
        {
            const size_t at = supplier < b->scopes.length ? all[supplier].at[kind] : SIZE_MAX;
            joins |= !k && at == last[kind] ? 1u << kind : 0;
            last[kind] = at;
        }
    }
    return joins;
}

/* Whether a piece may hold chunk `c`, whose allocator then outlives it: a keepable chunk's outlives
 * every holder (litryn_text_reuse), and any other's is known to only where it is the result's. */
static bool holdable(const builder *b, const litryn_text_chunk *c)
{
    return c->keepable || litryn_allocator_same(c->allocator, b->result->allocator);
}

/* Where paragraph `input`'s text lies in the chunk at `place`: from its beginning there on, and in
 * one that goes on with it all of it. */
static bool place_piece(const litryn_text_paragraph *input, const litryn_text_place *place,
                        litryn_shape_piece *p)
{
    const litryn_text_chunk *chunk = place->chunk;
    if (!(place->part->flags & LITRYN_TEXT_PART_GOES_ON))
    {
        p->chunk_logical = input->logical_start - place->logical;
        p->chunk_item = input->first_item - place->item;
    }
    if (p->chunk_logical > chunk->byte_count || p->chunk_item > chunk->item_count)
    {
        return false;
    }
    p->logical_length = chunk->byte_count - p->chunk_logical;
    p->item_count = chunk->item_count - p->chunk_item;
    return true;
}

/* The piece the chunk at `place` gives its paragraph, onto b->pieces. Its chunk part is its chunk,
 * held, or signed among its bytes where it may not hold it; then where the text lies in the chunk
 * and each supplier's style, its values by value where it is the first in its context, with their
 * decoration (a mapping's typography is its supplier's, an item's its first mapping's), the inline
 * objects, and in a paragraph with a first line in a style of its own (`lined`) the suppliers'
 * values there. `last` as join_items has it. */
static litryn_result sign_piece(builder *b, const litryn_text_paragraph *input,
                                const litryn_text_place *place, bool lined,
                                size_t last[LITRYN_SHAPE_SCOPES])
{
    const litryn_text_chunk *chunk = place->chunk;
    litryn_shape_piece piece = {.chunk = holdable(b, chunk) ? chunk : NULL,
                                .digits = chunk->digits_count};
    litryn_vector *bytes = &b->signing;
    litryn_vector_clear(bytes);
    litryn_shape_signer w = {.out = bytes};
    litryn_shape_signer *out = &w;
    if (!place_piece(input, place, &piece))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!piece.chunk)
    {
        PUT(litryn_shape_sign_records(chunk, &piece, out));
    }
    piece.records = litryn_shape_signed(out);
    PUT(sign_styles(b, place, lined));
    const litryn_shape_style *styles = b->styles.data;
    const litryn_u64 where[] = {piece.chunk_logical, piece.chunk_item, b->styles.length};
    PUT(litryn_shape_sign_numbers(out, where, sizeof(where) / sizeof(where[0])));
    for (size_t k = 0; k < b->styles.length; ++k)
    {
        const litryn_shape_style *s = &styles[k];
        const litryn_u64 groups[] = {s->first, s->raised, s->depth, s->script, s->nobreak};
        PUT(litryn_shape_sign_numbers(out, groups, sizeof(groups) / sizeof(groups[0])));
        if (s->first != k)
        {
            continue;
        }
        const litryn_typography_context *context =
            litryn_text_context_at(&b->input, litryn_text_place_context(place, k));
        PUT(litryn_shape_sign_number(out, context != NULL));
        if (context)
        {
            PUT(litryn_shape_sign_number(out, context->values->decoration));
            PUT(put_values(b, out, context->values));
        }
    }
    const size_t end = place->logical + chunk->byte_count;
    PUT(sign_objects(b, end - piece.logical_length, end, out));
    if (lined)
    {
        PUT(sign_twins(b, place, out, &piece.refaced));
    }
    PUT(litryn_shape_sign_end(out));
    b->report.work.signed_bytes += bytes->length;
    litryn_shape_link link = {.joins = join_items(b, &piece, chunk, last)};
    PUT(litryn_shape_piece_make(b->result->allocator, &piece, bytes, &b->styles, &b->objects,
                                &link.piece));
    const litryn_result kept = litryn_vector_append(&b->pieces, &link, 1);
    if (kept != LITRYN_OK)
    {
        litryn_shape_piece_drop(link.piece);
    }
    return kept;
}

static void drop_pieces(litryn_vector *pieces)
{
    const litryn_shape_link *links = pieces->data;
    for (size_t k = 0; k < pieces->length; ++k)
    {
        litryn_shape_piece_drop(links[k].piece);
    }
    litryn_vector_clear(pieces);
}

/* Whether the chunk at `place`, one of paragraph `input`'s, gives piece `p` without being signed:
 * the same chunk at the same place with the same styles, which b->styles then has. */
static litryn_result gives_piece(builder *b, const litryn_text_paragraph *input,
                                 const litryn_text_place *place, const litryn_shape_piece *p,
                                 bool *same)
{
    litryn_shape_piece now = {0};
    *same = p->chunk == place->chunk && place_piece(input, place, &now) &&
            p->chunk_logical == now.chunk_logical && p->chunk_item == now.chunk_item;
    if (*same)
    {
        PUT(sign_styles(b, place, false));
        *same = b->styles.length == p->style_count &&
                (!p->style_count ||
                 !memcmp(b->styles.data, p->styles, p->style_count * sizeof(*p->styles)));
    }
    return LITRYN_OK;
}

/* The marks of an earlier text whose first and whose last pieces a paragraph may have again, NULL
 * for none: signed against the records its own styles name. */
typedef struct mark_ends
{
    const litryn_shape_mark *mark[2];
} mark_ends;

/* Takes piece k of paragraph `input`'s `count`, that of the chunk at `place`, from the ends of the
 * marks it may be in, onto b->pieces: as far from the first or from the last piece as there, given
 * by its chunk and styles alone (same_identity). *taken false for one to be signed. */
static litryn_result take_piece(builder *b, const litryn_text_paragraph *input,
                                const litryn_text_place *place, const mark_ends *from, size_t k,
                                size_t count, size_t last[LITRYN_SHAPE_SCOPES], bool *taken)
{
    *taken = false;
    for (size_t e = 0; e < 2 && !*taken; ++e)
    {
        const litryn_shape_mark *m = from->mark[e];
        const size_t at = m && e ? m->piece_count + k - count : k; /* Wraps where it has none. */
        if (!m || at >= m->piece_count || m->pieces[at].piece->object_count)
        {
            continue;
        }
        litryn_shape_link link = {.piece = m->pieces[at].piece};
        PUT(gives_piece(b, input, place, link.piece, taken));
        if (*taken)
        {
            link.joins = join_items(b, link.piece, place->chunk, last);
            PUT(litryn_vector_append(&b->pieces, &link, 1));
            ++link.piece->references;
        }
    }
    return LITRYN_OK;
}

/* Paragraph i's mark, the caller's: a piece for each chunk of its text, those it has again taken
 * `from` earlier ones (NULL for none), then what it has as a whole, its tab stops and plan inputs,
 * its drop cap and its first line. */
static litryn_result sign_one(builder *b, size_t i, const mark_ends *from, litryn_shape_mark **out)
{
    const litryn_text_paragraph input_at = litryn_text_paragraph_get(&b->input, i);
    const litryn_text_paragraph *input = &input_at;
    const bool lined = b->request->first_line && first_lined(b, i);
    litryn_shape_mark mark = {
        .epoch = b->result->epoch, .form = SIZE_MAX, .simple = !lined && !capped(input)};
    size_t last[LITRYN_SHAPE_SCOPES] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t logical = 0;
    size_t items = 0;
    drop_pieces(&b->pieces);
    const size_t end =
        from ? litryn_text_place_of_paragraph(&b->place_at, b->input.chunks, i + 1)->index : 0;
    const litryn_text_place *place =
        litryn_text_place_of_paragraph(&b->place_at, b->input.chunks, i);
    const size_t count = end - place->index; /* Of its chunks, where asked. */
    for (bool parted = true; parted;)
    {
        parted = place->part->flags & LITRYN_TEXT_PART_PARTED;
        bool taken = false;
        PUT(from && !lined
                ? take_piece(b, input, place, from, b->pieces.length, count, last, &taken)
                : LITRYN_OK);
        PUT(taken ? LITRYN_OK : sign_piece(b, input, place, lined, last));
        const litryn_shape_link *link =
            (const litryn_shape_link *)b->pieces.data + b->pieces.length - 1;
        mark.simple = mark.simple && link->piece->chunk && !link->piece->object_count;
        logical += link->piece->logical_length;
        items += link->piece->item_count;
        if (parted)
        {
            place = litryn_text_place_at(&b->place_at, b->input.chunks, place->index + 1);
        }
    }
    if (logical != input->logical_length || items != input->item_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector *bytes = &b->signing;
    litryn_vector_clear(bytes);
    litryn_shape_signer w = {.out = bytes};
    PUT(sign_tabs(b, &w, input));
    mark.tabs = litryn_shape_signed(&w);
    PUT(sign_plan(&w, input));
    mark.cap = litryn_shape_signed(&w);
    PUT(sign_cap(b, input, i, &w));
    mark.cap_length = litryn_shape_signed(&w) - mark.cap;
    PUT(sign_first_line(b, i, lined, &w, &mark));
    PUT(litryn_shape_sign_end(&w));
    ++b->report.work.signed_paragraphs;
    b->report.work.signed_bytes += bytes->length;
    return litryn_shape_mark_make(b->result->allocator, &mark, bytes, &b->pieces, out);
}

/* Every paragraph's mark, in order. */
static litryn_result sign_all(builder *b)
{
    const size_t count = b->input.paragraph_count;
    PUT(litryn_vector_reserve_exact(&b->marks, count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_shape_mark *mark;
        PUT(sign_one(b, i, NULL, &mark));
        PUT(litryn_vector_append(&b->marks, &mark, 1)); /* Reserved: cannot fail. */
    }
    return LITRYN_OK;
}

/* Whether the chunk at `place`, one of paragraph `input`'s, gives the piece `link` has, without
 * being signed (gives_piece), the text joining what stands before it (`last`, as join_items has it)
 * in the same way. */
static litryn_result same_link(builder *b, const litryn_text_paragraph *input,
                               const litryn_text_place *place, const litryn_shape_link *link,
                               size_t last[LITRYN_SHAPE_SCOPES], bool *same)
{
    PUT(gives_piece(b, input, place, link->piece, same));
    *same = *same && join_items(b, link->piece, place->chunk, last) == link->joins;
    return LITRYN_OK;
}

/* Whether paragraph i, against a store sharing the records of the one `previous` was signed
 * against, has the signature of `previous`'s paragraph j without being signed: j simple, and i of
 * the same chunks at the same places, still simple, with the same styles, tab stops and plan
 * inputs. The records its styles name give their values and strings; with the chunks at their
 * places (whose OBJECT items are the paragraph's objects) they give every other byte of the
 * signature (sign_one). The tab stops and plan inputs are signed into `scratch` and compared with
 * j's, which start its bytes. */
static litryn_result same_identity(builder *b, const litryn_typesetting_result *previous, size_t j,
                                   size_t i, litryn_vector *scratch, bool *same)
{
    const litryn_shape_mark *m = litryn_shape_mark_at(&previous->marks, j);
    const litryn_text_paragraph input_at = litryn_text_paragraph_get(&b->input, i);
    const litryn_text_paragraph *input = &input_at;
    *same = false;
    if (!b->shares || m->epoch != previous->epoch || !m->simple ||
        m->logical_length != input->logical_length || m->item_count != input->item_count ||
        capped(input) || (b->request->first_line && first_lined(b, i)))
    {
        return LITRYN_OK;
    }
    size_t last[LITRYN_SHAPE_SCOPES] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const litryn_text_place *place =
        litryn_text_place_of_paragraph(&b->place_at, b->input.chunks, i);
    for (size_t k = 0; k < m->piece_count; ++k)
    {
        const bool more = k + 1 < m->piece_count;
        bool alike = more == ((place->part->flags & LITRYN_TEXT_PART_PARTED) != 0);
        if (alike)
        {
            PUT(same_link(b, input, place, &m->pieces[k], last, &alike));
        }
        if (!alike)
        {
            return LITRYN_OK;
        }
        if (more)
        {
            place = litryn_text_place_at(&b->place_at, b->input.chunks, place->index + 1);
        }
    }
    litryn_vector_clear(scratch);
    /* Not {.out = scratch}, which would clear its buffer for every paragraph compared. */
    litryn_shape_signer w;
    w.out = scratch;
    w.n = 0;
    PUT(sign_tabs(b, &w, input));
    PUT(sign_plan(&w, input));
    PUT(litryn_shape_sign_end(&w));
    /* Both are self-delimiting, so equal leading bytes are equal parts. */
    *same = scratch->length <= m->length && !memcmp(m->bytes, scratch->data, scratch->length);
    return LITRYN_OK;
}

/* How paragraph i compares with `previous`'s paragraph j (same_pair). */
enum
{
    CHANGED,
    SAME_IDENTITY,
    SAME_SIGNATURE
};

/* Check one candidate for this position. A changed input is signed
 * once for all of them, `from` as sign_one has it. A matching identity needs no new signature. The
 * mark signed is the caller's, also where the call fails. */
static litryn_result same_pair(builder *b, const litryn_typesetting_result *previous, size_t j,
                               size_t i, const mark_ends *from, probe *slot,
                               litryn_vector scratch[2], unsigned char *how)
{
    const litryn_shape_mark *was = litryn_shape_mark_at(&previous->marks, j);
    bool same = false;
    *how = CHANGED;
    ++b->report.work.counted.compared;
    if (!b->sparse)
    {
        PUT(litryn_shape_same_signature(was, ((litryn_shape_mark *const *)b->marks.data)[i],
                                        scratch, &same));
        *how = same ? SAME_SIGNATURE : CHANGED;
        return LITRYN_OK;
    }
    PUT(same_identity(b, previous, j, i, &scratch[0], &same));
    if (same)
    {
        *how = SAME_IDENTITY;
        return LITRYN_OK;
    }
    PUT(slot->mark ? LITRYN_OK : sign_one(b, i, from, &slot->mark));
    slot->at = i;
    PUT(litryn_shape_same_signature(was, slot->mark, scratch, &same));
    *how = same ? SAME_SIGNATURE : CHANGED;
    return LITRYN_OK;
}

/* Collect the displacement with the proof of equality. Even when the
 * shaping inputs match, suppressed items between adjacent paragraphs
 * can move the two by different amounts. */
static litryn_result kept_segment(const builder *b, const litryn_typesetting_result *previous,
                                  size_t old, size_t now, size_t count, litryn_vector *segments)
{
    const litryn_typesetting_view view = view_of(previous);
    const size_t item = litryn_text_paragraph_get(&b->input, now).first_item -
                        litryn_typesetting_paragraph_at(&view, old).first_item;
    if (segments->length)
    {
        row_stretch *last = (row_stretch *)segments->data + segments->length - 1;
        if (!last->made && last->item == item && last->from + last->count == old &&
            last->at + last->count == now)
        {
            last->count += count;
            return LITRYN_OK;
        }
    }
    const row_stretch kept = {.from = old, .at = now, .count = count, .item = item};
    return litryn_vector_append(segments, &kept, 1);
}

/* `length` paragraphs in place of the earlier [old, end), unless there are none of either. */
static litryn_result changed_run(litryn_vector *runs, size_t old, size_t end, size_t length)
{
    const litryn_edit_range range = {old, end, length};
    return length || old != end ? litryn_vector_append(runs, &range, 1) : LITRYN_OK;
}

/* Finish a gap between kept chunks. The old and new sides may
 * have independent lengths, including zero on either side. */
static litryn_result changed_segment(litryn_vector *runs, litryn_vector *segments, size_t old,
                                     size_t end, size_t first, size_t length, size_t *made)
{
    if (length)
    {
        const row_stretch fresh = {.from = *made, .at = first, .count = length, .made = true};
        PUT(litryn_vector_append(segments, &fresh, 1));
        *made += length;
    }
    return changed_run(runs, old, end, length);
}

/* The marks of the earlier paragraphs in `change` that number k of the ones in their place may
 * have pieces of: the first ones of `old`, which it is compared with, or for none there of the one
 * as far from the first, and the last ones of the one as far from the last. */
static mark_ends ends_from(const builder *b, const litryn_typesetting_result *previous,
                           litryn_edit_range change, size_t k, size_t old)
{
    const size_t left = change.length - k;
    const bool named = old >= change.start && old < change.end;
    const size_t at[2] = {named ? old : change.start + k,
                          left <= change.end - change.start ? change.end - left : change.end};
    mark_ends from = {{NULL, NULL}};
    for (size_t e = 0; b->shares && e < 2; ++e)
    {
        const litryn_shape_mark *m =
            at[e] < change.end ? litryn_shape_mark_at(&previous->marks, at[e]) : NULL;
        from.mark[e] = m && m->epoch == previous->epoch ? m : NULL;
    }
    return from;
}

/* The earlier paragraphs in `change` that number k of the ones in their place, `now`, is compared
 * with, SIZE_MAX for none: its slot's where there are as many as before; else the one named before
 * it, or without a name the one `next` after those kept, where it comes right `after` them itself,
 * and the one as far from the last. */
static void candidates_of(const builder *b, litryn_edit_range change, size_t k, size_t now,
                          size_t next, size_t after, size_t out[2])
{
    out[0] = out[1] = SIZE_MAX;
    if (change.length == change.end - change.start)
    {
        out[0] = change.start + k;
        return;
    }
    out[0] = named_before(b, now);
    if (out[0] == SIZE_MAX)
    {
        out[0] = now == after ? next : SIZE_MAX;
        out[1] = from_last(change.start, change.end, change.length - k);
        out[1] = out[1] == out[0] ? SIZE_MAX : out[1];
    }
}

/* Within a replacement, check each paragraph's candidates (candidates_of) for the same one. */
static litryn_result replace_range(builder *b, const litryn_typesetting_result *previous,
                                   litryn_edit_range change, size_t first, size_t *made,
                                   litryn_vector *runs, litryn_vector *replaced,
                                   litryn_vector *segments, litryn_vector scratch[2])
{
    litryn_vector *records = &b->result->records;
    size_t before = change.start;
    size_t after = first;
    size_t same_before = before; /* As those, past the last one with the very records it had. */
    size_t same_after = after;
    for (size_t k = 0; k < change.length; ++k)
    {
        const size_t now = first + k;
        size_t candidates[2];
        candidates_of(b, change, k, now, before, after, candidates);
        const mark_ends from = ends_from(b, previous, change, k, candidates[0]);
        size_t old = SIZE_MAX;
        probe slot = {.at = SIZE_MAX};
        unsigned char how = CHANGED;
        litryn_result status = LITRYN_OK;
        for (size_t c = 0; status == LITRYN_OK && how == CHANGED && c < 2; ++c)
        {
            old = candidates[c];
            if (old >= before && old < change.end)
            {
                status = same_pair(b, previous, old, now, &from, &slot, scratch, &how);
            }
        }
        litryn_vector *to = NULL; /* Where the mark signed goes, and as what. */
        const void *given = NULL;
        if (status == LITRYN_OK && how != CHANGED)
        {
            /* Signing a kept paragraph again does not change the records its readers see. */
            if (how == SAME_SIGNATURE)
            {
                litryn_shape_mark *fresh =
                    b->sparse ? slot.mark : ((litryn_shape_mark **)b->marks.data)[now];
                const litryn_shape_mark *was = litryn_shape_mark_at(&previous->marks, old);
                fresh->origin = was->origin;
                fresh->read = was->read;
            }
            status = changed_segment(runs, segments, before, old, after, now - after, made);
            status =
                status == LITRYN_OK ? kept_segment(b, previous, old, now, 1, segments) : status;
            to = slot.mark && how == SAME_SIGNATURE ? replaced : NULL;
            given = &slot;
            before = old + 1;
            after = now + 1;
            if (how == SAME_IDENTITY)
            {
                status = status == LITRYN_OK
                             ? changed_run(records, same_before, old, now - same_after)
                             : status;
                same_before = before;
                same_after = after;
            }
        }
        else if (status == LITRYN_OK && b->sparse)
        {
            status = slot.mark ? LITRYN_OK : sign_one(b, now, &from, &slot.mark);
            to = &b->marks;
            given = &slot.mark;
        }
        status = status == LITRYN_OK && to ? litryn_vector_append(to, given, 1) : status;
        if (status != LITRYN_OK || !to)
        {
            litryn_shape_mark_drop(slot.mark);
            PUT(status);
        }
    }
    PUT(changed_run(records, same_before, change.end, first + change.length - same_after));
    return changed_segment(runs, segments, before, change.end, after, first + change.length - after,
                           made);
}

static litryn_result shape_changes(builder *b, const litryn_typesetting_result *previous,
                                   litryn_vector *runs, litryn_vector *replaced,
                                   litryn_vector *segments, litryn_vector scratch[2])
{
    const litryn_edit_lineage *lineage = &b->result->lineage;
    const size_t now = b->input.paragraph_count;
    const size_t was = previous->marks.count;
    /* Without a certified change the entire input must be validated. */
    const litryn_edit_range all = {0, was, now};
    litryn_edit_walk left =
        !lineage->from || lineage->from == previous->lineage.stamp
            ? litryn_edit_walk_of(NULL, 0)
            : litryn_edit_walk_of(previous->lineage.ranges, previous->lineage.count);
    litryn_edit_walk right = lineage->from ? litryn_edit_walk_of(lineage->ranges, lineage->count)
                                           : litryn_edit_walk_of(&all, 1);
    size_t made = 0;
    size_t before = 0;
    size_t after = 0;
    litryn_edit_range change;
    while (litryn_edit_between(&left, &right, &change))
    {
        const size_t count = change.start - before;
        if (count)
        {
            PUT(kept_segment(b, previous, before, after, count, segments));
        }
        after += count;
        if (lineage->from)
        {
            PUT(litryn_vector_append(&b->result->texts, &change, 1));
        }
        PUT(replace_range(b, previous, change, after, &made, runs, replaced, segments, scratch));
        before = change.end;
        after += change.length;
    }
    if (before < was)
    {
        PUT(kept_segment(b, previous, before, after, was - before, segments));
    }
    return LITRYN_OK;
}

/* The runs of a result made of `probed` with its probes' first lines chosen: each of those
 * paragraphs alone, signed again. */
static litryn_result choose_changes(builder *b, const litryn_typesetting_result *probed,
                                    litryn_vector *runs, litryn_vector *segments)
{
    const size_t count = b->input.paragraph_count;
    const litryn_typesetting_view view = view_of(probed);
    if (view.paragraph_count != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t made = 0;
    size_t at = 0;
    for (size_t k = 0; k < b->chosen_count; ++k)
    {
        const size_t i = b->chosen[k].paragraph;
        if (i < at || i >= count || !litryn_typesetting_paragraph_at(&view, i).first_line_probe)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (i > at)
        {
            PUT(kept_segment(b, probed, at, at, i - at, segments));
        }
        PUT(changed_segment(runs, segments, i, i + 1, i, 1, &made));
        at = i + 1;
        if (b->sparse)
        {
            litryn_shape_mark *mark = NULL;
            litryn_result status = sign_one(b, i, NULL, &mark);
            status = status == LITRYN_OK ? litryn_vector_append(&b->marks, &mark, 1) : status;
            if (status != LITRYN_OK)
            {
                litryn_shape_mark_drop(mark);
                return status;
            }
        }
    }
    return at < count ? kept_segment(b, probed, at, at, count - at, segments) : LITRYN_OK;
}

static litryn_typesetting_view view_of(const litryn_typesetting_result *r)
{
    const litryn_blocks *rows = &r->rows;
    return (litryn_typesetting_view){.itemization = r->itemization,
                                     .paragraph_count = rows->total[LITRYN_SHAPE_PARAGRAPHS],
                                     .run_count = rows->total[LITRYN_SHAPE_RUNS],
                                     .has_caps = (rows->flags & LITRYN_SHAPE_ROW_CAP) != 0,
                                     .has_first_lines = (rows->flags & LITRYN_SHAPE_ROW_LINED) != 0,
                                     .scalar_count = rows->total[LITRYN_TYPESETTING_SCALARS],
                                     .grapheme_count = rows->total[LITRYN_TYPESETTING_GRAPHEMES],
                                     .glyph_count = rows->total[LITRYN_TYPESETTING_GLYPHS],
                                     .cluster_count = rows->total[LITRYN_TYPESETTING_CLUSTERS],
                                     .rows = rows,
                                     .near = &((litryn_typesetting_result *)r)->near,
                                     .faces = r->lists->faces.data,
                                     .face_count = r->lists->faces.length,
                                     .tab_lists = &r->lists->table,
                                     .digits = &r->lists->digits,
                                     .digit_pairs = &r->lists->pairs};
}

/* A kept paragraph's run keys, read again from each run's first scalar's item (its record's item
 * plus `item`): the key's strings are ranges of the new typography store, where its strings
 * differ from the old one's (join). Retain the chunk's numbering in the new block. */
static litryn_result rekey(builder *b, const litryn_typesetting_view *v, size_t at, size_t item,
                           litryn_typesetting_run *keys)
{
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(v, at);
    const litryn_typesetting_paragraph *p = &p_shaped;
    size_t scalar = p->first_scalar;
    for (size_t i = p->first_run; i < p->first_run + p->run_count; ++i)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(v, i);
        litryn_typesetting_scalar found = {0};
        while (scalar < p->first_scalar + p->scalar_count &&
               (found = litryn_typesetting_scalar_at(v, scalar)).logical_start != run.logical_start)
        {
            ++scalar;
        }
        if (scalar == p->first_scalar + p->scalar_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_typesetting_key key;
        /* A run of its first line's text reads its contexts' twins (LANGUAGE §4). */
        b->twin = p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE &&
                  run.logical_start - p->logical_start < p->first_line;
        const litryn_result read = key_at(b, found.item + item, &key);
        b->twin = false;
        PUT(read);
        if (run.record->drop_cap)
        {
            /* A drop cap's: its paragraph's cap style over its letters' (LANGUAGE §4), at the
             * size it was set at (its signature holds every input of that). */
            const size_t text =
                litryn_text_item_at(&b->input, &b->key_item_at, found.item + item).context;
            const litryn_typography_context *own = litryn_text_context_at(&b->input, text);
            const litryn_typography_context *cap =
                own ? litryn_typography_cap_context(b->input.typography, own->paragraph_defaults,
                                                    text)
                    : NULL;
            if (!own || (own->paragraph_defaults->cap_from_scope && !cap))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (cap)
            {
                key = (litryn_typesetting_key){.family = cap->values->font_family,
                                               .language = cap->values->language,
                                               .weight = cap->values->weight,
                                               .width = cap->values->width,
                                               .style = cap->values->style,
                                               .features_on = cap->values->features_on,
                                               .features_off = cap->values->features_off,
                                               .features = cap->values->features};
            }
            key.size = run.record->key.size;
        }
        if (key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
        {
            /* A prose script's decision, which its paragraph's signature holds every input of. */
            const litryn_u64 glyphs = (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SUPS) |
                                      (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SUBS) |
                                      (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SINF);
            /* A nested script's key is synthesized already (nested_script); a tab or object in
             * one was set at its text's own size, which its run holds. */
            const bool nested = key.shift.numerator != 0;
            key.position = run.record->key.position;
            key.features_on |= run.record->key.features_on & glyphs;
            key.features_off &= ~(run.record->key.features_on & glyphs);
            key.size = run.record->key.shift.numerator || nested ? run.record->key.size : key.size;
            key.shift = run.record->key.shift;
        }
        if ((key.features_on & ((UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP) |
                                (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_C2SC))) &&
            litryn_typesetting_small_capitals(&run.record->key))
        {
            /* Synthesized small capitals: a decision of its face and letters (small_capital),
             * which its paragraph's signature holds every input of. */
            key.size = run.record->key.size;
            key.baseline_shift = run.record->key.baseline_shift;
            key.features_on = run.record->key.features_on;
            key.features_off = run.record->key.features_off;
        }
        keys[i - p->first_run] = *run.record;
        keys[i - p->first_run].key = key;
    }
    return LITRYN_OK;
}

/* Every kept run with its key read again from its first scalar's item (rekey), in order, as one
 * block: a kept run's key names strings by offset (litryn_typesetting_key), and this store holds
 * other strings there than the old one did. */
static litryn_result kept_keys(builder *b, const litryn_vector *segments)
{
    const litryn_typesetting_view *old = &b->places.old;
    const row_stretch *g = segments->data;
    litryn_vector keys = {0};
    litryn_result s =
        litryn_vector_init(&keys, b->result->allocator, sizeof(litryn_typesetting_run),
                           _Alignof(litryn_typesetting_run));
    for (size_t k = 0; s == LITRYN_OK && k < segments->length; ++k)
    {
        for (size_t i = g[k].from; !g[k].made && s == LITRYN_OK && i < g[k].from + g[k].count; ++i)
        {
            const size_t count = litryn_typesetting_paragraph_at(old, i).run_count;
            s = litryn_vector_reserve(&keys, keys.length + count);
            s = s == LITRYN_OK
                    ? rekey(b, old, i, g[k].item, (litryn_typesetting_run *)keys.data + keys.length)
                    : s;
            keys.length += s == LITRYN_OK ? count : 0;
        }
    }
    b->report.work.counted.copied += keys.length;
    s = s == LITRYN_OK ? litryn_shape_take_runs(&keys, &b->places.keys) : s;
    litryn_vector_destroy(&keys);
    return s;
}

/* Lays the rows of kept paragraphs, which are held again, never copied. */
static litryn_result place_kept(builder *b, const row_stretch *g)
{
    row_places *p = &b->places;
    litryn_blocks *rows = &b->result->rows;
    const litryn_blocks *old = &b->previous->rows;
    if (!g->count)
    {
        return LITRYN_OK;
    }
    if (litryn_text_paragraph_get(&b->input, g->at).logical_start !=
        rows->total[LITRYN_SHAPE_BYTES])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t item = litryn_typesetting_paragraph_at(&p->old, g->from).first_item;
    const size_t before = rows->total[LITRYN_SHAPE_RUNS];
    TRY_PLAIN(litryn_shape_rows_share(rows, old, litryn_shape_rows_paragraph(old, g->from),
                                      litryn_shape_rows_paragraph(old, g->from + g->count),
                                      item + g->item, p->keys, p->key));
    p->key += rows->total[LITRYN_SHAPE_RUNS] - before;
    return LITRYN_OK;
}

/* Lays the result's rows on: of the paragraphs shaped since the last time, whose records are then
 * let go, and of those kept before and after them. */
static litryn_result place_rows(builder *b)
{
    litryn_typesetting_result *r = b->result;
    row_places *p = &b->places;
    litryn_vector *const shaped[] = {&r->scalars, &r->graphemes, &r->glyphs, &r->clusters};
    const litryn_shape_part *made = r->parts.data;
    const litryn_shape_records records = {.scalars = r->scalars.data,
                                          .graphemes = r->graphemes.data,
                                          .glyphs = r->glyphs.data,
                                          .clusters = r->clusters.data};
    litryn_result s = r->runs.length < UINT32_MAX ? LITRYN_OK : LITRYN_ERROR_LIMIT;
    for (size_t k = 0; k < sizeof(shaped) / sizeof(*shaped); ++k)
    {
        s = shaped[k]->length < UINT32_MAX ? s : LITRYN_ERROR_LIMIT;
    }
    litryn_shape_run_block *runs = NULL;
    s = s == LITRYN_OK ? litryn_shape_take_runs(&r->runs, &runs) : s;
    size_t next = 0;
    while (s == LITRYN_OK && p->at < p->count &&
           (next < r->parts.length || !p->segments[p->at].made))
    {
        const row_stretch *g = &p->segments[p->at];
        s = g->made ? litryn_shape_rows_add(&r->rows, b->previous ? &b->previous->rows : NULL,
                                            &records, runs, &made[next++], &r->lists->faces)
                    : place_kept(b, g);
        p->done = g->made ? p->done + 1 : g->count;
        if (p->done >= g->count)
        {
            ++p->at;
            p->done = 0;
        }
    }
    if (runs)
    {
        litryn_shape_drop_runs(runs);
        s = s == LITRYN_OK
                ? litryn_vector_init(&r->runs, r->allocator, sizeof(litryn_typesetting_run),
                                     _Alignof(litryn_typesetting_run))
                : s;
    }
    litryn_vector_clear(&r->parts);
    for (size_t k = 0; k < sizeof(shaped) / sizeof(*shaped); ++k)
    {
        litryn_vector_clear(shaped[k]);
    }
    return s;
}

/* Lays the last of the rows; the records they were made of go. */
static litryn_result finish_rows(builder *b)
{
    litryn_typesetting_result *r = b->result;
    litryn_result s = place_rows(b);
    if (s == LITRYN_OK && (b->places.at < b->places.count || b->places.done))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s = s == LITRYN_OK ? litryn_blocks_finish(&r->rows) : s;
    for (size_t k = 0; s == LITRYN_OK && k <= LITRYN_SHAPE_RUNS; ++k)
    {
        s = r->rows.total[k] < UINT32_MAX ? s : LITRYN_ERROR_LIMIT;
    }
    litryn_vector_destroy(&r->parts);
    litryn_vector_destroy(&r->scalars);
    litryn_vector_destroy(&r->graphemes);
    litryn_vector_destroy(&r->glyphs);
    litryn_vector_destroy(&r->clusters);
    return s;
}

static litryn_result strings_make(litryn_allocator allocator, string_list **out)
{
    string_list *l = NULL;
    PUT(litryn_allocate(allocator, sizeof(*l), _Alignof(string_list), (void **)&l));
    *l = (string_list){.allocator = allocator, .references = 1};
    const litryn_result s = litryn_vector_init(&l->bytes, allocator, 1, 1);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(allocator, l, sizeof(*l), _Alignof(string_list));
        return s;
    }
    *out = l;
    return LITRYN_OK;
}

static void strings_drop(string_list *l)
{
    if (l && !--l->references)
    {
        litryn_vector_destroy(&l->bytes);
        litryn_deallocate(l->allocator, l, sizeof(*l), _Alignof(string_list));
    }
}

static void lists_drop(run_lists *t)
{
    if (t && !--t->references)
    {
        litryn_tab_table_destroy(&t->table);
        litryn_vector_destroy(&t->faces);
        litryn_vector_destroy(&t->digits);
        litryn_vector_destroy(&t->pairs);
        litryn_deallocate(t->allocator, t, sizeof(*t), _Alignof(run_lists));
    }
}

static litryn_result lists_make(litryn_allocator allocator, run_lists **out)
{
    run_lists *t = NULL;
    PUT(litryn_allocate(allocator, sizeof(*t), _Alignof(run_lists), (void **)&t));
    *t = (run_lists){.allocator = allocator, .references = 1};
    litryn_result s = litryn_tab_table_init(&t->table, allocator);
    s = s == LITRYN_OK
            ? litryn_vector_init(&t->faces, allocator, sizeof(litryn_u64), _Alignof(litryn_u64))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&t->digits, allocator, sizeof(litryn_typesetting_digit_glyphs),
                                 _Alignof(litryn_typesetting_digit_glyphs))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&t->pairs, allocator, sizeof(litryn_typesetting_digit_pair),
                                 _Alignof(litryn_typesetting_digit_pair))
            : s;
    if (s != LITRYN_OK)
    {
        lists_drop(t);
        return s;
    }
    *out = t;
    return LITRYN_OK;
}

/* Made of `held`, whose rows it may keep, or NULL. */
static litryn_result init_result(litryn_allocator allocator, const litryn_typesetting_request *q,
                                 const litryn_typesetting_result *held,
                                 litryn_typesetting_result **out)
{
    litryn_typesetting_result *result = NULL;
    PUT(litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_typesetting_result),
                        (void **)&result));
    const litryn_u64 after =
        q->previous && q->previous->generation != UINT64_MAX ? q->previous->generation + 1 : 0;
    *result = (litryn_typesetting_result){
        .allocator = allocator,
        .itemization = q->itemization,
        .direction = q->direction,
        .retained = q->retain,
        .generation = q->first_generation > after ? q->first_generation : after};
    for (size_t i = 0; held && i < LITRYN_PARAGRAPH_SLOTS; ++i)
    {
        result->filled[i] = held->filled[i];
        litryn_paragraph_result_hold(held->filled[i].shared);
    }
    const size_t sizes[] = {sizeof(litryn_shape_part),           sizeof(litryn_typesetting_scalar),
                            sizeof(litryn_typesetting_grapheme), sizeof(litryn_typesetting_run),
                            sizeof(litryn_typesetting_glyph),    sizeof(litryn_typesetting_cluster),
                            sizeof(litryn_edit_range),           sizeof(litryn_edit_range),
                            sizeof(litryn_edit_range),           1};
    const size_t aligns[] = {
        _Alignof(litryn_shape_part),           _Alignof(litryn_typesetting_scalar),
        _Alignof(litryn_typesetting_grapheme), _Alignof(litryn_typesetting_run),
        _Alignof(litryn_typesetting_glyph),    _Alignof(litryn_typesetting_cluster),
        _Alignof(litryn_edit_range),           _Alignof(litryn_edit_range),
        _Alignof(litryn_edit_range),           1};
    litryn_vector *vectors[] = {&result->parts,      &result->scalars, &result->graphemes,
                                &result->runs,       &result->glyphs,  &result->clusters,
                                &result->changes,    &result->texts,   &result->records,
                                &result->environment};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], aligns[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_shape_marks_init(&result->marks, allocator);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_shape_rows_init(&result->rows, allocator);
    }
    if (status == LITRYN_OK && q->retain && q->environment_length)
    {
        status = litryn_vector_append(&result->environment, q->environment, q->environment_length);
    }
    if (status != LITRYN_OK)
    {
        litryn_typesetting_destroy(result);
        return status;
    }
    *out = result;
    return LITRYN_OK;
}

/* The request's result, made from `previous`: another one of its caller's, or with `chosen` this
 * very request's, whose probes' first lines those are (litryn_typesetting_choose). */
static litryn_result shape(litryn_allocator allocator, const litryn_typesetting_request *request,
                           const litryn_typesetting_result *previous,
                           const litryn_typesetting_first_line *chosen, size_t chosen_count,
                           litryn_typesetting_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out == NULL ||
        request->itemization == NULL || request->resolve_font == NULL || request->shape == NULL ||
        request->direction < LITRYN_TYPESETTING_AUTO || request->direction > LITRYN_TYPESETTING_RTL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_itemization_view input;
    litryn_result status = litryn_text_itemization_get(request->itemization, &input);
    /* Byte offsets, and scalars and graphemes (at most one a byte), and items fit the records'
     * 32 bits; glyphs and clusters are checked as they are published. */
    if (status == LITRYN_OK && (input.utf8_length >= UINT32_MAX || input.item_count >= UINT32_MAX))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (previous &&
        (!request->retain || !previous->retained || previous->direction != request->direction ||
         !litryn_allocator_same(previous->allocator, allocator) ||
         previous->environment.length != request->environment_length ||
         (request->environment_length &&
          memcmp(previous->environment.data, request->environment, request->environment_length))))
    {
        previous = NULL;
    }
    if (status == LITRYN_OK && chosen && !previous)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_typesetting_result *result = NULL;
    if (status == LITRYN_OK)
    {
        status = init_result(allocator, request, previous, &result);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    builder b = {
        .request = request,
        .input = input,
        .result = result,
        .report = {.outcome = LITRYN_TYPESETTING_SHAPED, .paragraph = LITRYN_TYPESETTING_NONE},
        .chosen = chosen,
        .chosen_count = chosen_count,
        .choosing = chosen != NULL,
        .math_object = NULL};
    status = litryn_shape_analysis_init(&b.analysis, allocator);
    for (size_t k = 0; k < sizeof(b.items) / sizeof(*b.items) && status == LITRYN_OK; ++k)
    {
        status = litryn_vector_init(&b.items[k], allocator, sizeof(litryn_shape_item),
                                    _Alignof(litryn_shape_item));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.marks, allocator, sizeof(litryn_shape_mark *),
                                    _Alignof(litryn_shape_mark *));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.pieces, allocator, sizeof(litryn_shape_link),
                                    _Alignof(litryn_shape_link));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.signing, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.styles, allocator, sizeof(litryn_shape_style),
                                    _Alignof(litryn_shape_style));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.scopes, allocator, sizeof(supplier_scopes),
                                    _Alignof(supplier_scopes));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.objects, allocator, sizeof(litryn_shape_span),
                                    _Alignof(litryn_shape_span));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_shape_joined_init(&b.joined, allocator);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.parts, allocator, sizeof(joined_part), _Alignof(joined_part));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.held, allocator, 1, 1);
    }
    for (size_t k = 0; status == LITRYN_OK && k < 2; ++k)
    {
        status = litryn_vector_init(k ? &b.ten.wire : &b.output.wire, allocator,
                                    sizeof(litryn_typesetting_shaper_glyph),
                                    _Alignof(litryn_typesetting_shaper_glyph));
    }
    const litryn_typography_store *store = litryn_typography_store_of(input.typography);
    const size_t now = input.paragraph_count;
    litryn_vector scratch[2] = {{0}, {0}};
    litryn_vector replaced = {0};
    litryn_vector runs = {0};
    litryn_vector segments = {0};
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&scratch[0], allocator, 1, 1);
        status = status == LITRYN_OK ? litryn_vector_init(&scratch[1], allocator, 1, 1) : status;
        status = status == LITRYN_OK
                     ? litryn_vector_init(&replaced, allocator, sizeof(probe), _Alignof(probe))
                     : status;
        status = status == LITRYN_OK
                     ? litryn_vector_init(&runs, allocator, sizeof(litryn_edit_range),
                                          _Alignof(litryn_edit_range))
                     : status;
        status = status == LITRYN_OK ? litryn_vector_init(&segments, allocator, sizeof(row_stretch),
                                                          _Alignof(row_stretch))
                                     : status;
    }
    /* The store's identity, which the result will hold. */
    litryn_typography_identity *spare = NULL;
    if (status == LITRYN_OK && request->retain && store)
    {
        status = litryn_typography_identity_reserve(allocator, store, &spare);
    }
    /* Against a store sharing the records of the one `previous` was signed against, whose
     * identity it holds (litryn_typography_identity_shares), a paragraph of the same chunk, place
     * and contexts' records keeps its signature unsigned (same_identity): only the paragraphs
     * shaped and the kept ones not kept so are signed, and the result holds the marks of the
     * others with `previous`. Across pools, the driver still certifies the unchanged
     * gaps. Comparisons in replacements use values in that case. */
    const bool by_identity = previous && litryn_typography_identity_shares(previous->store, store);
    b.shares = by_identity;
    if (status == LITRYN_OK && previous)
    {
        status = chosen ? litryn_edit_lineage_copy(allocator, &previous->lineage, &result->lineage)
                        : litryn_edit_successor(allocator, &request->source, &previous->lineage,
                                                previous->marks.count, now, &result->lineage);
        /* Shared signatures describe values. Their optional pointer
         * comparison expires when the old record pool goes away. */
        result->epoch = previous->epoch + (by_identity ? 0u : 1u);
    }
    b.sparse = by_identity || (result->lineage.from && result->epoch);
    context_memo memo = {.allocator = allocator};
    b.memo = &memo;
    if (status == LITRYN_OK && request->retain)
    {
        status = litryn_vector_init(&memo.bytes, allocator, 1, 1);
    }
    if (status == LITRYN_OK && request->retain && !b.sparse)
    {
        status = sign_all(&b);
    }
    /* The paragraphs kept, and the runs made again between them. */
    b.previous = previous;
    if (status == LITRYN_OK && previous)
    {
        status = chosen ? choose_changes(&b, previous, &runs, &segments)
                        : shape_changes(&b, previous, &runs, &replaced, &segments, scratch);
    }
    size_t made = 0; /* Of the paragraphs now, made again. */
    const litryn_edit_range *run = runs.data;
    for (size_t k = 0; k < runs.length; ++k)
    {
        made += run[k].length;
    }
    memo_destroy(&memo);
    b.memo = NULL;
    litryn_vector_destroy(&scratch[0]);
    litryn_vector_destroy(&scratch[1]);
    litryn_typesetting_view prior = {0};
    if (status == LITRYN_OK && previous)
    {
        b.same_strings = b.shares || litryn_typography_store_same_strings(
                                         store, previous->strings->bytes.data,
                                         previous->string_bytes, previous->string_count);
        if (b.shares)
        {
            prior = view_of(previous);
            b.prior = &prior;
        }
    }
    if (status == LITRYN_OK && request->retain)
    {
        /* Its store's strings: the list `previous` holds when their stores share them, told those
         * added since, and else a new one. */
        if (previous && b.shares)
        {
            result->strings = previous->strings;
            ++result->strings->references;
        }
        else
        {
            status = strings_make(allocator, &result->strings);
        }
        string_list *told = result->strings;
        status = status == LITRYN_OK
                     ? litryn_typography_store_strings(store, &told->count, &told->bytes)
                     : status;
        result->string_count = status == LITRYN_OK ? told->count : 0;
        result->string_bytes = status == LITRYN_OK ? told->bytes.length : 0;
    }
    /* What joins `previous`'s runs names its lists: a failure only adds lists none names. */
    if (status == LITRYN_OK && previous)
    {
        result->lists = previous->lists;
        ++result->lists->references;
    }
    else if (status == LITRYN_OK)
    {
        status = lists_make(allocator, &result->lists);
    }
    b.tab_lists = result->lists ? &result->lists->table : NULL;
    if (status == LITRYN_OK && !previous && now)
    {
        const row_stretch all = {.count = now, .made = true};
        status = litryn_vector_append(&segments, &all, 1);
    }
    b.places = (row_places){.segments = segments.data, .count = segments.length};
    if (status == LITRYN_OK && previous)
    {
        b.places.old = view_of(previous);
        status = b.same_strings ? LITRYN_OK : kept_keys(&b, &segments);
    }
    if (status == LITRYN_OK && !previous)
    {
        status = shape_range(&b, 0, now, 0, 0);
    }
    /* Each run made again, up to one refused, its marks the result's in order against a store
     * sharing its records. */
    size_t moved = 0;
    size_t shaped = 0;
    for (size_t k = 0; status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED &&
                       previous && k < runs.length;
         ++k)
    {
        const size_t first = run[k].start + moved;
        b.signed_from = b.sparse ? first - shaped : 0;
        status =
            shape_range(&b, first, first + run[k].length, run[k].start, run[k].end - run[k].start);
        shaped += run[k].length;
        moved += run[k].length - (run[k].end - run[k].start);
    }
    litryn_shape_analysis_destroy(&b.analysis);
    litryn_vector_destroy(&b.items[0]);
    litryn_vector_destroy(&b.items[1]);
    litryn_vector_destroy(&b.output.wire);
    litryn_vector_destroy(&b.ten.wire);
    litryn_shape_joined_destroy(&b.joined);
    litryn_vector_destroy(&b.parts);
    litryn_vector_destroy(&b.held);
    litryn_math_layout_destroy(&b.math);
    const bool complete = b.report.outcome == LITRYN_TYPESETTING_SHAPED;
    if (status == LITRYN_OK && complete)
    {
        status = finish_rows(&b);
    }
    litryn_shape_drop_runs(b.places.keys);
    if (status == LITRYN_OK && complete && request->retain)
    {
        /* Signed whole, every paragraph has a mark of its own. */
        status = litryn_shape_marks_follow(&result->marks,
                                           previous && b.sparse ? &previous->marks : NULL, &runs,
                                           &b.marks, &replaced);
    }
    if (status == LITRYN_OK && complete && previous && made < now)
    {
        const litryn_vector none = result->changes;
        result->changes = runs;
        runs = none;
        b.report.work.kept_paragraphs = now - made;
        b.report.was = previous->rows.total[LITRYN_SHAPE_PARAGRAPHS];
        b.report.previous_generation = previous->generation;
        b.report.changes = result->changes.data;
        b.report.change_count = result->changes.length;
        /* The second shaping of a text is made from its first, which reads the same records. */
        b.report.told = chosen || result->lineage.from != 0;
        b.report.texts = result->texts.data;
        b.report.text_count = result->texts.length;
        b.report.records = b.report.told ? result->records.data : NULL;
        b.report.record_count = b.report.told ? result->records.length : 0;
    }
    if (status == LITRYN_OK && complete && request->retain && store)
    {
        result->lineage.stamp = request->source.stamp;
        result->store = litryn_typography_identity_take(allocator, store, spare);
        spare = NULL;
    }
    litryn_typography_identity_drop(spare);
    litryn_shape_mark **marks = b.marks.data;
    for (size_t i = 0; i < b.marks.length; ++i)
    {
        litryn_shape_mark_drop(marks[i]);
    }
    const probe *kept = replaced.data;
    for (size_t i = 0; i < replaced.length; ++i)
    {
        litryn_shape_mark_drop(kept[i].mark);
    }
    drop_pieces(&b.pieces);
    litryn_vector_destroy(&b.marks);
    litryn_vector_destroy(&b.pieces);
    litryn_vector_destroy(&b.signing);
    litryn_vector_destroy(&b.styles);
    litryn_vector_destroy(&b.scopes);
    litryn_vector_destroy(&b.objects);
    litryn_vector_destroy(&replaced);
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&segments);
    if (status == LITRYN_OK && complete)
    {
        b.report.result = result;
    }
    else
    {
        litryn_typesetting_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    else
    {
        out->paragraph = b.report.paragraph;
    }
    return status;
}

litryn_result litryn_typesetting_shape(litryn_allocator allocator,
                                       const litryn_typesetting_request *request,
                                       litryn_typesetting_report *out)
{
    return shape(allocator, request, request ? request->previous : NULL, NULL, 0, out);
}

litryn_result litryn_typesetting_choose(litryn_allocator allocator,
                                        const litryn_typesetting_request *request,
                                        const litryn_typesetting_result *probed,
                                        const litryn_typesetting_first_line *chosen, size_t count,
                                        litryn_typesetting_report *out)
{
    return chosen && count ? shape(allocator, request, probed, chosen, count, out)
                           : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_u64 litryn_typesetting_generation(const litryn_typesetting_result *result)
{
    return result ? result->generation : 0;
}

void litryn_typesetting_destroy(litryn_typesetting_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->parts);
    litryn_vector_destroy(&result->scalars);
    litryn_vector_destroy(&result->graphemes);
    litryn_vector_destroy(&result->runs);
    litryn_vector_destroy(&result->glyphs);
    litryn_vector_destroy(&result->clusters);
    litryn_blocks_destroy(&result->rows);
    litryn_blocks_destroy(&result->marks);
    litryn_vector_destroy(&result->environment);
    litryn_vector_destroy(&result->changes);
    litryn_vector_destroy(&result->texts);
    litryn_vector_destroy(&result->records);
    for (size_t i = 0; i < LITRYN_PARAGRAPH_SLOTS; ++i)
    {
        litryn_paragraph_result_drop(result->filled[i].shared);
    }
    strings_drop(result->strings);
    lists_drop(result->lists);
    litryn_edit_lineage_destroy(result->allocator, &result->lineage);
    litryn_typography_identity_drop(result->store);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_typesetting_result));
}

litryn_paragraph_filled litryn_typesetting_filled(const litryn_typesetting_result *r,
                                                  litryn_paragraph_slot slot)
{
    return r->filled[slot];
}

void litryn_typesetting_fill(litryn_typesetting_result *r, litryn_blocks *rows,
                             litryn_paragraph_slot slot, const litryn_paragraph_filled *filled)
{
    litryn_paragraph_result_drop(r->filled[slot].shared);
    r->filled[slot] = *filled;
    if (rows)
    {
        const litryn_blocks before = r->rows;
        r->rows = *rows;
        *rows = before;
        r->near = (litryn_typesetting_near){0}; /* Its reads stood in the rows before. */
    }
}

litryn_result litryn_typesetting_get(const litryn_typesetting_result *result,
                                     litryn_typesetting_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = view_of(result);
    return LITRYN_OK;
}

litryn_result litryn_typesetting_scalars_read(const litryn_typesetting_view *view, size_t first,
                                              size_t count, litryn_vector *out)
{
    if (!view || !out || out->element_size != sizeof(litryn_typesetting_scalar) ||
        first > view->scalar_count || count > view->scalar_count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->length = 0;
    PUT(litryn_vector_reserve(out, count));
    litryn_typesetting_scalar *to = out->data;
    for (size_t i = 0; i < count; ++i)
    {
        to[i] = litryn_typesetting_scalar_at(view, first + i);
    }
    out->length = count;
    return LITRYN_OK;
}

/* Whether two digits read where their texts are shown are shown alike, or neither is one. */
static bool digits_equal(const litryn_typesetting_view *a, const litryn_typesetting_scalar *x,
                         const litryn_typesetting_view *c, const litryn_typesetting_scalar *y)
{
    return x->digits && y->digits ? glyphs_equal(litryn_typesetting_digits_of(a, x), a->digit_pairs,
                                                 litryn_typesetting_digits_of(c, y), c->digit_pairs)
                                  : x->digits == y->digits;
}

bool litryn_typesetting_equal(const litryn_typesetting_result *a,
                              const litryn_typesetting_result *c)
{
    if (!a || !c)
    {
        return false;
    }
    const litryn_typesetting_view va = view_of(a);
    const litryn_typesetting_view vc = view_of(c);
    if ((a->retained &&
         (a->marks.count != va.paragraph_count || litryn_blocks_check(&a->marks) != LITRYN_OK)) ||
        (c->retained &&
         (c->marks.count != vc.paragraph_count || litryn_blocks_check(&c->marks) != LITRYN_OK)) ||
        litryn_blocks_check(&a->rows) != LITRYN_OK || litryn_blocks_check(&c->rows) != LITRYN_OK ||
        va.has_caps != vc.has_caps || va.has_first_lines != vc.has_first_lines ||
        va.paragraph_count != vc.paragraph_count || va.scalar_count != vc.scalar_count ||
        va.grapheme_count != vc.grapheme_count || va.run_count != vc.run_count ||
        va.glyph_count != vc.glyph_count || va.cluster_count != vc.cluster_count)
    {
        return false;
    }
    for (size_t i = 0; i < va.paragraph_count; ++i)
    {
        const litryn_typesetting_paragraph x_shaped = litryn_typesetting_paragraph_at(&va, i);
        const litryn_typesetting_paragraph *x = &x_shaped;
        const litryn_typesetting_paragraph y_shaped = litryn_typesetting_paragraph_at(&vc, i);
        const litryn_typesetting_paragraph *y = &y_shaped;
        if (x->input_paragraph != y->input_paragraph || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->policy != y->policy ||
            x->base_level != y->base_level || x->first_item != y->first_item ||
            x->first_scalar != y->first_scalar || x->scalar_count != y->scalar_count ||
            x->first_grapheme != y->first_grapheme || x->grapheme_count != y->grapheme_count ||
            x->first_run != y->first_run || x->run_count != y->run_count ||
            x->first_line != y->first_line || x->first_line_probe != y->first_line_probe ||
            x->has_cap != y->has_cap)
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.scalar_count; ++i)
    {
        const litryn_typesetting_scalar xs = litryn_typesetting_scalar_at(&va, i);
        const litryn_typesetting_scalar ys = litryn_typesetting_scalar_at(&vc, i);
        const litryn_typesetting_scalar *x = &xs;
        const litryn_typesetting_scalar *y = &ys;
        if (x->value != y->value || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->item != y->item ||
            x->grapheme != y->grapheme || x->kind != y->kind || x->level != y->level ||
            x->paired != y->paired || !script_equal(x->script, y->script) ||
            !digits_equal(&va, x, &vc, y))
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.grapheme_count; ++i)
    {
        const litryn_typesetting_grapheme xs = litryn_typesetting_grapheme_at(&va, i);
        const litryn_typesetting_grapheme ys = litryn_typesetting_grapheme_at(&vc, i);
        const litryn_typesetting_grapheme *x = &xs;
        const litryn_typesetting_grapheme *y = &ys;
        if (x->logical_start != y->logical_start || x->logical_length != y->logical_length ||
            x->first_scalar != y->first_scalar || x->scalar_count != y->scalar_count ||
            x->hard_break != y->hard_break || (!x->hard_break && x->face.value != y->face.value))
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.run_count; ++i)
    {
        const litryn_typesetting_run_view xv = litryn_typesetting_run_at(&va, i);
        const litryn_typesetting_run *x = xv.record;
        const litryn_typesetting_run_view yv = litryn_typesetting_run_at(&vc, i);
        const litryn_typesetting_run *y = yv.record;
        if (xv.paragraph != yv.paragraph || xv.logical_start != yv.logical_start ||
            xv.logical_length != yv.logical_length || x->opens != y->opens ||
            !litryn_typesetting_same_key(&x->key, &y->key) || x->face.value != y->face.value ||
            x->level != y->level || x->direction != y->direction ||
            !script_equal(x->script, y->script) || x->units_per_em != y->units_per_em ||
            x->capabilities != y->capabilities || xv.first_glyph != yv.first_glyph ||
            xv.glyph_count != yv.glyph_count || xv.first_cluster != yv.first_cluster ||
            xv.cluster_count != yv.cluster_count || x->drop_cap != y->drop_cap ||
            x->cap_text_face.value != y->cap_text_face.value ||
            x->cap_text_units_per_em != y->cap_text_units_per_em ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->cap_text_size},
                                         &(litryn_typesetting_key){.size = y->cap_text_size}) ||
            x->object != y->object || x->math != y->math || x->object_margin != y->object_margin ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->object_width},
                                         &(litryn_typesetting_key){.size = y->object_width}) ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->object_height},
                                         &(litryn_typesetting_key){.size = y->object_height}) ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->object_depth},
                                         &(litryn_typesetting_key){.size = y->object_depth}) ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->math_start},
                                         &(litryn_typesetting_key){.size = y->math_start}) ||
            !litryn_typesetting_same_key(&(litryn_typesetting_key){.size = x->math_end},
                                         &(litryn_typesetting_key){.size = y->math_end}) ||
            x->math_gap != y->math_gap || x->math_penalty != y->math_penalty ||
            x->joined != y->joined || x->apart != y->apart || x->tab_space != y->tab_space ||
            x->tab_stops.size_numerator != y->tab_stops.size_numerator ||
            x->tab_stops.size_denominator != y->tab_stops.size_denominator ||
            !litryn_tab_table_equal(va.tab_lists, x->tab_stops.list, vc.tab_lists,
                                    y->tab_stops.list))
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.glyph_count; ++i)
    {
        const litryn_typesetting_glyph xs = litryn_typesetting_glyph_at(&va, i);
        const litryn_typesetting_glyph ys = litryn_typesetting_glyph_at(&vc, i);
        const litryn_typesetting_glyph *x = &xs;
        const litryn_typesetting_glyph *y = &ys;
        if (x->glyph != y->glyph || x->x_advance != y->x_advance || x->y_advance != y->y_advance ||
            x->x_offset != y->x_offset || x->y_offset != y->y_offset || x->flags != y->flags ||
            x->cluster != y->cluster)
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.cluster_count; ++i)
    {
        const litryn_typesetting_cluster xs = litryn_typesetting_cluster_at(&va, i);
        const litryn_typesetting_cluster ys = litryn_typesetting_cluster_at(&vc, i);
        const litryn_typesetting_cluster *x = &xs;
        const litryn_typesetting_cluster *y = &ys;
        if (x->run != y->run || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->first_glyph != y->first_glyph ||
            x->glyph_count != y->glyph_count || x->flags != y->flags)
        {
            return false;
        }
    }
    return true;
}
