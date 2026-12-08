#include "typesetting.h"
#include "litryn/vector.h"
#include "typesetting_shape.h"
#include "utf8.h"

#include <SheenBidi/SBAlgorithm.h>
#include <SheenBidi/SBScriptLocator.h>
#include <stdint.h>
#include <string.h>
#include <utf8proc.h>

struct litryn_typesetting_result
{
    litryn_allocator allocator;
    const litryn_text_itemization *itemization;
    litryn_vector paragraphs, scalars, graphemes, runs, glyphs, clusters;
    /* With request->retain, each paragraph's exact shaping inputs (sign) and where they end. */
    litryn_vector signatures, marks;
    /* Each paragraph's chunk when keepable (else NULL), held while its signature is: a chunk
     * compared by address (sign_all) is then never another's. */
    litryn_vector held;
    litryn_typesetting_direction direction;
    litryn_u64 generation;
    bool retained;
};

typedef struct paragraph_mark
{
    size_t end;         /* Of its signature. */
    size_t records_end; /* Of its chunk part (sign_records). */
    size_t first_item;  /* Its first itemization item. */
    /* A first-line paragraph's form byte (sign_first_line), SIZE_MAX for none: zero as signed,
     * one once shaped as a probe, so that a later call never keeps the probe. */
    size_t form;
} paragraph_mark;

typedef struct builder
{
    const litryn_typesetting_request *request;
    litryn_text_itemization_view input;
    size_t item_at, mapping_at; /* Chunk cursors (litryn_text_item_at). */
    size_t key_item_at;         /* key_at's own: it runs between the other walks. */
    litryn_typesetting_result *result;
    litryn_typesetting_report report;
    litryn_vector codepoints;
    litryn_shape_output output;
    /* The paragraph's drop cap being shaped: the face and size its letters' own text has. */
    litryn_typesetting_face cap_text_face;
    litryn_quantity_length cap_text_size;
    /* The paragraph being shaped: where its first line's styled text ends (SIZE_MAX: none), and
     * whether key_at reads its items' first-line twins (LANGUAGE_12 §4). */
    size_t first_line_end;
    bool twin;
    /* The last prose script decided (script_glyphs): its owner, text and face, and the feature its
     * glyphs take, FEATURE_COUNT when synthesized. */
    litryn_authored_handle script_owner;
    size_t script_start, script_end;
    litryn_typesetting_face script_face;
    unsigned script_feature;
    /* The inline maths object being shaped, laid out once for all its pieces' runs. */
    litryn_math_layout math;
    size_t math_object; /* Its logical start; SIZE_MAX for none. */
} builder;

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_TYPESETTING_SHAPED) \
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

static litryn_result key_at(builder *b, size_t item, litryn_typesetting_key *out)
{
    const litryn_typography_context *context = litryn_typography_context_at(
        b->input.typography, litryn_text_item_at(&b->input, &b->key_item_at, item).context);
    if (context && b->twin && context->first_line)
    {
        context = litryn_typography_context_at(b->input.typography, context->first_line - 1);
    }
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_key){.family = context->values.font_family,
                                    .language = context->values.language,
                                    .size = context->values.font_size,
                                    .weight = context->values.weight,
                                    .style = context->values.style,
                                    .features_on = context->values.features_on,
                                    .features_off = context->values.features_off,
                                    .tracking = context->values.tracking,
                                    .position = context->values.position};
    return LITRYN_OK;
}

static litryn_result key_text(builder *b, litryn_typesetting_key key, const char **family,
                              const char **language)
{
    TRY(litryn_typography_get_text(b->input.typography, key.family, family));
    return litryn_typography_get_text(b->input.typography, key.language, language);
}

static litryn_result key_equal(builder *b, litryn_typesetting_key a, litryn_typesetting_key c,
                               bool *out)
{
    *out = false;
    if (a.weight != c.weight || a.style != c.style || a.family.length != c.family.length ||
        a.language.length != c.language.length || a.features_on != c.features_on ||
        a.features_off != c.features_off || !litryn_typesetting_same_tracking(&a, &c) ||
        !litryn_typesetting_same_position(&a, &c))
    {
        return LITRYN_OK;
    }
    bool equal;
    TRY(litryn_quantity_equal(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a.size},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = c.size}, &equal));
    if (!equal)
    {
        return LITRYN_OK;
    }
    const char *af;
    const char *al;
    const char *cf;
    const char *cl;
    TRY(key_text(b, a, &af, &al));
    TRY(key_text(b, c, &cf, &cl));
    *out = memcmp(af, cf, a.family.length) == 0 && memcmp(al, cl, a.language.length) == 0;
    return LITRYN_OK;
}

/* The only UTF-8 decoding pass. utf8proc sees actual logical scalars. The separate
 * UTF-32 scratch buffer initially holds only the bidi HardBreak substitution. */
static litryn_result decode(builder *b, const litryn_text_paragraph *input,
                            litryn_typesetting_paragraph *paragraph)
{
    litryn_typesetting_result *r = b->result;
    litryn_vector_clear(&b->codepoints);
    litryn_utf8_decoder decoder = {.valid = true};
    utf8proc_int32_t state = 0;
    utf8proc_int32_t previous = 0;
    size_t start = input->logical_start;
    size_t item = input->first_item;
    const size_t items_end = input->first_item + input->item_count;
    /* The item scalars are in, read once each as the scan passes it. */
    litryn_text_item current = {0};
    if (item < items_end)
    {
        current = litryn_text_item_at(&b->input, &b->item_at, item);
    }
    const size_t end = start + input->logical_length;
    size_t grapheme = r->graphemes.length;
    for (size_t offset = start; offset < end; ++offset)
    {
        if (!litryn_utf8_decode_byte(&decoder, b->input.utf8[offset]))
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
        const bool boundary =
            start == input->logical_start ||
            utf8proc_grapheme_break_stateful(previous, (utf8proc_int32_t)value, &state);
        previous = (utf8proc_int32_t)value;
        if (boundary)
        {
            grapheme = r->graphemes.length;
            const litryn_typesetting_grapheme record = {
                .logical_start = (litryn_u32)start,
                .first_scalar = (litryn_u32)r->scalars.length,
                .hard_break = current.kind == LITRYN_TEXT_ITEM_HARD_BREAK};
            TRY(litryn_vector_append(&r->graphemes, &record, 1));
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
                                                  .kind = current.kind};
        TRY(litryn_vector_append(&r->scalars, &scalar, 1));
        const uint32_t bidi = scalar.kind == LITRYN_TEXT_ITEM_HARD_BREAK ? UINT32_C(0x2028) : value;
        TRY(litryn_vector_append(&b->codepoints, &bidi, 1));
        start = offset + 1;
    }
    if (decoder.have != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    paragraph->scalar_count = r->scalars.length - paragraph->first_scalar;
    paragraph->grapheme_count = r->graphemes.length - paragraph->first_grapheme;
    b->report.work.logical_bytes += input->logical_length;
    b->report.work.scalars += paragraph->scalar_count;
    b->report.work.graphemes += paragraph->grapheme_count;
    if (paragraph->scalar_count > b->report.work.peak_paragraph_scalars)
    {
        b->report.work.peak_paragraph_scalars = paragraph->scalar_count;
    }
    return LITRYN_OK;
}

static litryn_result analyze(builder *b, litryn_typesetting_paragraph *paragraph)
{
    const size_t count = paragraph->scalar_count;
    paragraph->base_level = b->request->direction == LITRYN_TYPESETTING_RTL ? 1 : 0;
    if (count == 0)
    {
        return LITRYN_OK;
    }
    /* Conservative representability cap for pinned dependency scratch allocations
     * (length+2 links/types/flags and queue blocks). A limit is never truncation. */
    if (count > UINT32_MAX || count > (SIZE_MAX - 65536) / 256)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_typesetting_scalar *scalars =
        (litryn_typesetting_scalar *)b->result->scalars.data + paragraph->first_scalar;
    SBCodepointSequence sequence = {.stringEncoding = SBStringEncodingUTF32,
                                    .stringBuffer = b->codepoints.data,
                                    .stringLength = (SBUInteger)count};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
    if (algorithm == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const SBBidiType *types = SBAlgorithmGetBidiTypesPtr(algorithm);
    for (size_t i = 0; i < count; ++i)
    {
        if (types[i] == SBBidiTypeB)
        {
            SBAlgorithmRelease(algorithm);
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_BIDI_PARAGRAPH_BOUNDARY,
                          scalars[i].logical_start, scalars[i].logical_length);
        }
    }
    const SBLevel requested = b->request->direction == LITRYN_TYPESETTING_AUTO
                                  ? SBLevelDefaultLTR
                                  : paragraph->base_level;
    SBParagraphRef bidi = SBAlgorithmCreateParagraph(algorithm, 0, (SBUInteger)count, requested);
    if (bidi == NULL)
    {
        SBAlgorithmRelease(algorithm);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const size_t actual = (size_t)SBParagraphGetLength(bidi);
    if (SBParagraphGetOffset(bidi) != 0 || actual != count)
    {
        SBParagraphRelease(bidi);
        SBAlgorithmRelease(algorithm);
        const size_t where = actual == 0 ? 0 : actual > count ? count - 1 : actual - 1;
        return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_BIDI_PARAGRAPH_BOUNDARY,
                      scalars[where].logical_start, scalars[where].logical_length);
    }
    paragraph->base_level = SBParagraphGetBaseLevel(bidi);
    const SBLevel *levels = SBParagraphGetLevelsPtr(bidi);
    for (size_t i = 0; i < count; ++i)
    {
        scalars[i].level = levels[i];
        if (i == 0 || levels[i] != levels[i - 1])
        {
            ++b->report.work.bidi_runs;
        }
    }
    SBParagraphRelease(bidi);
    SBAlgorithmRelease(algorithm);
    /* Script analysis sees real logical scalars, never the bidi-only substitute. */
    for (size_t i = 0; i < count; ++i)
    {
        ((uint32_t *)b->codepoints.data)[i] = scalars[i].value;
    }
    SBScriptLocatorRef locator = SBScriptLocatorCreate();
    if (locator == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    SBScriptLocatorLoadCodepoints(locator, &sequence);
    size_t covered = 0;
    while (SBScriptLocatorMoveNext(locator))
    {
        const SBScriptAgent *agent = SBScriptLocatorGetAgent(locator);
        const size_t offset = (size_t)agent->offset;
        const size_t length = (size_t)agent->length;
        if (offset != covered || length == 0 || length > count - covered)
        {
            SBScriptLocatorRelease(locator);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const uint32_t tag = SBScriptGetUnicodeTag(agent->script);
        const litryn_typesetting_script script = {
            .tag = {(unsigned char)(tag >> 24), (unsigned char)(tag >> 16),
                    (unsigned char)(tag >> 8), (unsigned char)tag}};
        for (size_t i = offset; i < offset + length; ++i)
        {
            scalars[i].script = script;
        }
        covered += length;
        ++b->report.work.script_runs;
    }
    SBScriptLocatorRelease(locator);
    return covered == count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One operation-local pending run retains a resolver token only until shaping.
 * Later result records contain only face value IDs and copied design-unit data. */
typedef struct pending_run
{
    bool active;
    litryn_typesetting_shape_request request;
    size_t first_scalar, scalar_count;
    size_t context;    /* The typography context its key was read from. */
    bool first_line;   /* Read from its twin (builder.twin). */
    bool tab;          /* A tab, always a run of its own (LANGUAGE_12 §4). */
    bool object;       /* An inline object, always a run of its own (LANGUAGE_12 §5). */
    unsigned char cap; /* A drop cap's letters, never with others: the lines it drops. */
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

/* A drop cap's size (LANGUAGE_12 §4), exactly: its cap height, in its own face, runs from its
 * text's cap height on the first line to the baseline `lines` - 1 pitches below, a pitch being the
 * height of a line of its text: its strut, or its text's font where that reaches further. A face
 * without a cap height is taken as 0.7 em. */
static litryn_result cap_size(builder *b, unsigned lines, litryn_typesetting_face face,
                              litryn_quantity_length *out)
{
    litryn_typesetting_strut strut = {0};
    TRY(b->request->strut(b->request->strut_user, b->report.paragraph, &strut));
    litryn_typesetting_face_metrics text, cap;
    TRY(face_metrics(b, b->cap_text_face, &text));
    TRY(face_metrics(b, face, &cap));
    const litryn_quantity zero = {.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = {{0, 1, false}, {0, 1, false}}};
    litryn_quantity above = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = strut.above};
    litryn_quantity below = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = strut.below};
    litryn_quantity reach, pitch, step, count, size, metric = zero;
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

/* A tab's stops: its paragraph's `tab-size` and `tab-stops`, leaders included. */
static litryn_result tab_stops_of(builder *b, size_t context, litryn_tab_stops *out)
{
    const litryn_typography_context *own =
        litryn_typography_context_at(b->input.typography, context);
    const litryn_typography_context *scope =
        own ? litryn_typography_context_at(b->input.typography, own->paragraph_scope) : NULL;
    if (!scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_tab_stops(&scope->paragraph_defaults, out);
    return LITRYN_OK;
}

/* The owner of the prose script holding `context` (its outermost context with a position), or a
 * null handle. A first line's twin shares its script's owner. */
static litryn_authored_handle script_owner(const builder *b, size_t context)
{
    litryn_authored_handle owner = litryn_authored_handle_null();
    for (size_t at = context;;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(b->input.typography, at);
        if (!c || c->values.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL)
        {
            return owner;
        }
        owner = c->owner;
        if (c->parent >= at)
        {
            return owner;
        }
        at = c->parent;
    }
}

/* A prose script's glyphs (LANGUAGE_12 §12), decided once for its whole text and the run's face
 * before any line is broken: the feature whose glyphs every character has, or FEATURE_COUNT, which
 * synthesizes it (synthesized_script). Its text is every item of its paragraph's contiguous text
 * that the same script holds. */
static litryn_result script_glyphs(builder *b, const pending_run *pending, unsigned *out)
{
    *out = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    const litryn_typesetting_shape_request *q = &pending->request;
    if (!b->request->script_glyphs)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_scalar *scalars = b->result->scalars.data;
    const size_t first = scalars[pending->first_scalar].item;
    const size_t last = scalars[pending->first_scalar + pending->scalar_count - 1].item;
    size_t cursor = b->key_item_at;
    const litryn_authored_handle owner =
        script_owner(b, litryn_text_item_at(&b->input, &cursor, first).context);
    size_t start = q->logical_start, end = q->logical_start + q->logical_length;
    for (size_t i = first; i-- > 0;)
    {
        const litryn_text_item item = litryn_text_item_at(&b->input, &cursor, i);
        if (item.logical_start < q->context_start ||
            !litryn_authored_handle_equal(script_owner(b, item.context), owner))
        {
            break;
        }
        start = item.logical_start;
    }
    for (size_t i = last + 1; i < b->input.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_at(&b->input, &cursor, i);
        if (item.logical_start + item.logical_length > q->context_start + q->context_length ||
            !litryn_authored_handle_equal(script_owner(b, item.context), owner))
        {
            break;
        }
        end = item.logical_start + item.logical_length;
    }
    if (litryn_authored_handle_equal(b->script_owner, owner) && b->script_start == start &&
        b->script_end == end && b->script_face.value == q->face.value)
    {
        *out = b->script_feature;
        return LITRYN_OK;
    }
    unsigned feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    TRY(b->request->script_glyphs(b->request->script_glyphs_user, q->face, q->key.position,
                                  b->input.utf8 + start, end - start, &feature));
    const bool superscript = q->key.position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
    if (feature != LITRYN_TYPOGRAPHY_FEATURE_COUNT &&
        (superscript ? feature != LITRYN_TYPOGRAPHY_FEATURE_SUPS
                     : feature != LITRYN_TYPOGRAPHY_FEATURE_SUBS &&
                           feature != LITRYN_TYPOGRAPHY_FEATURE_SINF))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->script_owner = owner;
    b->script_start = start;
    b->script_end = end;
    b->script_face = q->face;
    b->script_feature = feature;
    *out = feature;
    return LITRYN_OK;
}

/* A synthesized prose script (LANGUAGE_12 §12): 7/12 of its text's size, a superscript's baseline
 * raised 1/3 of that size (4/7 of its own) and a subscript's lowered 1/6 (2/7 of its own). */
static litryn_result synthesized_script(litryn_typesetting_key *key)
{
    litryn_quantity ratio, size;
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
    litryn_quantity ratio, product;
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

/* An inline maths object's run (LANGUAGE_12 §12): its notation laid out in its run's maths face
 * (math_layout.h), once per object, and the run's piece of it (or the space between two pieces):
 * its glyphs after its space's in its one cluster, each advancing nothing, its place on the whole
 * box's grid as its offsets and its level and size in its flags; each rule as two glyph records of
 * glyph 0 (LITRYN_TYPESETTING_GLYPH_MATH_RULE), its corner then its extent. The run's extent,
 * height and depth are its piece's at its text's size; one piece is the whole box. */
static litryn_result math_run(builder *b, const litryn_text_object *box,
                              litryn_typesetting_run *run)
{
    if (b->math_object != box->logical_start)
    {
        litryn_math_layout_destroy(&b->math);
        b->math_object = SIZE_MAX;
        litryn_math_face face = {0};
        bool found = false;
        TRY(b->request->math_face(b->request->math_face_user, run->face, &face, &found));
        if (!found || face.units_per_em != run->units_per_em)
        {
            /* A declared `math-font` whose face has no MATH table is that property's fault. */
            return refuse(b,
                          box->math_family_length ? LITRYN_TYPESETTING_MATH_FONT
                                                  : LITRYN_TYPESETTING_MATH_UNAVAILABLE,
                          box->logical_start, litryn_text_object_length(box));
        }
        /* An empty notation has no bytes, nor a pool to point into. */
        static const unsigned char none[1] = {0};
        const unsigned char *notation =
            box->math_length ? b->input.math_bytes + box->math_start : none;
        litryn_math_tree tree = {0};
        litryn_math_parse_report parsed = {0};
        TRY(litryn_math_parse(b->result->allocator, notation, box->math_length, box->display, &tree,
                              &parsed));
        litryn_math_layout_report laid = {0};
        litryn_result s = LITRYN_OK;
        if (parsed.problem == LITRYN_MATH_PARSED)
        {
            s = litryn_math_layout_build(b->result->allocator, &tree, notation, &face, box->display,
                                         &b->math, &laid);
        }
        litryn_math_tree_destroy(&tree);
        TRY(s);
        if (parsed.problem != LITRYN_MATH_PARSED || laid.problem != LITRYN_MATH_LAID_OUT)
        {
            litryn_math_layout_destroy(&b->math);
            return refuse(b, LITRYN_TYPESETTING_MATH_REFUSED, box->logical_start,
                          litryn_text_object_length(box));
        }
        if (b->math.piece_count != box->math_breaks + 1)
        {
            litryn_math_layout_destroy(&b->math);
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Itemization cut it otherwise. */
        }
        b->math_object = box->logical_start;
    }
    const litryn_math_layout *layout = &b->math;
    const size_t at = (run->logical_start - box->logical_start) / 3u;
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
    while (u0 < layout->glue_count &&
           (layout->glues[u0].piece < index ||
            (layout->glues[u0].piece == index && !layout->glues[u0].gap && gap)))
    {
        ++u0;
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
                .x_offset = (int32_t)g->x,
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
        const litryn_typesetting_glyph pair[2] = {{.x_offset = (int32_t)r->x,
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
    if (added > UINT32_MAX - run->glyph_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    run->glyph_count += added;
    litryn_typesetting_cluster *cluster =
        &((litryn_typesetting_cluster *)b->result->clusters.data)[run->first_cluster];
    cluster->glyph_count += (litryn_u32)added;
    run->math = true;
    run->math_gap = gap;
    run->math_penalty = gap ? piece->penalty : 0;
    TRY(math_length(run->key.size, start, run->units_per_em, &run->math_start));
    TRY(math_length(run->key.size, end, run->units_per_em, &run->math_end));
    TRY(math_length(run->key.size, end - start, run->units_per_em, &run->object_width));
    run->object_height = run->object_depth = (litryn_quantity_length){0};
    if (!gap)
    {
        TRY(math_length(run->key.size, piece->height, run->units_per_em, &run->object_height));
        TRY(math_length(run->key.size, piece->depth, run->units_per_em, &run->object_depth));
    }
    return LITRYN_OK;
}

static litryn_result finish_run(builder *b, pending_run *pending)
{
    if (!pending->active)
    {
        return LITRYN_OK;
    }
    /* A prose script takes its face's glyphs, shaped with their feature, or is synthesized from
     * its shaped text. A tab, an object or a drop cap in one is set as text around it is. */
    bool synthesized = false;
    if (pending->request.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
        (pending->tab || pending->object || pending->cap))
    {
        pending->request.key.position = LITRYN_TYPOGRAPHY_POSITION_NORMAL;
    }
    if (pending->request.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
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
     * advances nothing (LANGUAGE_12 §5). */
    static const unsigned char space[] = " ";
    const litryn_typesetting_scalar blank = {.value = ' ', .logical_length = 1};
    litryn_typesetting_shape_request object = *q;
    if (pending->object)
    {
        object.utf8 = space;
        object.logical_start = object.context_start = 0;
        object.logical_length = object.context_length = 1;
        object.pre_context_count = object.post_context_count = 0;
        object.beginning = object.ending = true;
    }
    TRY(litryn_shape_collect(
        &b->output, pending->object ? &object : q,
        pending->object
            ? &blank
            : (const litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar,
        pending->object ? 1 : pending->scalar_count, sizeof(litryn_typesetting_scalar),
        offsetof(litryn_typesetting_scalar, logical_start), sizeof(litryn_u32), b->request->shape,
        b->request->shape_user, &outcome));
    if (outcome != LITRYN_TYPESETTING_SHAPED)
    {
        return refuse(b, outcome, q->logical_start, q->logical_length);
    }
    litryn_typesetting_run run = {.paragraph = b->report.paragraph,
                                  .logical_start = q->logical_start,
                                  .logical_length = q->logical_length,
                                  .context_start = q->context_start,
                                  .context_length = q->context_length,
                                  .key = q->key,
                                  .face = q->face,
                                  .level = q->level,
                                  .direction = q->direction,
                                  .script = q->script,
                                  .units_per_em = b->output.units_per_em,
                                  .capabilities = b->output.capabilities,
                                  .drop_cap = pending->cap};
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
    TRY(litryn_shape_publish(b->output.wire.data, b->output.wire.length, b->result->runs.length,
                             &run, &b->result->glyphs, &b->result->clusters));
    {
        litryn_typesetting_cluster *clusters = b->result->clusters.data;
        for (size_t i = run.first_cluster; i < run.first_cluster + run.cluster_count; ++i)
        {
            if (clusters[i].logical_length == 1 && b->input.utf8[clusters[i].logical_start] == '.')
            {
                clusters[i].flags |= LITRYN_TYPESETTING_CLUSTER_DECIMAL;
            }
        }
    }
    if (pending->tab)
    {
        litryn_typesetting_cluster *clusters = b->result->clusters.data;
        for (size_t i = run.first_cluster; i < run.first_cluster + run.cluster_count; ++i)
        {
            clusters[i].flags |= LITRYN_TYPESETTING_CLUSTER_TAB;
        }
        litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
        for (size_t i = run.first_glyph; i < run.first_glyph + run.glyph_count; ++i)
        {
            run.tab_space += glyphs[i].x_advance;
            glyphs[i].x_advance = 0;
        }
        TRY(tab_stops_of(b, pending->context, &run.tab_stops));
    }
    if (pending->object)
    {
        const litryn_text_object *box = litryn_text_object_holding(&b->input, run.logical_start);
        if (!box || run.cluster_count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_typesetting_cluster *cluster =
            &((litryn_typesetting_cluster *)b->result->clusters.data)[run.first_cluster];
        cluster->flags = LITRYN_TYPESETTING_CLUSTER_OBJECT;
        litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
        for (size_t i = run.first_glyph; i < run.first_glyph + run.glyph_count; ++i)
        {
            glyphs[i].x_advance = glyphs[i].y_advance = glyphs[i].x_offset = glyphs[i].y_offset = 0;
            glyphs[i].flags = 0;
        }
        run.object = true;
        run.object_width = box->width;
        run.object_height = box->height;
        if (box->math)
        {
            TRY(math_run(b, box, &run));
        }
    }
    b->report.work.glyphs += run.glyph_count;
    b->report.work.clusters += run.cluster_count;
    TRY(litryn_vector_append(&b->result->runs, &run, 1));
    ++b->report.work.shape_runs;
    pending->active = false;
    return LITRYN_OK;
}

static litryn_result shape_paragraph(builder *b, const litryn_typesetting_paragraph *paragraph)
{
    litryn_typesetting_result *r = b->result;
    litryn_typesetting_scalar *scalars = r->scalars.data;
    litryn_typesetting_grapheme *graphemes = r->graphemes.data;
    pending_run pending = {0};
    size_t context_start = paragraph->logical_start;
    size_t context_end = context_start;
    size_t scan = paragraph->first_scalar;
    /* Its drop cap (LANGUAGE_12 §4): up to drop-cap-letters grapheme clusters of text from its
     * start (past suppressed spaces), before any space, tab, break or other item. */
    const size_t end = paragraph->first_grapheme + paragraph->grapheme_count;
    const litryn_publishing_paragraph *defaults =
        &b->input.paragraphs[paragraph->input_paragraph].paragraph_defaults;
    size_t cap_first = end, cap_end = end;
    unsigned cap_lines = 0;
    const litryn_typography_context *cap_context = NULL;
    if ((defaults->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && defaults->drop_cap)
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
               b->input.utf8[graphemes[i].logical_start] != '\t')
        {
            ++i;
        }
        cap_end = i;
        if (cap_end == cap_first)
        {
            cap_first = cap_end = end;
        }
        else if ((paragraph->base_level & 1u) || !b->request->strut)
        {
            /* Right-to-left caps are not built yet: refused where they stand. */
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
                          graphemes[cap_first].logical_start,
                          graphemes[cap_end - 1].logical_start +
                              graphemes[cap_end - 1].logical_length -
                              graphemes[cap_first].logical_start);
        }
        else
        {
            cap_lines = defaults->drop_cap;
            cap_context = defaults->drop_cap_context
                              ? litryn_typography_context_at(b->input.typography,
                                                             defaults->drop_cap_context - 1)
                              : NULL;
            if (defaults->drop_cap_context && !cap_context)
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
            TRY(finish_run(b, &pending));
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
            context_end = scan == paragraph->first_scalar + paragraph->scalar_count
                              ? paragraph->logical_start + paragraph->logical_length
                              : scalars[scan].logical_start;
        }
        /* Its first line's text takes its contexts' twins (LANGUAGE_12 §4). */
        b->twin = b->first_line_end != SIZE_MAX && g->logical_start < b->first_line_end;
        /* One context gives one key: only a different context is compared by value. */
        const size_t context = litryn_text_item_at(&b->input, &b->item_at, first.item).context;
        litryn_typesetting_key key;
        TRY(key_at(b, first.item, &key));
        size_t same_item = first.item; /* An item whose context is this one. */
        for (size_t j = 1; j < g->scalar_count; ++j)
        {
            const litryn_typesetting_scalar current = scalars[g->first_scalar + j];
            bool equal = true;
            if (current.item != same_item &&
                litryn_text_item_at(&b->input, &b->item_at, current.item).context == context)
            {
                same_item = current.item;
            }
            if (current.item != same_item)
            {
                litryn_typesetting_key other;
                TRY(key_at(b, current.item, &other));
                TRY(key_equal(b, key, other, &equal));
            }
            litryn_typesetting_outcome outcome =
                !equal ? LITRYN_TYPESETTING_MIXED_STYLE_GRAPHEME
                : current.level != first.level || !script_equal(current.script, first.script)
                    ? LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY
                    : LITRYN_TYPESETTING_SHAPED;
            if (outcome != LITRYN_TYPESETTING_SHAPED)
            {
                TRY(finish_run(b, &pending));
                return refuse(b, outcome, g->logical_start, g->logical_length);
            }
        }
        if (cap && i == cap_first)
        {
            /* The cap's text: the face and size its letters have on their own. */
            const char *own_family;
            const char *own_language;
            TRY(key_text(b, key, &own_family, &own_language));
            const litryn_typesetting_font_request own = {.key = key,
                                                         .family = own_family,
                                                         .language = own_language,
                                                         .utf8 = b->input.utf8 + g->logical_start,
                                                         .logical_start = g->logical_start,
                                                         .logical_length = g->logical_length,
                                                         .scalars = scalars + g->first_scalar,
                                                         .scalar_count = g->scalar_count};
            litryn_typesetting_font text_font = {0};
            ++b->report.work.fallback_calls;
            TRY(b->request->resolve_font(b->request->font_user, &own, &text_font));
            if (!text_font.found)
            {
                TRY(finish_run(b, &pending));
                return refuse(b, LITRYN_TYPESETTING_FONT_UNAVAILABLE, g->logical_start,
                              g->logical_length);
            }
            b->cap_text_face = text_font.face;
            b->cap_text_size = key.size;
        }
        if (cap && cap_context)
        {
            /* Its style's text over the paragraph's; its size is the cap's own. */
            const litryn_typography_values *v = &cap_context->values;
            key = (litryn_typesetting_key){.family = v->font_family,
                                           .language = v->language,
                                           .size = key.size,
                                           .weight = v->weight,
                                           .style = v->style,
                                           .features_on = v->features_on,
                                           .features_off = v->features_off};
        }
        bool equal = false;
        if (pending.active)
        {
            equal = pending.context == context && pending.first_line == b->twin;
            if (!equal)
            {
                TRY(key_equal(b, pending.request.key, key, &equal));
            }
        }
        /* A tab is a run of its own, so its line can set its advance alone; so is an inline
         * object, whose advance is its width. */
        const bool tab = g->logical_length == 1 && b->input.utf8[g->logical_start] == '\t';
        const bool object = first.kind == LITRYN_TEXT_ITEM_OBJECT;
        if (((tab || cap || object) && first.level % 2) || (object && g->scalar_count != 1))
        {
            /* Right-to-left tabs, caps and objects are not built yet, nor an object a mark
             * joins: refused where they stand. */
            TRY(finish_run(b, &pending));
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY, g->logical_start,
                          g->logical_length);
        }
        if (pending.active && (!equal || tab || pending.tab || object || pending.object ||
                               (pending.cap != 0) != cap || first.level != pending.request.level ||
                               !script_equal(first.script, pending.request.script)))
        {
            TRY(finish_run(b, &pending));
        }
        const char *family;
        const char *language;
        TRY(key_text(b, key, &family, &language));
        /* An object's font is its text's for a space (finish_run shapes it as one). */
        litryn_typesetting_scalar blank = scalars[g->first_scalar];
        blank.value = ' ';
        blank.kind = LITRYN_TEXT_ITEM_TEXT;
        blank.logical_length = 1;
        const litryn_typesetting_font_request font_request = {
            .key = key,
            .family = family,
            .language = language,
            .utf8 = object ? (const unsigned char *)" " : b->input.utf8 + g->logical_start,
            .logical_start = g->logical_start,
            .logical_length = object ? 1 : g->logical_length,
            .scalars = object ? &blank : scalars + g->first_scalar,
            .scalar_count = g->scalar_count};
        /* Maths is set in the maths face (LANGUAGE_12 §12), its space too. */
        const litryn_text_object *math_object =
            object ? litryn_text_object_holding(&b->input, g->logical_start) : NULL;
        const bool math = math_object && math_object->math;
        litryn_typesetting_font_request math_request = font_request;
        if (math)
        {
            /* Its `math-font`, a declared family, else the release's (LANGUAGE_12 §6). */
            const bool declared = math_object->math_family_length != 0;
            if ((!declared && !b->request->math_family_length) || !b->request->math_face)
            {
                TRY(finish_run(b, &pending));
                return refuse(b, LITRYN_TYPESETTING_MATH_UNAVAILABLE, g->logical_start,
                              g->logical_length);
            }
            math_request.family = declared ? (const char *)b->input.math_bytes +
                                                 math_object->math_start + math_object->math_length
                                           : b->request->math_family;
            math_request.key.family.length =
                declared ? math_object->math_family_length : b->request->math_family_length;
            math_request.key.weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
            math_request.key.style = LITRYN_TYPOGRAPHY_NORMAL_STYLE;
        }
        litryn_typesetting_font font = {0};
        ++b->report.work.fallback_calls;
        TRY(b->request->resolve_font(b->request->font_user, math ? &math_request : &font_request,
                                     &font));
        if (!font.found)
        {
            TRY(finish_run(b, &pending));
            return refuse(b,
                          !math                             ? LITRYN_TYPESETTING_FONT_UNAVAILABLE
                          : math_object->math_family_length ? LITRYN_TYPESETTING_MATH_FONT
                                                            : LITRYN_TYPESETTING_MATH_UNAVAILABLE,
                          g->logical_start, g->logical_length);
        }
        g->face = font.face;
        if (pending.active && font.face.value != pending.request.face.value)
        {
            TRY(finish_run(b, &pending));
        }
        if (!pending.active)
        {
            pending = (pending_run){.active = true,
                                    .first_line = b->twin,
                                    .tab = tab,
                                    .object = object,
                                    .cap = cap ? (unsigned char)cap_lines : 0,
                                    .context = context,
                                    .first_scalar = g->first_scalar,
                                    .request = {.utf8 = b->input.utf8,
                                                .logical_start = g->logical_start,
                                                .context_start = context_start,
                                                .context_length = context_end - context_start,
                                                .beginning = g->logical_start == context_start,
                                                .key = key,
                                                .family = family,
                                                .language = language,
                                                .face = font.face,
                                                .font_token = font.token,
                                                .level = first.level,
                                                .direction = first.level % 2 == 0
                                                                 ? LITRYN_TYPESETTING_LTR
                                                                 : LITRYN_TYPESETTING_RTL,
                                                .script = first.script}};
        }
        pending.scalar_count += g->scalar_count;
        pending.request.logical_length =
            g->logical_start + g->logical_length - pending.request.logical_start;
        pending.request.ending = g->logical_start + g->logical_length == context_end;
    }
    return finish_run(b, &pending);
}

/* Whether paragraph i sets its first line in a style (LANGUAGE_12 §4): text in a scope with one,
 * not a list's marker, an object or an empty line. */
static bool first_lined(const builder *b, size_t i)
{
    const litryn_text_paragraph *p = &b->input.paragraphs[i];
    return p->paragraph_defaults.first_line_context && p->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
           !p->list_marker && !p->object && !p->transient;
}

/* Paragraph i's first-line request (litryn_typesetting_request.first_line). */
static litryn_result first_line_request(const builder *b, size_t i, litryn_u64 *words,
                                        size_t *count, size_t *styled)
{
    *count = 0;
    *styled = LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN;
    TRY_PLAIN(b->request->first_line(b->request->first_line_user, i, words, count, styled));
    return *count <= LITRYN_TYPESETTING_FIRST_LINE_WORDS ? LITRYN_OK
                                                         : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Where paragraph `p`'s first segment ends: after its first hard break (where a line ending at it
 * ends), or at its end. */
static size_t first_segment_end(const builder *b, const litryn_typesetting_paragraph *p)
{
    const litryn_typesetting_grapheme *graphemes = b->result->graphemes.data;
    for (size_t i = p->first_grapheme; i < p->first_grapheme + p->grapheme_count; ++i)
    {
        if (graphemes[i].hard_break)
        {
            return graphemes[i].logical_start + graphemes[i].logical_length;
        }
    }
    return p->logical_start + p->logical_length;
}

static litryn_result shape_range(builder *b, size_t from, size_t to)
{
    for (size_t i = from; i < to; ++i)
    {
        b->report.paragraph = i;
        const litryn_text_paragraph *input = &b->input.paragraphs[i];
        litryn_typesetting_paragraph paragraph = {.input_paragraph = i,
                                                  .logical_start = input->logical_start,
                                                  .logical_length = input->logical_length,
                                                  .policy = b->request->direction,
                                                  .first_scalar = b->result->scalars.length,
                                                  .first_grapheme = b->result->graphemes.length,
                                                  .first_run = b->result->runs.length,
                                                  .first_line = LITRYN_TYPESETTING_FIRST_LINE_NONE};
        TRY(decode(b, input, &paragraph));
        TRY(analyze(b, &paragraph));
        b->first_line_end = SIZE_MAX;
        if (first_lined(b, i))
        {
            if (!b->request->first_line)
            {
                return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
                              input->logical_start, input->logical_length);
            }
            litryn_u64 words[LITRYN_TYPESETTING_FIRST_LINE_WORDS];
            size_t count, styled;
            TRY(first_line_request(b, i, words, &count, &styled));
            const size_t segment = first_segment_end(b, &paragraph);
            if (styled == LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN)
            {
                /* A probe: its whole first segment styled, never kept as its final shaping. */
                styled = segment - paragraph.logical_start;
                paragraph.first_line_probe = true;
                ++b->report.work.first_line_probes;
                if (b->request->retain)
                {
                    const paragraph_mark *marks = b->result->marks.data;
                    if (i >= b->result->marks.length || marks[i].form == SIZE_MAX)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    ((unsigned char *)b->result->signatures.data)[marks[i].form] = 1;
                }
            }
            else if (styled > segment - paragraph.logical_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            paragraph.first_line = styled;
            b->first_line_end = paragraph.logical_start + styled;
        }
        litryn_result shaped = shape_paragraph(b, &paragraph);
        b->twin = false;
        b->first_line_end = SIZE_MAX;
        TRY(shaped);
        paragraph.run_count = b->result->runs.length - paragraph.first_run;
        TRY(litryn_vector_append(&b->result->paragraphs, &paragraph, 1));
        ++b->report.work.paragraphs;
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

/* A signature's bytes, gathered in a small buffer and appended a buffer at a time (appending a
 * number at a time cost most of the signing). */
typedef struct signer
{
    litryn_vector *out;
    size_t n;
    unsigned char buffer[1024];
} signer;

static litryn_result flush(signer *w)
{
    litryn_result s = w->n ? litryn_vector_append(w->out, w->buffer, w->n) : LITRYN_OK;
    w->n = 0;
    return s;
}

static litryn_result put(signer *w, const void *bytes, size_t length)
{
    if (length > sizeof(w->buffer) - w->n)
    {
        PUT(flush(w));
        if (length > sizeof(w->buffer))
        {
            return litryn_vector_append(w->out, bytes, length);
        }
    }
    if (length)
    {
        memcpy(w->buffer + w->n, bytes, length);
        w->n += length;
    }
    return LITRYN_OK;
}

/* Numbers as base-128 digits, low first, the last without its high bit: self-delimiting, so equal
 * signatures are equal numbers and bytes, and most numbers of a signature take one byte. */
static litryn_result put_u64s(signer *w, const litryn_u64 *values, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (sizeof(w->buffer) - w->n < 10)
        {
            PUT(flush(w));
        }
        litryn_u64 value = values[i];
        do
        {
            w->buffer[w->n++] = (unsigned char)((value & 0x7fu) | (value > 0x7fu ? 0x80u : 0u));
            value >>= 7;
        } while (value);
    }
    return LITRYN_OK;
}

static litryn_result put_u64(signer *w, litryn_u64 value)
{
    return put_u64s(w, &value, 1);
}

/* A typography context's key by value (the typography pool is rebuilt by every realization). */
static litryn_result put_context(const builder *b, signer *out,
                                 const litryn_typography_context *context)
{
    const litryn_typography_values *v = &context->values;
    const char *family;
    const char *language;
    PUT(litryn_typography_get_text(b->input.typography, v->font_family, &family));
    PUT(litryn_typography_get_text(b->input.typography, v->language, &language));
    PUT(put_u64(out, v->font_family.length));
    PUT(put(out, family, v->font_family.length));
    PUT(put_u64(out, v->language.length));
    PUT(put(out, language, v->language.length));
    const litryn_quantity_rational size[] = {v->font_size.absolute, v->font_size.em};
    for (size_t k = 0; k < 2; ++k)
    {
        PUT(put_u64(out, size[k].numerator));
        PUT(put_u64(out, size[k].denominator));
        PUT(put_u64(out, size[k].negative));
    }
    PUT(put_u64(out, (litryn_u64)v->weight));
    PUT(put_u64(out, (litryn_u64)v->style));
    PUT(put_u64(out, v->features_on));
    PUT(put_u64(out, v->features_off));
    /* Nor is tracking, but every width reads it. */
    PUT(put_u64(out, v->tracking.numerator));
    PUT(put_u64(out, v->tracking.denominator));
    PUT(put_u64(out, v->tracking.negative));
    /* A prose script's position sets its glyphs or its size and shift. */
    PUT(put_u64(out, v->position));
    /* Not a shaping input, but line breaking reads it: a paragraph kept here keeps its breaks. */
    PUT(put_u64(out, context->nobreak));
    /* Nor its paragraph's tab stops, which its tabs carry (tab_stops_of), leaders included. */
    const litryn_typography_context *scope =
        litryn_typography_context_at(b->input.typography, context->paragraph_scope);
    litryn_tab_stops stops = {0};
    if (scope)
    {
        litryn_publishing_tab_stops(&scope->paragraph_defaults, &stops);
    }
    litryn_u64 words[LITRYN_TAB_STOP_WORDS];
    const unsigned count = litryn_tab_stops_words(&stops, words);
    PUT(put_u64(out, scope != NULL));
    PUT(put_u64s(out, words, count));
    /* Maths' face family (`math-font`), signed only where set so other contexts sign as before. */
    if (v->math_font.length)
    {
        const char *math = NULL;
        PUT(litryn_typography_get_text(b->input.typography, v->math_font, &math));
        PUT(put_u64(out, UINT64_C(0x6d617468)));
        PUT(put_u64(out, v->math_font.length));
        PUT(put(out, math, v->math_font.length));
    }
    return LITRYN_OK;
}

/* What the line search keys a paragraph's plan by beyond its records and contexts. */
static litryn_result sign_plan(signer *out, const litryn_text_paragraph *input)
{
    PUT(put_u64(out, (litryn_u64)input->kind));
    const litryn_composition_spec *c = &input->paragraph_composition;
    PUT(put_u64(out, c->present));
    if (c->present)
    {
        const litryn_u64 fields[] = {c->objective,
                                     c->optimized,
                                     c->justify,
                                     (litryn_u64)c->placement,
                                     c->hyphenation,
                                     c->protrusion,
                                     LITRYN_RANGE_STRETCH(c->word_spacing),
                                     LITRYN_RANGE_SHRINK(c->word_spacing),
                                     LITRYN_RANGE_STRETCH(c->glyph_scaling),
                                     LITRYN_RANGE_SHRINK(c->glyph_scaling),
                                     LITRYN_RANGE_STRETCH(c->letter_spacing),
                                     LITRYN_RANGE_SHRINK(c->letter_spacing),
                                     c->scoring[0],
                                     c->scoring[1]};
        PUT(put_u64s(out, fields, sizeof(fields) / sizeof(fields[0])));
        /* Desired values other than the defaults; a key without them is as it always was. */
        if (litryn_composition_desired(c))
        {
            const litryn_u64 desired[] = {
                (litryn_u64)(litryn_i64)c->word_spacing[LITRYN_RANGE_DESIRED],
                (litryn_u64)(litryn_i64)c->glyph_scaling[LITRYN_RANGE_DESIRED],
                (litryn_u64)(litryn_i64)c->letter_spacing[LITRYN_RANGE_DESIRED]};
            PUT(put_u64s(out, desired, sizeof(desired) / sizeof(desired[0])));
        }
    }
    return LITRYN_OK;
}

/* Its drop cap (LANGUAGE_12 §4): its lines, letters and style, and its strut, which with its
 * fonts set the cap's size. */
static litryn_result sign_cap(const builder *b, const litryn_text_paragraph *input, signer *out)
{
    const litryn_publishing_paragraph *p = &input->paragraph_defaults;
    const bool capped = (p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && p->drop_cap;
    PUT(put_u64(out, capped));
    if (!capped)
    {
        return LITRYN_OK;
    }
    const litryn_u64 fields[] = {
        p->drop_cap,
        p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS) ? p->drop_cap_letters : 1};
    PUT(put_u64s(out, fields, 2));
    const litryn_typography_context *style =
        p->drop_cap_context
            ? litryn_typography_context_at(b->input.typography, p->drop_cap_context - 1)
            : NULL;
    PUT(put_u64(out, style != NULL));
    if (style)
    {
        PUT(put_context(b, out, style));
    }
    litryn_typesetting_strut strut = {0};
    if (b->request->strut)
    {
        PUT(b->request->strut(b->request->strut_user, (size_t)(input - b->input.paragraphs),
                              &strut));
    }
    const litryn_u64 words[] = {strut.above.absolute.numerator,   strut.above.absolute.denominator,
                                strut.above.em.numerator,         strut.below.absolute.numerator,
                                strut.below.absolute.denominator, strut.below.em.numerator};
    return put_u64s(out, words, sizeof(words) / sizeof(words[0]));
}

/* A paragraph's shaping inputs, exactly, in two parts. Shaping reads nothing else of the story (a
 * shaper's context ends at the paragraph; fonts are the caller's immutable resources), so equal
 * signatures give records equal but for position. The signature also holds what the line search
 * keys a paragraph's plan by beyond its shaping (litryn_paragraph_input_key: the paragraph's kind
 * and composition, each item's suppression, each mapping's place, role, typography and
 * decoration), so a paragraph kept here has the same plan inputs too: the search takes its plan
 * without keying it again. A field the plan key gains belongs here as well.
 *
 * First what its chunk gives: its bytes, and each of its items and mappings relative to it, a
 * mapping's supplier by the chunk's ordinal. A chunk's records never change, so this part is the
 * same whenever the chunk is (sign_all copies it then). */
static litryn_result sign_records(const builder *b, const litryn_text_paragraph *input,
                                  const litryn_text_chunk_place *place, signer *out)
{
    const litryn_text_chunk *c = place->chunk;
    const size_t shift = input->logical_start - place->logical;
    const litryn_text_item_record *records = c->items + (input->first_item - place->item);
    PUT(put_u64(out, input->logical_length));
    PUT(put(out, b->input.utf8 + input->logical_start, input->logical_length));
    PUT(put_u64(out, input->item_count));
    for (size_t i = 0; i < input->item_count; ++i)
    {
        const litryn_text_item_record *item = &records[i];
        const litryn_u64 head[] = {(litryn_u64)item->kind, item->logical_start - shift,
                                   item->logical_length, (litryn_u64)item->suppression,
                                   item->mapping_count};
        PUT(put_u64s(out, head, sizeof(head) / sizeof(head[0])));
        for (size_t j = 0; j < item->mapping_count; ++j)
        {
            const litryn_text_mapping_record *m = &c->mappings[item->first_mapping + j];
            const litryn_u64 fields[] = {m->logical_start - shift, m->logical_length,
                                         (litryn_u64)m->role, m->supplier};
            PUT(put_u64s(out, fields, sizeof(fields) / sizeof(fields[0])));
        }
    }
    return LITRYN_OK;
}

/* Its inline objects (LANGUAGE_12 §5), whose items are one U+FFFC each (inline maths with breaks,
 * one per piece and space, all fixed by its notation, signed here): each one's place, box and
 * picture. */
static litryn_result sign_objects(const builder *b, const litryn_text_paragraph *input, signer *out)
{
    const litryn_text_object *o =
        b->input.objects + litryn_text_object_from(&b->input, input->logical_start);
    const litryn_text_object *end = b->input.objects + b->input.object_count;
    for (; o < end && o->logical_start < input->logical_start + input->logical_length; ++o)
    {
        const litryn_quantity_rational r[] = {o->width.absolute, o->width.em, o->height.absolute,
                                              o->height.em};
        PUT(put_u64(out, 1 + o->logical_start - input->logical_start));
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_u64 words[] = {r[k].numerator, r[k].denominator, r[k].negative};
            PUT(put_u64s(out, words, 3));
        }
        PUT(put(out, o->resource, sizeof(o->resource)));
        const litryn_u64 picture[] = {o->artwork, o->fit, o->align, o->clip};
        PUT(put_u64s(out, picture, 4));
        if (o->math)
        {
            /* Maths: its style, exact notation and the family of the face it is laid out in. */
            const litryn_u64 maths[] = {1u + o->display, o->math_length, o->math_family_length};
            PUT(put_u64s(out, maths, 3));
            if (o->math_length + o->math_family_length)
            {
                PUT(put(out, b->input.math_bytes + o->math_start,
                        o->math_length + o->math_family_length));
            }
        }
    }
    return put_u64(out, 0);
}

/* Its first line's style (LANGUAGE_12 §4): each of its suppliers' contexts' twin by value, what
 * the caller says chooses its break, and last its form byte, zero (paragraph_mark.form). */
static litryn_result sign_first_line(const builder *b, const litryn_text_paragraph *input,
                                     const litryn_text_chunk_place *place, signer *out)
{
    const size_t i = (size_t)(input - b->input.paragraphs);
    const bool lined = b->request->first_line && first_lined(b, i);
    PUT(put_u64(out, lined));
    if (!lined)
    {
        return LITRYN_OK;
    }
    const litryn_text_supplier *suppliers = b->input.suppliers + place->supplier;
    for (size_t k = 0; k < place->chunk->supplier_count; ++k)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(b->input.typography, suppliers[k].context);
        const litryn_typography_context *twin =
            context && context->first_line
                ? litryn_typography_context_at(b->input.typography, context->first_line - 1)
                : NULL;
        PUT(put_u64(out, twin != NULL));
        if (twin)
        {
            PUT(put_context(b, out, twin));
        }
    }
    litryn_u64 words[LITRYN_TYPESETTING_FIRST_LINE_WORDS];
    size_t count, styled;
    PUT(first_line_request(b, i, words, &count, &styled));
    PUT(put_u64(out, count));
    PUT(put_u64s(out, words, count));
    return put_u64(out, 0);
}

/* Then what this evaluation adds: where the paragraph lies in its chunk, which suppliers share a
 * context, each context by value with its decoration (a mapping's typography is its supplier's,
 * an item's its first mapping's), and the plan inputs. */
static litryn_result sign_suppliers(const builder *b, const litryn_text_paragraph *input,
                                    const litryn_text_chunk_place *place, signer *out)
{
    const litryn_text_chunk *c = place->chunk;
    const litryn_text_supplier *suppliers = b->input.suppliers + place->supplier;
    const litryn_u64 where[] = {input->logical_start - place->logical,
                                input->first_item - place->item, c->supplier_count};
    PUT(put_u64s(out, where, sizeof(where) / sizeof(where[0])));
    for (size_t k = 0; k < c->supplier_count; ++k)
    {
        size_t first = 0;
        while (suppliers[first].context != suppliers[k].context)
        {
            ++first;
        }
        PUT(put_u64(out, first));
        if (first != k)
        {
            continue;
        }
        const litryn_typography_context *context =
            litryn_typography_context_at(b->input.typography, suppliers[k].context);
        PUT(put_u64(out, context != NULL));
        if (context)
        {
            PUT(put_u64(out, context->values.decoration));
            PUT(put_context(b, out, context));
        }
    }
    PUT(sign_plan(out, input));
    PUT(sign_cap(b, input, out));
    PUT(sign_objects(b, input, out));
    return sign_first_line(b, input, place, out);
}

/* The chunk part of paragraph `at` of `previous`, when that paragraph held `chunk`. */
static bool held_records(const litryn_typesetting_result *previous, size_t at,
                         const litryn_text_chunk *chunk, const unsigned char **bytes,
                         size_t *length)
{
    if (!previous || at >= previous->held.length ||
        ((const litryn_text_chunk *const *)previous->held.data)[at] != chunk)
    {
        return false;
    }
    const paragraph_mark *m = previous->marks.data;
    const size_t start = at ? m[at - 1].end : 0;
    *bytes = (const unsigned char *)previous->signatures.data + start;
    *length = m[at].records_end - start;
    return true;
}

/* Every paragraph's signature. A keepable paragraph whose chunk the previous result's paragraph at
 * the same place from the front or the back held takes its chunk part from there, and the result
 * holds its keepable chunks for the next. */
static litryn_result sign_all(const builder *b, litryn_typesetting_result *r,
                              const litryn_typesetting_result *previous)
{
    const size_t now = b->input.paragraph_count;
    const size_t was = previous ? previous->marks.length : 0;
    PUT(litryn_vector_reserve_exact(&r->marks, now));
    PUT(litryn_vector_reserve_exact(&r->held, now));
    for (size_t i = 0; i < now; ++i)
    {
        /* Chunk i is paragraph i's. */
        const litryn_text_chunk_place *place = &b->input.chunks[i];
        const litryn_text_paragraph *input = &b->input.paragraphs[i];
        const litryn_text_chunk *keep = place->chunk->keepable ? place->chunk : NULL;
        const unsigned char *bytes = NULL;
        size_t length = 0;
        signer w = {.out = &r->signatures};
        if (keep &&
            (held_records(previous, i, keep, &bytes, &length) ||
             (now - i <= was && held_records(previous, was - (now - i), keep, &bytes, &length))))
        {
            PUT(litryn_vector_append(&r->signatures, bytes, length));
        }
        else
        {
            PUT(sign_records(b, input, place, &w));
            PUT(flush(&w));
        }
        const size_t records_end = r->signatures.length;
        PUT(sign_suppliers(b, input, place, &w));
        PUT(flush(&w));
        const bool lined = b->request->first_line && first_lined(b, i);
        const paragraph_mark mark = {.end = r->signatures.length,
                                     .records_end = records_end,
                                     .first_item = input->first_item,
                                     .form = lined ? r->signatures.length - 1 : SIZE_MAX};
        PUT(litryn_vector_append(&r->marks, &mark, 1));
        PUT(litryn_vector_append(&r->held, &keep, 1));
        litryn_text_chunk_hold(keep);
    }
    r->retained = true;
    return LITRYN_OK;
}

static bool same_signature(const litryn_typesetting_result *a, size_t i,
                           const litryn_typesetting_result *c, size_t j)
{
    const paragraph_mark *am = a->marks.data;
    const paragraph_mark *cm = c->marks.data;
    const size_t a_start = i ? am[i - 1].end : 0;
    const size_t c_start = j ? cm[j - 1].end : 0;
    return am[i].end - a_start == cm[j].end - c_start &&
           memcmp((const unsigned char *)a->signatures.data + a_start,
                  (const unsigned char *)c->signatures.data + c_start, am[i].end - a_start) == 0;
}

/* Record counts before paragraph `at` (runs, and so glyphs and clusters, are in paragraph
 * order). Index deltas between results, applied modulo the field width: every final value is
 * within the 32 bits checked. */
typedef struct counts
{
    size_t scalar, grapheme, run, glyph, cluster;
} counts;

static counts before(const litryn_typesetting_result *r, size_t at)
{
    counts c;
    if (at < r->paragraphs.length)
    {
        const litryn_typesetting_paragraph *p =
            &((const litryn_typesetting_paragraph *)r->paragraphs.data)[at];
        c = (counts){p->first_scalar, p->first_grapheme, p->first_run, 0, 0};
    }
    else
    {
        c = (counts){r->scalars.length, r->graphemes.length, r->runs.length, 0, 0};
    }
    if (c.run < r->runs.length)
    {
        const litryn_typesetting_run *run = &((const litryn_typesetting_run *)r->runs.data)[c.run];
        c.glyph = run->first_glyph;
        c.cluster = run->first_cluster;
    }
    else
    {
        c.glyph = r->glyphs.length;
        c.cluster = r->clusters.length;
    }
    return c;
}

typedef struct shift
{
    size_t byte, item;
    counts index;
} shift;

static litryn_u32 add32(litryn_u32 value, size_t delta)
{
    return (litryn_u32)(value + delta); /* Modulo: the result is within 32 bits. */
}

/* A paragraph's records, already at their place, renumbered: paragraph `at`, its bytes and items
 * by `d.byte` and `d.item`, its indexes by `d.index`. */
static void rebase(litryn_typesetting_result *r, size_t at, const shift *d)
{
    litryn_typesetting_paragraph *p = &((litryn_typesetting_paragraph *)r->paragraphs.data)[at];
    p->input_paragraph = at;
    p->logical_start += d->byte;
    p->first_scalar += d->index.scalar;
    p->first_grapheme += d->index.grapheme;
    p->first_run += d->index.run;
    litryn_typesetting_scalar *scalars = r->scalars.data;
    for (size_t i = p->first_scalar; i < p->first_scalar + p->scalar_count; ++i)
    {
        scalars[i].logical_start = add32(scalars[i].logical_start, d->byte);
        scalars[i].item = add32(scalars[i].item, d->item);
        scalars[i].grapheme = add32(scalars[i].grapheme, d->index.grapheme);
    }
    litryn_typesetting_grapheme *graphemes = r->graphemes.data;
    for (size_t i = p->first_grapheme; i < p->first_grapheme + p->grapheme_count; ++i)
    {
        graphemes[i].logical_start = add32(graphemes[i].logical_start, d->byte);
        graphemes[i].first_scalar = add32(graphemes[i].first_scalar, d->index.scalar);
    }
    litryn_typesetting_run *runs = r->runs.data;
    litryn_typesetting_glyph *glyphs = r->glyphs.data;
    litryn_typesetting_cluster *clusters = r->clusters.data;
    for (size_t i = p->first_run; i < p->first_run + p->run_count; ++i)
    {
        litryn_typesetting_run *run = &runs[i];
        run->paragraph = at;
        run->logical_start += d->byte;
        run->context_start += d->byte;
        run->first_glyph += d->index.glyph;
        run->first_cluster += d->index.cluster;
        for (size_t k = run->first_cluster; k < run->first_cluster + run->cluster_count; ++k)
        {
            clusters[k].run = add32(clusters[k].run, d->index.run);
            clusters[k].logical_start = add32(clusters[k].logical_start, d->byte);
            clusters[k].first_glyph = add32(clusters[k].first_glyph, d->index.glyph);
        }
        for (size_t k = run->first_glyph; k < run->first_glyph + run->glyph_count; ++k)
        {
            glyphs[k].cluster = add32(glyphs[k].cluster, d->index.cluster);
        }
    }
}

/* A kept paragraph's run keys, read again from each run's first scalar's item (its record's item
 * plus `item`): the key's strings are ranges of the new typography pool. With `keys` NULL, only
 * whether every key can be read. */
static litryn_result rekey(builder *b, const litryn_typesetting_result *r, size_t at, size_t item,
                           litryn_typesetting_run *keys)
{
    const litryn_typesetting_paragraph *p =
        &((const litryn_typesetting_paragraph *)r->paragraphs.data)[at];
    const litryn_typesetting_scalar *scalars = r->scalars.data;
    const litryn_typesetting_run *runs = r->runs.data;
    size_t scalar = p->first_scalar;
    for (size_t i = p->first_run; i < p->first_run + p->run_count; ++i)
    {
        while (scalar < p->first_scalar + p->scalar_count &&
               scalars[scalar].logical_start != runs[i].logical_start)
        {
            ++scalar;
        }
        if (scalar == p->first_scalar + p->scalar_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_typesetting_key key;
        /* A run of its first line's text reads its contexts' twins (LANGUAGE_12 §4). */
        b->twin = p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE &&
                  runs[i].logical_start - p->logical_start < p->first_line;
        const litryn_result read = key_at(b, scalars[scalar].item + item, &key);
        b->twin = false;
        PUT(read);
        if (runs[i].drop_cap)
        {
            /* A drop cap's: its paragraph's cap style over its letters' (LANGUAGE_12 §4), at the
             * size it was set at (its signature holds every input of that). */
            const litryn_typography_context *own = litryn_typography_context_at(
                b->input.typography,
                litryn_text_item_at(&b->input, &b->key_item_at, scalars[scalar].item + item)
                    .context);
            const litryn_typography_context *scope =
                own ? litryn_typography_context_at(b->input.typography, own->paragraph_scope)
                    : NULL;
            const size_t style = scope ? scope->paragraph_defaults.drop_cap_context : 0;
            const litryn_typography_context *cap =
                style ? litryn_typography_context_at(b->input.typography, style - 1) : NULL;
            if (!scope || (style && !cap))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (cap)
            {
                key = (litryn_typesetting_key){.family = cap->values.font_family,
                                               .language = cap->values.language,
                                               .weight = cap->values.weight,
                                               .style = cap->values.style,
                                               .features_on = cap->values.features_on,
                                               .features_off = cap->values.features_off};
            }
            key.size = runs[i].key.size;
        }
        if (key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
        {
            /* A prose script's decision, which its paragraph's signature holds every input of. */
            const litryn_u64 glyphs = (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SUPS) |
                                      (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SUBS) |
                                      (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SINF);
            key.position = runs[i].key.position;
            key.features_on |= runs[i].key.features_on & glyphs;
            key.features_off &= ~(runs[i].key.features_on & glyphs);
            key.shift = runs[i].key.shift;
            key.size = runs[i].key.shift.numerator ? runs[i].key.size : key.size;
        }
        if (keys)
        {
            keys[i - p->first_run].key = key;
        }
    }
    return LITRYN_OK;
}

static litryn_result room(litryn_vector *v, size_t length)
{
    /* A little headroom, not doubling: the vectors hold the whole story. */
    return length <= v->capacity ? LITRYN_OK
                                 : litryn_vector_reserve_exact(v, length + length / 64 + 16);
}

/* into: [0, keep) stays, [from, length) moves to follow `middle`, copied in at `keep`. */
static void splice(litryn_vector *into, size_t keep, size_t from, const litryn_vector *middle)
{
    const size_t size = into->element_size;
    unsigned char *data = into->data;
    const size_t tail = into->length - from;
    if (tail != 0 && keep + middle->length != from)
    {
        memmove(data + (keep + middle->length) * size, data + from * size, tail * size);
    }
    if (middle->length != 0)
    {
        memcpy(data + keep * size, middle->data, middle->length * size);
    }
    into->length = keep + middle->length + tail;
}

/* `old`'s paragraphs [0, front) and its last `back` stay, renumbered for the new input; the
 * middle's records, shaped into `middle` from zero, go between them. Everything that can fail
 * (room, keys) is done before anything moves: an error leaves `old` as it was. */
static litryn_result join(builder *b, litryn_typesetting_result *old,
                          const litryn_typesetting_result *middle, size_t front, size_t back)
{
    const size_t was = old->paragraphs.length;
    const size_t now = b->input.paragraph_count;
    const counts head = before(old, front);
    const counts tail = before(old, was - back);
    const counts mid = {middle->scalars.length, middle->graphemes.length, middle->runs.length,
                        middle->glyphs.length, middle->clusters.length};
    const counts end = {old->scalars.length, old->graphemes.length, old->runs.length,
                        old->glyphs.length, old->clusters.length};
    const size_t lengths[] = {head.scalar + mid.scalar + (end.scalar - tail.scalar),
                              head.grapheme + mid.grapheme + (end.grapheme - tail.grapheme),
                              head.run + mid.run + (end.run - tail.run),
                              head.glyph + mid.glyph + (end.glyph - tail.glyph),
                              head.cluster + mid.cluster + (end.cluster - tail.cluster)};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        if (lengths[i] >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    /* Every kept run's key can be read again (rekey cannot fail after the move): each run's first
     * scalar's, which is all rekey reads. */
    const paragraph_mark *was_marks = old->marks.data;
    for (size_t at = 0; at < now; ++at)
    {
        if (at >= front && at < now - back)
        {
            continue;
        }
        const size_t from = at < front ? at : at - now + was;
        const size_t item = b->input.paragraphs[at].first_item - was_marks[from].first_item;
        PUT(rekey(b, old, from, item, NULL));
    }
    PUT(room(&old->paragraphs, now));
    PUT(room(&old->scalars, lengths[0]));
    PUT(room(&old->graphemes, lengths[1]));
    PUT(room(&old->runs, lengths[2]));
    PUT(room(&old->glyphs, lengths[3]));
    PUT(room(&old->clusters, lengths[4]));
    const paragraph_mark *marks = old->marks.data;
    splice(&old->paragraphs, front, was - back, &middle->paragraphs);
    splice(&old->scalars, head.scalar, tail.scalar, &middle->scalars);
    splice(&old->graphemes, head.grapheme, tail.grapheme, &middle->graphemes);
    splice(&old->runs, head.run, tail.run, &middle->runs);
    splice(&old->glyphs, head.glyph, tail.glyph, &middle->glyphs);
    splice(&old->clusters, head.cluster, tail.cluster, &middle->clusters);
    const litryn_typesetting_paragraph *records = old->paragraphs.data;
    for (size_t at = 0; at < now; ++at)
    {
        const bool kept = at < front || at >= now - back;
        const size_t from = at < front ? at : at - now + was; /* Its old paragraph, when kept. */
        shift d = {0};
        if (!kept)
        {
            d.index = head;
        }
        else
        {
            const litryn_text_paragraph *input = &b->input.paragraphs[at];
            d.byte = input->logical_start - records[at].logical_start;
            d.item = input->first_item - marks[from].first_item;
            if (at >= front)
            {
                d.index = (counts){
                    head.scalar + mid.scalar - tail.scalar,
                    head.grapheme + mid.grapheme - tail.grapheme, head.run + mid.run - tail.run,
                    head.glyph + mid.glyph - tail.glyph, head.cluster + mid.cluster - tail.cluster};
            }
        }
        if (d.byte || d.item || d.index.scalar || d.index.grapheme || d.index.run ||
            d.index.glyph || d.index.cluster || records[at].input_paragraph != at)
        {
            rebase(old, at, &d);
        }
        const litryn_typesetting_paragraph *moved =
            &((const litryn_typesetting_paragraph *)old->paragraphs.data)[at];
        if (kept && rekey(b, old, at, 0,
                          (litryn_typesetting_run *)old->runs.data + moved->first_run) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not reached: checked above. */
        }
    }
    old->itemization = b->request->itemization;
    return LITRYN_OK;
}

static litryn_result init_result(litryn_allocator allocator, const litryn_typesetting_request *q,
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
        .generation = q->first_generation > after ? q->first_generation : after};
    const size_t sizes[] = {sizeof(litryn_typesetting_paragraph),
                            sizeof(litryn_typesetting_scalar),
                            sizeof(litryn_typesetting_grapheme),
                            sizeof(litryn_typesetting_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_typesetting_cluster),
                            1,
                            sizeof(paragraph_mark),
                            sizeof(const litryn_text_chunk *)};
    const size_t aligns[] = {_Alignof(litryn_typesetting_paragraph),
                             _Alignof(litryn_typesetting_scalar),
                             _Alignof(litryn_typesetting_grapheme),
                             _Alignof(litryn_typesetting_run),
                             _Alignof(litryn_typesetting_glyph),
                             _Alignof(litryn_typesetting_cluster),
                             1,
                             _Alignof(paragraph_mark),
                             _Alignof(const litryn_text_chunk *)};
    litryn_vector *vectors[] = {&result->paragraphs, &result->scalars, &result->graphemes,
                                &result->runs,       &result->glyphs,  &result->clusters,
                                &result->signatures, &result->marks,   &result->held};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], aligns[i]);
    }
    if (status != LITRYN_OK)
    {
        litryn_typesetting_destroy(result);
        return status;
    }
    *out = result;
    return LITRYN_OK;
}

static bool same_allocator(litryn_allocator a, litryn_allocator c)
{
    return a.user == c.user && a.allocate == c.allocate && a.deallocate == c.deallocate;
}

litryn_result litryn_typesetting_shape(litryn_allocator allocator,
                                       const litryn_typesetting_request *request,
                                       litryn_typesetting_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out == NULL ||
        request->itemization == NULL || request->resolve_font == NULL || request->shape == NULL ||
        request->direction < LITRYN_TYPESETTING_AUTO || request->direction > LITRYN_TYPESETTING_RTL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_typesetting_result *const given = request->previous;
    /* Patched, or else destroyed, only when the call succeeds. */
    litryn_typesetting_result *previous = given;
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
         !same_allocator(previous->allocator, allocator)))
    {
        previous = NULL;
    }
    litryn_typesetting_result *result = NULL;
    if (status == LITRYN_OK)
    {
        status = init_result(allocator, request, &result);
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
        .math_object = SIZE_MAX};
    status = litryn_vector_init(&b.codepoints, allocator, sizeof(uint32_t), _Alignof(uint32_t));
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.output.wire, allocator, sizeof(litryn_typesetting_shaper_glyph),
                               _Alignof(litryn_typesetting_shaper_glyph));
    }
    if (status == LITRYN_OK && request->retain && previous)
    {
        /* About the last signatures' size, so signing does not grow them by copying. */
        const size_t last = previous->signatures.length;
        status = litryn_vector_reserve_exact(&result->signatures,
                                             last > SIZE_MAX - last / 64 ? last : last + last / 64);
    }
    if (status == LITRYN_OK && request->retain)
    {
        status = sign_all(&b, result, previous);
    }
    /* The longest equal runs of paragraphs at the front and the back, not overlapping. */
    size_t front = 0;
    size_t back = 0;
    if (status == LITRYN_OK && previous)
    {
        const size_t was = previous->paragraphs.length;
        const size_t now = input.paragraph_count;
        const size_t most = was < now ? was : now;
        while (front < most && same_signature(previous, front, result, front))
        {
            ++front;
        }
        while (back < most - front &&
               same_signature(previous, was - 1 - back, result, now - 1 - back))
        {
            ++back;
        }
        if (front + back == 0)
        {
            previous = NULL;
        }
    }
    if (status == LITRYN_OK && !previous)
    {
        /* At most one scalar, grapheme, code point and cluster per scalar of the text, and
         * about one glyph: room for them at once spares growth copying every record again
         * (about 260 MB per shaping at 440 pages). A capacity changes no result. */
        size_t scalar_count = 0;
        for (size_t i = 0; i < input.utf8_length; ++i)
        {
            scalar_count += (input.utf8[i] & 0xC0u) != 0x80u;
        }
        litryn_vector *per_scalar[] = {&result->scalars, &result->graphemes, &result->glyphs,
                                       &result->clusters, &b.codepoints};
        for (size_t i = 0; i < sizeof(per_scalar) / sizeof(per_scalar[0]) && status == LITRYN_OK;
             ++i)
        {
            status = litryn_vector_reserve_exact(per_scalar[i], scalar_count);
        }
    }
    if (status == LITRYN_OK)
    {
        status = shape_range(&b, front, input.paragraph_count - back);
    }
    litryn_vector_destroy(&b.codepoints);
    litryn_vector_destroy(&b.output.wire);
    litryn_math_layout_destroy(&b.math);
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED && previous)
    {
        /* The middle joins the kept paragraphs; the new signatures replace the old. */
        b.report.work.kept_paragraphs = front + back;
        b.report.front = front;
        b.report.back = back;
        b.report.was = previous->paragraphs.length;
        b.report.previous_generation = previous->generation;
        status = join(&b, previous, result, front, back);
        if (status == LITRYN_OK)
        {
            litryn_vector swap = previous->signatures;
            previous->signatures = result->signatures;
            result->signatures = swap;
            swap = previous->marks;
            previous->marks = result->marks;
            result->marks = swap;
            swap = previous->held;
            previous->held = result->held;
            result->held = swap;
            litryn_typesetting_destroy(result);
            result = previous;
            ++result->generation;
        }
    }
    if (status == LITRYN_OK && given != result)
    {
        litryn_typesetting_destroy(given); /* Consumed: unusable, or nothing kept from it. */
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED)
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
    return status;
}

bool litryn_typesetting_signature(const litryn_typesetting_result *result, size_t i,
                                  const unsigned char **bytes, size_t *length)
{
    if (!result || !result->retained || !bytes || !length || i >= result->marks.length)
    {
        return false;
    }
    const paragraph_mark *m = result->marks.data;
    const size_t start = i ? m[i - 1].end : 0;
    *bytes = (const unsigned char *)result->signatures.data + start;
    *length = m[i].end - start;
    return true;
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
    litryn_vector_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->scalars);
    litryn_vector_destroy(&result->graphemes);
    litryn_vector_destroy(&result->runs);
    litryn_vector_destroy(&result->glyphs);
    litryn_vector_destroy(&result->clusters);
    litryn_vector_destroy(&result->signatures);
    litryn_vector_destroy(&result->marks);
    const litryn_text_chunk *const *held = result->held.data;
    for (size_t i = 0; i < result->held.length; ++i)
    {
        litryn_text_chunk_drop(held[i]);
    }
    litryn_vector_destroy(&result->held);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_typesetting_result));
}

litryn_result litryn_typesetting_get(const litryn_typesetting_result *result,
                                     litryn_typesetting_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_view){.itemization = result->itemization,
                                     .paragraphs = result->paragraphs.data,
                                     .paragraph_count = result->paragraphs.length,
                                     .scalars = result->scalars.data,
                                     .scalar_count = result->scalars.length,
                                     .graphemes = result->graphemes.data,
                                     .grapheme_count = result->graphemes.length,
                                     .runs = result->runs.data,
                                     .run_count = result->runs.length,
                                     .glyphs = result->glyphs.data,
                                     .glyph_count = result->glyphs.length,
                                     .clusters = result->clusters.data,
                                     .cluster_count = result->clusters.length};
    return LITRYN_OK;
}

static bool key_same(const litryn_typesetting_key *a, const litryn_typesetting_key *c)
{
    const litryn_quantity_rational x[] = {a->size.absolute, a->size.em};
    const litryn_quantity_rational y[] = {c->size.absolute, c->size.em};
    for (size_t i = 0; i < 2; ++i)
    {
        if (x[i].numerator != y[i].numerator || x[i].denominator != y[i].denominator ||
            x[i].negative != y[i].negative)
        {
            return false;
        }
    }
    return a->family.offset == c->family.offset && a->family.length == c->family.length &&
           a->language.offset == c->language.offset && a->language.length == c->language.length &&
           a->weight == c->weight && a->style == c->style && a->features_on == c->features_on &&
           a->features_off == c->features_off && litryn_typesetting_same_tracking(a, c) &&
           litryn_typesetting_same_position(a, c);
}

bool litryn_typesetting_equal(const litryn_typesetting_result *a,
                              const litryn_typesetting_result *c)
{
    if (!a || !c || a->paragraphs.length != c->paragraphs.length ||
        a->scalars.length != c->scalars.length || a->graphemes.length != c->graphemes.length ||
        a->runs.length != c->runs.length || a->glyphs.length != c->glyphs.length ||
        a->clusters.length != c->clusters.length)
    {
        return false;
    }
    for (size_t i = 0; i < a->paragraphs.length; ++i)
    {
        const litryn_typesetting_paragraph *x =
            &((const litryn_typesetting_paragraph *)a->paragraphs.data)[i];
        const litryn_typesetting_paragraph *y =
            &((const litryn_typesetting_paragraph *)c->paragraphs.data)[i];
        if (x->input_paragraph != y->input_paragraph || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->policy != y->policy ||
            x->base_level != y->base_level || x->first_scalar != y->first_scalar ||
            x->scalar_count != y->scalar_count || x->first_grapheme != y->first_grapheme ||
            x->grapheme_count != y->grapheme_count || x->first_run != y->first_run ||
            x->run_count != y->run_count || x->first_line != y->first_line ||
            x->first_line_probe != y->first_line_probe)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->scalars.length; ++i)
    {
        const litryn_typesetting_scalar *x =
            &((const litryn_typesetting_scalar *)a->scalars.data)[i];
        const litryn_typesetting_scalar *y =
            &((const litryn_typesetting_scalar *)c->scalars.data)[i];
        if (x->value != y->value || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->item != y->item ||
            x->grapheme != y->grapheme || x->kind != y->kind || x->level != y->level ||
            !script_equal(x->script, y->script))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->graphemes.length; ++i)
    {
        const litryn_typesetting_grapheme *x =
            &((const litryn_typesetting_grapheme *)a->graphemes.data)[i];
        const litryn_typesetting_grapheme *y =
            &((const litryn_typesetting_grapheme *)c->graphemes.data)[i];
        if (x->logical_start != y->logical_start || x->logical_length != y->logical_length ||
            x->first_scalar != y->first_scalar || x->scalar_count != y->scalar_count ||
            x->hard_break != y->hard_break || (!x->hard_break && x->face.value != y->face.value))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->runs.length; ++i)
    {
        const litryn_typesetting_run *x = &((const litryn_typesetting_run *)a->runs.data)[i];
        const litryn_typesetting_run *y = &((const litryn_typesetting_run *)c->runs.data)[i];
        if (x->paragraph != y->paragraph || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->context_start != y->context_start ||
            x->context_length != y->context_length || !key_same(&x->key, &y->key) ||
            x->face.value != y->face.value || x->level != y->level ||
            x->direction != y->direction || !script_equal(x->script, y->script) ||
            x->units_per_em != y->units_per_em || x->capabilities != y->capabilities ||
            x->first_glyph != y->first_glyph || x->glyph_count != y->glyph_count ||
            x->first_cluster != y->first_cluster || x->cluster_count != y->cluster_count ||
            x->drop_cap != y->drop_cap || x->cap_text_face.value != y->cap_text_face.value ||
            x->cap_text_units_per_em != y->cap_text_units_per_em ||
            !key_same(&(litryn_typesetting_key){.size = x->cap_text_size},
                      &(litryn_typesetting_key){.size = y->cap_text_size}) ||
            x->object != y->object || x->math != y->math ||
            !key_same(&(litryn_typesetting_key){.size = x->object_width},
                      &(litryn_typesetting_key){.size = y->object_width}) ||
            !key_same(&(litryn_typesetting_key){.size = x->object_height},
                      &(litryn_typesetting_key){.size = y->object_height}) ||
            !key_same(&(litryn_typesetting_key){.size = x->object_depth},
                      &(litryn_typesetting_key){.size = y->object_depth}) ||
            !key_same(&(litryn_typesetting_key){.size = x->math_start},
                      &(litryn_typesetting_key){.size = y->math_start}) ||
            !key_same(&(litryn_typesetting_key){.size = x->math_end},
                      &(litryn_typesetting_key){.size = y->math_end}) ||
            x->math_gap != y->math_gap || x->math_penalty != y->math_penalty)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->glyphs.length; ++i)
    {
        const litryn_typesetting_glyph *x = &((const litryn_typesetting_glyph *)a->glyphs.data)[i];
        const litryn_typesetting_glyph *y = &((const litryn_typesetting_glyph *)c->glyphs.data)[i];
        if (x->glyph != y->glyph || x->x_advance != y->x_advance || x->y_advance != y->y_advance ||
            x->x_offset != y->x_offset || x->y_offset != y->y_offset || x->flags != y->flags ||
            x->cluster != y->cluster)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->clusters.length; ++i)
    {
        const litryn_typesetting_cluster *x =
            &((const litryn_typesetting_cluster *)a->clusters.data)[i];
        const litryn_typesetting_cluster *y =
            &((const litryn_typesetting_cluster *)c->clusters.data)[i];
        if (x->run != y->run || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length || x->first_glyph != y->first_glyph ||
            x->glyph_count != y->glyph_count || x->flags != y->flags)
        {
            return false;
        }
    }
    return true;
}
