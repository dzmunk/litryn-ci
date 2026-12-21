#include "typesetting.h"
#include "litryn/vector.h"
#include "typesetting_pairs.h"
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
    litryn_vector paragraphs, runs;
    size_t paragraph_count, run_count, first_styled, last_styled;
    bool has_caps;
    /* While shaping, the records shaped; once published, a chunk's (publish). */
    litryn_vector scalars, graphemes, glyphs, clusters;
    /* The pieces its records are read through, the chunks they read, each held once, the
     * pieces' index (litryn_typesetting_view.index) and the records' counts. */
    litryn_vector pieces, chunks, index[LITRYN_TYPESETTING_KINDS];
    size_t total[LITRYN_TYPESETTING_KINDS];
    /* With request->retain, each paragraph's exact shaping inputs (sign_range): its mark, and its
     * signature's bytes but for a keepable chunk's part, which the mark's chunk stands for. */
    litryn_vector signatures, marks;
    /* When patched, the runs of paragraphs it made again (litryn_typesetting_report). */
    litryn_vector changes;
    /* With request->retain, the identity of the typography store its signatures were made against,
     * held (litryn_typography_store_identity): a later shaping against a store with this identity,
     * that store, keeps a paragraph whose chunk, place and contexts are the same without signing it
     * again (same_identity). */
    const litryn_typography_identity *store;
    /* Of its signatures' bytes, those no mark has: a mark replaced leaves its bytes until compact.
     */
    size_t garbage;
    /* With request->retain, its request's environment, which `previous` must equal. */
    litryn_vector environment;
    /* With request->retain, the strings of the typography store its runs' keys name by offset
     * (litryn_typography_store_strings): a later shaping keeps its runs' keys as they are where
     * its own store holds these, and reads them again otherwise (join). */
    litryn_vector strings;
    /* The tab stop lists its tabs' runs name (litryn_typesetting_run.tab_stops). It only grows: a
     * kept run's handle stays good, and a middle shaped to join it names its lists. */
    litryn_tab_table tab_lists;
    litryn_typesetting_direction direction;
    litryn_u64 generation;
    litryn_u64 input_stamp;
    bool retained;
};

typedef struct paragraph_mark
{
    size_t start, end; /* Of its signature's bytes among its result's. */
    /* How many of them are its chunk part (sign_records): none when its chunk is keepable. */
    size_t records;
    /* How many after those are its identity part (sign_identity), which equal signatures need not
     * share; none unless `simple`. */
    size_t identity;
    /* Signed from its chunk, its place, its contexts and its plan inputs alone: with its chunk
     * held and no drop cap, inline object or first-line style, so that within one store its
     * identity part and plan inputs being the same make its signature the same (same_identity). */
    bool simple;
    litryn_u32 sample; /* Rejection key for pairing, not part of equality. */
    /* Its chunk, held while the mark is, so that a chunk compared by address (same_signature,
     * same_identity) is never another's; NULL where the mark may not hold it (holdable). When
     * keepable its chunk part is not among the bytes but read from the chunk again when asked
     * (records_of). Where the paragraph lies in it. */
    const litryn_text_chunk *chunk;
    bool keepable;
    size_t chunk_logical, chunk_item, logical_length, item_count;
    size_t first_item; /* Its first itemization item. */
    /* A first-line paragraph's form byte (sign_first_line), SIZE_MAX for none: zero as signed,
     * one once shaped as a probe, so that a later call never keeps the probe. */
    size_t form;
} paragraph_mark;

/* A paragraph signed while whether it is kept is not yet known (same_pair): where it now is,
 * SIZE_MAX for none, and its mark. */
typedef struct probe
{
    size_t at;
    paragraph_mark mark;
} probe;

typedef struct builder
{
    const litryn_typesetting_request *request;
    litryn_text_itemization_view input;
    size_t item_at, mapping_at; /* Chunk cursors (litryn_text_item_at). */
    size_t key_item_at;         /* key_at's own: it runs between the other walks. */
    litryn_typesetting_result *result;
    /* Where its tabs' lists go: the result's, or the one its paragraphs join (join). */
    litryn_tab_table *tab_lists;
    litryn_typesetting_report report;
    litryn_vector codepoints;
    litryn_shape_output output;
    bool same_strings;
    bool has_cap, regional;
    const litryn_typesetting_view *prior;
    litryn_shape_context context;
    /* The paragraph's drop cap being shaped: the face and size its letters' own text has. */
    litryn_typesetting_face cap_text_face;
    litryn_quantity_length cap_text_size;
    /* The paragraph being shaped: where its first line's styled text ends (SIZE_MAX: none), and
     * whether key_at reads its items' first-line twins (LANGUAGE §4). */
    size_t first_line_end;
    bool twin;
    /* A first-line probe's: whether every letter of its styled text resolves the face its plain
     * text resolves (litryn_typesetting_paragraph.first_line_face_kept). */
    bool face_kept;
    /* The last prose script decided (script_glyphs): its owner, text and face, and the feature its
     * glyphs take, FEATURE_COUNT when synthesized. */
    litryn_authored_handle script_owner;
    size_t script_start, script_end;
    litryn_typesetting_face script_face;
    unsigned script_feature;

    /* The last small-capital decisions (small_capital): face, query, scalar and its answer, a
     * cache of a pure function of the three, so it never changes what is decided. */
    struct
    {
        litryn_u64 face;
        litryn_u32 scalar;
        unsigned query, feature;
    } small[16];

    /* The inline maths object being shaped, laid out once for all its pieces' runs. */
    litryn_math_layout math;
    size_t math_object; /* Its logical start; SIZE_MAX for none. */

    /* A run's text and the margin notes it joins, as its shaper reads them (finish_joined). */
    litryn_shape_joined joined;
    /* What sign_range signed of each values record it met (put_context), by its address. */
    struct context_memo *memo;
    /* Paragraph i's mark is the result's (i - signed_from)th while it is shaped. */
    size_t signed_from;
    /* Whether `previous` was signed against a store sharing this one's records, which then holds
     * its strings at their offsets (litryn_typography_identity_shares). */
    bool shares;
    /* The store's contexts, which sign_identity reads by index. */
    const litryn_typography_context *contexts;
    size_t context_count;
    /* While same_pair signs: a paragraph kept against a store sharing its records is one the last
     * realization had, chunk and all, so its mark may hold even a chunk that is not keepable
     * (holdable). */
    bool kept;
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

static litryn_result nested_script(builder *b, size_t at, litryn_typesetting_key *key);

static litryn_result key_at(builder *b, size_t item, litryn_typesetting_key *out)
{
    size_t at = litryn_text_item_at(&b->input, &b->key_item_at, item).context;
    const litryn_typography_context *context =
        litryn_typography_context_at(b->input.typography, at);
    if (context && b->twin && context->first_line)
    {
        at = context->first_line - 1;
        context = litryn_typography_context_at(b->input.typography, at);
    }
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_key){.family = context->values->font_family,
                                    .language = context->values->language,
                                    .size = context->values->font_size,
                                    .weight = context->values->weight,
                                    .width = context->values->width,
                                    .style = context->values->style,
                                    .features_on = context->values->features_on,
                                    .features_off = context->values->features_off,
                                    .features = context->values->features,
                                    .tracking = context->values->tracking,
                                    .position = context->values->position,
                                    .baseline_shift = context->values->baseline_shift,
                                    .horizontal_scale = context->values->horizontal_scale,
                                    .vertical_scale = context->values->vertical_scale,
                                    .slant = context->values->slant,
                                    .slant_tangent = context->values->slant_tangent};
    /* A nested script's size and shift are known before shaping, which is in design units: the
     * only LITRYN_ERROR_LIMIT here is one leaving the exact range (script_size). */
    return context->script_depth > 1 ? nested_script(b, at, out) : LITRYN_OK;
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
    if (a.weight != c.weight || a.width != c.width || a.style != c.style ||
        a.family.length != c.family.length || a.language.length != c.language.length ||
        a.features_on != c.features_on || a.features_off != c.features_off ||
        a.features.length != c.features.length || !litryn_typesetting_same_tracking(&a, &c) ||
        !litryn_typesetting_same_position(&a, &c) || !litryn_typesetting_same_transform(&a, &c))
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
    if (*out && a.features.length)
    {
        const char *x;
        const char *y;
        TRY(litryn_typography_get_text(b->input.typography, a.features, &x));
        TRY(litryn_typography_get_text(b->input.typography, c.features, &y));
        *out = memcmp(x, y, a.features.length) == 0;
    }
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
                                                  .kind = current.kind};
        TRY(litryn_vector_push(&r->scalars, &scalar, sizeof(scalar)));
        const uint32_t bidi = scalar.kind == LITRYN_TEXT_ITEM_HARD_BREAK ? UINT32_C(0x2028) : value;
        TRY(litryn_vector_push(&b->codepoints, &bidi, sizeof(bidi)));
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
    paragraph->base_level = paragraph->policy == LITRYN_TYPESETTING_RTL ? 1 : 0;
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
    const SBLevel requested =
        paragraph->policy == LITRYN_TYPESETTING_AUTO ? SBLevelDefaultLTR : paragraph->base_level;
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
    bool tab;          /* A tab, always a run of its own (LANGUAGE §4). */
    bool object;       /* An inline object, always a run of its own (LANGUAGE §5). */
    unsigned char cap; /* A drop cap's letters, never with others: the lines it drops. */
    bool small;        /* Synthesized small capitals (small_capital), never with others. */
    size_t notes;      /* The margin notes its text joins (note_joins), shaped with it. */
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
 * from 1 at the innermost. One level is synthesized_script's. The `skip` innermost levels are
 * not read: the level outside them is the innermost. LITRYN_ERROR_LIMIT when a value needed
 * leaves the exact range; `*levels` counts the levels read. */
static litryn_result script_levels(const litryn_typography_result *typography, size_t at,
                                   size_t skip, litryn_typesetting_key *key, size_t *levels)
{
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
    *levels = 0;
    bool outer = false; /* A level outside the innermost: (12/7)^k, k > 1. */
    litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = key->size};
    for (const litryn_typography_context *c = litryn_typography_context_at(typography, at);
         c && c->script_depth;)
    {
        const litryn_typography_context *parent =
            c->parent < at ? litryn_typography_context_at(typography, c->parent) : NULL;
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
            ++*levels;
            TRY_PLAIN(
                exact(c->values->position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT ? up : down,
                      multiplier, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &step));
            TRY_PLAIN(exact(shift, step, LITRYN_AUTHORED_OPERATOR_ADD, &shift));
            TRY_PLAIN(exact(size, scale, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
        }
        if (!parent)
        {
            break;
        }
        at = c->parent;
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

litryn_result litryn_typesetting_script_key(const litryn_typography_result *typography, size_t at,
                                            litryn_typesetting_key *key, bool *capped)
{
    *capped = false;
    for (size_t skip = 0;; ++skip)
    {
        litryn_typesetting_key read = *key;
        size_t levels = 0;
        const litryn_result r = script_levels(typography, at, skip, &read, &levels);
        if (r != LITRYN_ERROR_LIMIT || levels <= 1)
        {
            /* One level stands for itself, exact or not: none is outside it to hold its size. */
            *capped = skip != 0 && r == LITRYN_OK;
            *key = r == LITRYN_OK ? read : *key;
            return r;
        }
    }
}

static litryn_result nested_script(builder *b, size_t at, litryn_typesetting_key *key)
{
    bool capped = false;
    return litryn_typesetting_script_key(b->input.typography, at, key, &capped);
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
 * height of a line of its text: its strut, or its text's font where that reaches further. A face
 * without a cap height is taken as 0.7 em. */
static litryn_result cap_size(builder *b, unsigned lines, litryn_typesetting_face face,
                              litryn_quantity_length *out)
{
    litryn_typesetting_strut strut = {0};
    TRY(b->request->strut(b->request->strut_user, b->report.paragraph, &strut));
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

/* A tab's stops: its paragraph's `tab-size` and `tab-stops`, leaders included, its list one of
 * the result's. */
static litryn_result tab_stops_of(builder *b, size_t context, litryn_tab_held *out)
{
    const litryn_typography_context *own =
        litryn_typography_context_at(b->input.typography, context);
    const litryn_typography_context *scope =
        own ? litryn_typography_context_at(b->input.typography, own->paragraph_scope) : NULL;
    if (!scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_publishing_tab_stops(scope->paragraph_defaults);
    litryn_tab_stops stops;
    if (!litryn_tab_table_stops(litryn_typography_tab_lists(b->input.typography), *out, &stops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_tab_table_intern(b->tab_lists, &stops, &out->list);
}

/* The owner of the prose script holding `context` (its outermost context with a position), or a
 * null handle. A first line's twin shares its script's owner. */
static litryn_authored_handle script_owner(const builder *b, size_t context)
{
    litryn_authored_handle owner = litryn_authored_handle_null();
    for (size_t at = context;;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(b->input.typography, at);
        if (!c || c->values->position == LITRYN_TYPOGRAPHY_POSITION_NORMAL)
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

/* Whether `context` lies in a script in a script. */
static bool deeper(const builder *b, size_t context)
{
    const litryn_typography_context *c = litryn_typography_context_at(b->input.typography, context);
    return c && c->script_depth > 1;
}

/* A prose script's glyphs (LANGUAGE §12), decided once for its whole text and the run's face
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
    size_t start = q->logical_start;
    size_t end = q->logical_start + q->logical_length;
    /* A script holding another is synthesized, as the one inside it is (nested_script). */
    bool nested = false;
    for (size_t i = first; i-- > 0;)
    {
        const litryn_text_item item = litryn_text_item_at(&b->input, &cursor, i);
        if (item.logical_start < q->context_start ||
            !litryn_authored_handle_equal(script_owner(b, item.context), owner))
        {
            break;
        }
        start = item.logical_start;
        nested = nested || deeper(b, item.context);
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
        nested = nested || deeper(b, item.context);
    }
    if (litryn_authored_handle_equal(b->script_owner, owner) && b->script_start == start &&
        b->script_end == end && b->script_face.value == q->face.value)
    {
        *out = b->script_feature;
        return LITRYN_OK;
    }
    /* A script holding inline maths is synthesized whole: the face's superior and inferior
     * glyphs set no maths, which takes the script's size and baseline as its text does. */
    bool synthesize = nested;
    for (size_t i = litryn_text_object_from(&b->input, start);
         !synthesize && i < b->input.object_count && b->input.objects[i].logical_start < end; ++i)
    {
        synthesize = b->input.objects[i].math;
    }
    unsigned feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    if (!synthesize)
    {
        TRY(b->request->script_glyphs(b->request->script_glyphs_user, q->face, q->key.position,
                                      b->input.utf8 + start, end - start, &feature));
    }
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

/* An inline maths object's run (LANGUAGE §12): its notation laid out in its run's maths face
 * (math_layout.h), once per object, and the run's piece of it (or the space between two pieces):
 * its glyphs after its space's in its one cluster, each advancing nothing, its place from its
 * piece's start as its offsets and its level and size in its flags; each rule as two glyph records
 * of glyph 0 (LITRYN_TYPESETTING_GLYPH_MATH_RULE), its corner then its extent. The run's extent,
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
            return refuse(b,
                          laid.problem == LITRYN_MATH_LAYOUT_EXTENT
                              ? LITRYN_TYPESETTING_MATH_EXTENT
                              : LITRYN_TYPESETTING_MATH_REFUSED,
                          box->logical_start, litryn_text_object_length(box));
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
    s = math_length(run->key.size, start, run->units_per_em, &run->math_start);
    s = s == LITRYN_OK ? math_length(run->key.size, end, run->units_per_em, &run->math_end) : s;
    s = s == LITRYN_OK
            ? math_length(run->key.size, end - start, run->units_per_em, &run->object_width)
            : s;
    run->object_height = run->object_depth = (litryn_quantity_length){0};
    if (!gap)
    {
        s = s == LITRYN_OK
                ? math_length(run->key.size, piece->height, run->units_per_em, &run->object_height)
                : s;
        s = s == LITRYN_OK
                ? math_length(run->key.size, piece->depth, run->units_per_em, &run->object_depth)
                : s;
    }
    if (s == LITRYN_ERROR_LIMIT && run->key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL)
    {
        /* Maths in a script so deep that its lengths leave the exact range (LANGUAGE §12). */
        return refuse(b, LITRYN_TYPESETTING_SCRIPT_SIZE, box->logical_start,
                      litryn_text_object_length(box));
    }
    TRY(s);
    return LITRYN_OK;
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

/* The run `pending` names, shaped into b->output.wire; refused where it stands when its shaper
 * fails it. */
static litryn_result shape_pending(builder *b, pending_run *pending, bool *synthesized_out)
{
    /* A prose script takes its face's glyphs, shaped with their feature, or is synthesized from
     * its shaped text. A tab, an object or a drop cap in one is set as text around it is; inline
     * maths in one is set at the script's size on its baseline (the script synthesized). */
    bool synthesized = false;
    const litryn_text_object *held =
        pending->object ? litryn_text_object_holding(&b->input, pending->request.logical_start)
                        : NULL;
    if (pending->request.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
        (pending->tab || (pending->object && !(held && held->math)) || pending->cap))
    {
        pending->request.key.position = LITRYN_TYPOGRAPHY_POSITION_NORMAL;
        if (pending->request.key.shift.numerator)
        {
            /* In a nested script: its text's own size, unshifted (nested_script). */
            const litryn_typography_context *c =
                litryn_typography_context_at(b->input.typography, pending->context);
            if (c && pending->first_line && c->first_line)
            {
                c = litryn_typography_context_at(b->input.typography, c->first_line - 1);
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
    *synthesized_out = synthesized;
    return LITRYN_OK;
}

/* The run `pending` names, published from its shaped glyphs (`count` of `wire`, cluster starts
 * from its start). */
static litryn_result publish_pending(builder *b, const pending_run *pending, bool synthesized,
                                     const litryn_typesetting_shaper_glyph *wire, size_t count)
{
    const litryn_typesetting_shape_request *q = &pending->request;
    litryn_typesetting_run run = {.paragraph = b->result->paragraphs.length,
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
    TRY(litryn_shape_publish(wire, count, b->result->runs.length, &run, &b->result->glyphs,
                             &b->result->clusters));
    {
        litryn_typesetting_cluster *clusters = b->result->clusters.data;
        for (size_t i = run.first_cluster; i < run.first_cluster + run.cluster_count; ++i)
        {
            if (clusters[i].logical_length == 1 && b->input.utf8[clusters[i].logical_start] == '.')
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
        /* A margin note shaped with the text either side (finish_joined) keeps what its shaper
         * says of a splice at its start, as text does: a pair across it is unsafe to cut there.
         * Shaped alone, its space says nothing. */
        const litryn_u32 unsafe =
            LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
        cluster->flags = LITRYN_TYPESETTING_CLUSTER_OBJECT | (cluster->flags & unsafe);
        litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
        for (size_t i = run.first_glyph; i < run.first_glyph + run.glyph_count; ++i)
        {
            glyphs[i].x_advance = glyphs[i].y_advance = glyphs[i].x_offset = glyphs[i].y_offset = 0;
            glyphs[i].flags &= unsafe;
        }
        run.object = true;
        /* A margin note's cell and box in its line are empty: it moves no text (LANGUAGE §5). */
        run.object_margin = box->margin != 0;
        run.object_width = run.object_margin ? (litryn_quantity_length){0} : box->width;
        run.object_height = run.object_margin ? (litryn_quantity_length){0} : box->height;
        if (box->math)
        {
            TRY(math_run(b, box, &run));
        }
    }
    b->report.work.glyphs += run.glyph_count;
    b->report.work.clusters += run.cluster_count;
    b->has_cap |= run.drop_cap != 0;
    b->regional |= (run.face.value & LITRYN_TYPESETTING_FACE_REGION_DEFAULT) != 0;
    TRY(litryn_vector_append(&b->result->runs, &run, 1));
    ++b->report.work.shape_runs;
    return LITRYN_OK;
}

static litryn_result finish_run(builder *b, pending_run *pending);

/* A run joining margin notes (pending->notes), shaped as one buffer, each note as U+2060, and
 * published as a run per piece: its text before each note, the note (an object's run, as
 * shaping it alone gives), the text after. Where the shaper does not set each piece apart, as
 * when a ligature reaches across a note or the face removes U+2060, each piece is shaped on its
 * own instead, as text a note does not join is. */
static litryn_result finish_joined(builder *b, pending_run *pending)
{
    const litryn_typesetting_scalar *scalars =
        (const litryn_typesetting_scalar *)b->result->scalars.data + pending->first_scalar;
    const size_t count = pending->scalar_count;
    const size_t start = pending->request.logical_start;
    const size_t end = start + pending->request.logical_length;
    litryn_typesetting_shape_request q = pending->request;
    TRY(litryn_shape_joined_request(&b->joined, scalars, count, start, end, &q));
    litryn_typesetting_outcome outcome;
    ++b->report.work.shaper_calls;
    TRY(litryn_shape_collect(&b->output, &q, b->joined.starts.data, b->joined.starts.length,
                             sizeof(litryn_u32), 0, sizeof(litryn_u32), b->request->shape,
                             b->request->shape_user, &outcome));
    if (outcome != LITRYN_TYPESETTING_SHAPED)
    {
        return refuse(b, outcome, start, end - start);
    }
    /* Each piece starts a cluster of its own, a note's holding the note alone. */
    litryn_typesetting_shaper_glyph *wire = b->output.wire.data;
    const size_t glyphs = b->output.wire.length;
    bool apart = false;
    for (size_t i = 0, g = 0; i < count && !apart;)
    {
        const size_t from = i;
        if (scalars[i].kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            ++i;
        }
        while (i < count && scalars[i].kind != LITRYN_TEXT_ITEM_OBJECT &&
               scalars[from].kind != LITRYN_TEXT_ITEM_OBJECT)
        {
            ++i;
        }
        const size_t piece = scalars[from].logical_start - start;
        const size_t after = (i < count ? scalars[i].logical_start : end) - start;
        apart = g == glyphs || wire[g].cluster_start != piece;
        while (g < glyphs && wire[g].cluster_start < after)
        {
            ++g;
        }
    }
    const size_t first_run = b->result->runs.length;
    for (size_t i = 0, g = 0; i < count;)
    {
        const size_t from = i;
        const bool note = scalars[i].kind == LITRYN_TEXT_ITEM_OBJECT;
        i += note;
        while (!note && i < count && scalars[i].kind != LITRYN_TEXT_ITEM_OBJECT)
        {
            ++i;
        }
        const size_t piece = scalars[from].logical_start;
        const size_t after = i < count ? scalars[i].logical_start : end;
        pending_run part = *pending;
        part.notes = 0;
        part.object = note;
        part.first_scalar = pending->first_scalar + from;
        part.scalar_count = i - from;
        part.request.logical_start = piece;
        part.request.logical_length = after - piece;
        part.request.beginning = pending->request.beginning && piece == start;
        part.request.ending = pending->request.ending && after == end;
        if (apart)
        {
            TRY(finish_run(b, &part));
            continue;
        }
        const size_t h0 = g;
        while (g < glyphs && wire[g].cluster_start < after - start)
        {
            wire[g].cluster_start -= piece - start;
            ++g;
        }
        TRY(publish_pending(b, &part, false, wire + h0, g - h0));
    }
    if (!apart)
    {
        litryn_typesetting_run *runs = b->result->runs.data;
        for (size_t r = first_run; r + 1 < b->result->runs.length; ++r)
        {
            runs[r].joins_next = true;
        }
        ++b->report.work.joined_notes;
    }
    pending->active = false;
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
           a->weight == c->weight && a->width == c->width && a->style == c->style &&
           litryn_typesetting_same_features(a, c) && litryn_typesetting_same_tracking(a, c) &&
           litryn_typesetting_same_position(a, c) && litryn_typesetting_same_transform(a, c);
}

static litryn_result finish_run(builder *b, pending_run *pending)
{
    if (!pending->active)
    {
        return LITRYN_OK;
    }
    if (pending->notes)
    {
        return finish_joined(b, pending);
    }
    bool synthesized = false;
    litryn_typesetting_run_view run = {0};
    if (b->context.view && !pending->cap && !pending->tab && !pending->small && !pending->object &&
        pending->request.key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL)
    {
        run = litryn_shape_context_run(&b->context, &pending->request);
    }
    if (run.record && script_equal(run.record->script, pending->request.script) &&
        key_same(&run.record->key, &pending->request.key))
    {
        TRY(litryn_shape_replay(b->context.view, &run, &b->output));
        ++b->report.work.replayed_runs;
    }
    else
    {
        TRY(shape_pending(b, pending, &synthesized));
    }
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

/* Small capitals (LANGUAGE §6, InDesign's rule): a letter takes the face's small capital
 * (`smcp` for a lowercase letter, `c2sc` for a capital under `all-small`) where the face has one
 * for it, else is synthesized: its capital at 7/10 of its size, the features asked of it off and
 * FEATURE_CAPITALS on, an em baseline shift kept at the text's own em. A decision for the face and
 * the grapheme's first scalar alone, so every run, line and kept paragraph reaches the same one
 * (rekey). Without script_glyphs, nothing is synthesized. */
static litryn_result small_capital(builder *b, const litryn_typesetting_grapheme *g,
                                   litryn_typesetting_face face, litryn_typesetting_key *key,
                                   bool *synthesized)
{
    *synthesized = false;
    const litryn_u64 smcp = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP;
    const litryn_u64 c2sc = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_C2SC;
    if (!(key->features_on & (smcp | c2sc)) || !b->request->script_glyphs)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_scalar *first =
        &((const litryn_typesetting_scalar *)b->result->scalars.data)[g->first_scalar];
    const litryn_u32 scalar = first->value;
    const bool lower = litryn_typesetting_capital(scalar) != scalar;
    const bool capital =
        !lower && utf8proc_tolower((utf8proc_int32_t)scalar) != (utf8proc_int32_t)scalar;
    const unsigned query = lower && (key->features_on & smcp)     ? LITRYN_TYPESETTING_GLYPHS_SMCP
                           : capital && (key->features_on & c2sc) ? LITRYN_TYPESETTING_GLYPHS_C2SC
                                                                  : 0;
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
                                      b->input.utf8 + first->logical_start, first->logical_length,
                                      &feature));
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
    key->features_on =
        (key->features_on & ~(smcp | c2sc)) | (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_CAPITALS);
    key->features_off &= ~(smcp | c2sc);
    *synthesized = true;
    return LITRYN_OK;
}

/* A grapheme's key as read (key_at): one leaving the exact range is its script that cannot be
 * sized (LANGUAGE §12: each level 7/12 of the one holding it), refused at that grapheme, the
 * run so far finished. */
static litryn_result script_size(builder *b, litryn_result read,
                                 const litryn_typesetting_grapheme *g, pending_run *pending,
                                 bool *refused)
{
    *refused = read == LITRYN_ERROR_LIMIT;
    if (!*refused)
    {
        return read;
    }
    TRY(finish_run(b, pending));
    return refuse(b, LITRYN_TYPESETTING_SCRIPT_SIZE, g->logical_start, g->logical_length);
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
 * litryn_typesetting_run.joins_next) only where no line can break at either of its edges, so a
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

static litryn_result shape_paragraph(builder *b, const litryn_typesetting_paragraph *paragraph)
{
    litryn_typesetting_result *r = b->result;
    litryn_typesetting_scalar *scalars = r->scalars.data;
    litryn_typesetting_grapheme *graphemes = r->graphemes.data;
    pending_run pending = {0};
    pending_run note = {0}; /* A margin note the pending run's text may join (note_joins). */
    size_t context_start = paragraph->logical_start;
    size_t context_end = context_start;
    size_t scan = paragraph->first_scalar;
    /* Its drop cap (LANGUAGE §4): up to drop-cap-letters grapheme clusters of text from its
     * start (past suppressed spaces), before any space, tab, break or other item. */
    const size_t end = paragraph->first_grapheme + paragraph->grapheme_count;
    const litryn_publishing_paragraph *defaults =
        b->input.paragraphs[paragraph->input_paragraph].paragraph_defaults;
    size_t cap_first = end;
    size_t cap_end = end;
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
            context_end = scan == paragraph->first_scalar + paragraph->scalar_count
                              ? paragraph->logical_start + paragraph->logical_length
                              : scalars[scan].logical_start;
        }
        /* Its first line's text takes its contexts' twins (LANGUAGE §4). */
        b->twin = b->first_line_end != SIZE_MAX && g->logical_start < b->first_line_end;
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
                b->input.utf8[left->logical_start] != '\t')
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
        bool refused;
        TRY(script_size(b, key_at(b, item, &key), g, &pending, &refused));
        if (refused)
        {
            return LITRYN_OK;
        }
        /* A grapheme is set whole in its first scalar's key: a mark whose style differs from its
         * base's (a span whose text opens with it) is shaped with its base, in the base's face and
         * size, so the face's mark attachment keeps the two together (TEXT_COMPOSITION "Paragraph
         * analysis"). */
        for (size_t j = 1; j < g->scalar_count; ++j)
        {
            const litryn_typesetting_scalar current = scalars[g->first_scalar + j];
            if (current.level != first.level || !script_equal(current.script, first.script))
            {
                TRY(finish_both(b, &pending, &note));
                return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY, g->logical_start,
                              g->logical_length);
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
            b->input.utf8[g->logical_start] != '\t' &&
            (key.features_on & ((UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_SMCP) |
                                (UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_C2SC))))
        {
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
            litryn_typesetting_font own_font = {0};
            ++b->report.work.fallback_calls;
            TRY(b->request->resolve_font(b->request->font_user, &own, &own_font));
            if (own_font.found)
            {
                TRY(small_capital(b, g, own_font.face, &key, &small));
            }
        }
        bool equal = false;
        if (pending.active)
        {
            equal = pending.context == context && pending.first_line == b->twin &&
                    pending.small == small;
            if (!equal)
            {
                TRY(key_equal(b, pending.request.key, key, &equal));
            }
        }
        /* A tab is a run of its own, so its line can set its advance alone; so is an inline
         * object, whose advance is its width. */
        const bool tab = g->logical_length == 1 && b->input.utf8[g->logical_start] == '\t';
        const bool object = first.kind == LITRYN_TEXT_ITEM_OBJECT;
        if ((cap && (first.level ^ paragraph->base_level) % 2) || (object && first.level % 2) ||
            (object && g->scalar_count != 1))
        {
            /* A cap stands at its paragraph's start edge, its first letters there only at the
             * paragraph's own direction: a cap against it (Latin opening a right-to-left
             * paragraph, Hebrew a left-to-right one) is refused where it stands; so are
             * right-to-left objects, not built yet, and an object a mark joins. */
            TRY(finish_both(b, &pending, &note));
            return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY, g->logical_start,
                          g->logical_length);
        }
        /* A margin note in its line between letters of one run's text joins it (note_joins). */
        const litryn_text_object *held =
            object ? litryn_text_object_holding(&b->input, g->logical_start) : NULL;
        const bool joining =
            held && held->margin && pending.active && !note.active && equal && !cap && !small &&
            !pending.tab && !pending.object && !pending.cap && !pending.small &&
            first.level == pending.request.level && first.level % 2 == 0 &&
            script_equal(first.script, pending.request.script) &&
            pending.request.key.position == LITRYN_TYPOGRAPHY_POSITION_NORMAL &&
            g->logical_length == 3 && note_before(scalars[g->first_scalar - 1].value);
        if (pending.active &&
            (!equal || tab || pending.tab || (object && !joining) || pending.object ||
             (pending.cap != 0) != cap || first.level != pending.request.level ||
             !script_equal(first.script, pending.request.script)))
        {
            TRY(finish_both(b, &pending, &note));
        }
        const char *family;
        const char *language;
        const unsigned char *features;
        TRY(key_text(b, key, &family, &language));
        TRY(litryn_typesetting_key_features(b->input.typography, &key, &features));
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
            .scalar_count = g->scalar_count,
            /* Common and Inherited characters stay in the family of the cluster before them in
             * their run (LANGUAGE "Selection"). */
            .prefer = pending.active && equal && !tab && !object && !pending.tab &&
                              !pending.object && first.level == pending.request.level &&
                              script_equal(first.script, pending.request.script)
                          ? pending.request.face
                          : (litryn_typesetting_face){0}};
        /* Maths is set in the maths face (LANGUAGE §12), its space too. */
        const litryn_text_object *math_object =
            object ? litryn_text_object_holding(&b->input, g->logical_start) : NULL;
        const bool math = math_object && math_object->math;
        litryn_typesetting_font_request math_request = font_request;
        if (math)
        {
            /* Its `math-font`, a declared family, else the release's (LANGUAGE §6). */
            const bool declared = math_object->math_family_length != 0;
            if ((!declared && !b->request->math_family_length) || !b->request->math_face)
            {
                TRY(finish_both(b, &pending, &note));
                return refuse(b, LITRYN_TYPESETTING_MATH_UNAVAILABLE, g->logical_start,
                              g->logical_length);
            }
            math_request.family = declared ? (const char *)b->input.math_bytes +
                                                 math_object->math_start + math_object->math_length
                                           : b->request->math_family;
            math_request.key.family.length =
                declared ? math_object->math_family_length : b->request->math_family_length;
            math_request.key.weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT;
            math_request.key.width = LITRYN_TYPOGRAPHY_NORMAL_WIDTH;
            math_request.key.style = LITRYN_TYPOGRAPHY_NORMAL_STYLE;
            math_request.prefer = (litryn_typesetting_face){0};
        }
        litryn_typesetting_font font = {0};
        ++b->report.work.fallback_calls;
        TRY(b->request->resolve_font(b->request->font_user, math ? &math_request : &font_request,
                                     &font));
        if (!font.found)
        {
            TRY(finish_both(b, &pending, &note));
            return refuse(b,
                          !math                             ? LITRYN_TYPESETTING_FONT_UNAVAILABLE
                          : math_object->math_family_length ? LITRYN_TYPESETTING_MATH_FONT
                                                            : LITRYN_TYPESETTING_MATH_UNAVAILABLE,
                          g->logical_start, g->logical_length);
        }
        g->face = font.face;
        if (paragraph->first_line_probe && b->twin && b->face_kept && !object && !cap && !math &&
            first.kind == LITRYN_TEXT_ITEM_TEXT)
        {
            /* The face its plain text would take: an automatic hyphen at the first line's end
             * joins the two (the prose policy hyphenates within one face). */
            b->twin = false;
            litryn_typesetting_key plain;
            const litryn_result keyed = key_at(b, item, &plain);
            b->twin = true;
            TRY(keyed);
            litryn_typesetting_font_request request = font_request;
            request.key = plain;
            TRY(key_text(b, plain, &request.family, &request.language));
            litryn_typesetting_font own = {0};
            ++b->report.work.fallback_calls;
            TRY(b->request->resolve_font(b->request->font_user, &request, &own));
            b->face_kept = own.found && own.face.value == font.face.value;
        }
        if (pending.active && font.face.value != pending.request.face.value)
        {
            TRY(finish_both(b, &pending, &note));
        }
        const pending_run fresh =
            (pending_run){.active = true,
                          .first_line = b->twin,
                          .tab = tab,
                          .object = object,
                          .cap = cap ? (unsigned char)cap_lines : 0,
                          .small = small,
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
                                      .features = features,
                                      .face = font.face,
                                      .font_token = font.token,
                                      .level = first.level,
                                      .direction = first.level % 2 == 0 ? LITRYN_TYPESETTING_LTR
                                                                        : LITRYN_TYPESETTING_RTL,
                                      .script = first.script}};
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
        if (!pending.active)
        {
            pending = fresh;
        }
        pending.scalar_count += g->scalar_count;
        pending.request.logical_length =
            g->logical_start + g->logical_length - pending.request.logical_start;
        pending.request.ending = g->logical_start + g->logical_length == context_end;
    }
    return finish_both(b, &pending, &note);
}

/* Whether paragraph i sets its first line in a style (LANGUAGE §4): text in a scope with one,
 * not a list's marker, an object or an empty line. */
static bool first_lined(const builder *b, size_t i)
{
    const litryn_text_paragraph *p = &b->input.paragraphs[i];
    return p->paragraph_defaults->first_line_context && p->kind == LITRYN_TEXT_PARAGRAPH_TEXT &&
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

/* A paragraph's direction (LANGUAGE §6): its composition's `direction` where one is written,
 * else the request's. */
static litryn_typesetting_direction paragraph_direction(const builder *b,
                                                        const litryn_text_paragraph *input)
{
    const litryn_composition_spec *c = &input->paragraph_composition;
    if (!c->present || c->direction == LITRYN_COMPOSITION_FROM_TEXT)
    {
        return b->request->direction;
    }
    return c->direction == LITRYN_COMPOSITION_RTL ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
}

/* Whether a paragraph has a drop cap (LANGUAGE §4). */
static bool capped(const litryn_text_paragraph *input)
{
    const litryn_publishing_paragraph *p = input->paragraph_defaults;
    return (p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && p->drop_cap;
}

/* Link the paragraphs needed by cap placement, first-line paint or
 * regional diagnostics within the fresh chunk, in shaping order. */
static void index_styled(litryn_typesetting_result *r, size_t i)
{
    litryn_typesetting_paragraph *ps = r->paragraphs.data;
    const litryn_typesetting_paragraph *p = &ps[i];
    if (!p->has_cap && !p->regional && p->first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE)
    {
        return;
    }
    r->has_caps |= p->has_cap;
    if (r->first_styled == SIZE_MAX)
    {
        r->first_styled = i;
    }
    else if (ps[r->last_styled].chunk_next_styled != i - r->last_styled)
    {
        ps[r->last_styled].chunk_next_styled = i - r->last_styled;
    }
    r->last_styled = i;
}

static litryn_result shape_range(builder *b, size_t from, size_t to, size_t prior)
{
    for (size_t i = from; i < to; ++i)
    {
        b->report.paragraph = i;
        const litryn_text_paragraph *input = &b->input.paragraphs[i];
        litryn_typesetting_paragraph paragraph = {.input_paragraph = i,
                                                  .logical_start = input->logical_start,
                                                  .logical_length = input->logical_length,
                                                  .policy = paragraph_direction(b, input),
                                                  .first_scalar = b->result->scalars.length,
                                                  .first_grapheme = b->result->graphemes.length,
                                                  .first_run = b->result->runs.length,
                                                  .first_line = LITRYN_TYPESETTING_FIRST_LINE_NONE};
        TRY(decode(b, input, &paragraph));
        TRY(analyze(b, &paragraph));
        b->context = (litryn_shape_context){0};
        if (b->prior && prior != SIZE_MAX && !first_lined(b, i) && !capped(input))
        {
            b->context = litryn_shape_context_of(b->prior, prior + (i - from), &paragraph,
                                                 b->result->scalars.data);
        }
        b->first_line_end = SIZE_MAX;
        if (first_lined(b, i))
        {
            if (!b->request->first_line)
            {
                return refuse(b, LITRYN_TYPESETTING_UNSUPPORTED_CLUSTER_BOUNDARY,
                              input->logical_start, input->logical_length);
            }
            litryn_u64 words[LITRYN_TYPESETTING_FIRST_LINE_WORDS];
            size_t count;
            size_t styled;
            TRY(first_line_request(b, i, words, &count, &styled));
            const size_t segment = first_segment_end(b, &paragraph);
            if (styled == LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN)
            {
                /* A probe: its whole first segment styled, never kept as its final shaping. */
                styled = segment - paragraph.logical_start;
                paragraph.first_line_probe = true;
                b->face_kept = true;
                ++b->report.work.first_line_probes;
                if (b->request->retain)
                {
                    /* Paragraph i is signed: a probe is never kept by identity. */
                    const paragraph_mark *marks = b->result->marks.data;
                    const size_t at = i - b->signed_from;
                    if (i < b->signed_from || at >= b->result->marks.length ||
                        marks[at].form == SIZE_MAX)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    ((unsigned char *)b->result->signatures.data)[marks[at].form] = 1;
                }
            }
            else if (styled > segment - paragraph.logical_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            paragraph.first_line = styled;
            b->first_line_end = paragraph.logical_start + styled;
        }
        b->has_cap = b->regional = false;
        litryn_result shaped = shape_paragraph(b, &paragraph);
        paragraph.has_cap = b->has_cap;
        paragraph.regional = b->regional;
        paragraph.first_line_face_kept = paragraph.first_line_probe && b->face_kept;
        b->face_kept = false;
        b->twin = false;
        b->first_line_end = SIZE_MAX;
        TRY(shaped);
        paragraph.run_count = b->result->runs.length - paragraph.first_run;
        TRY(litryn_vector_append(&b->result->paragraphs, &paragraph, 1));
        index_styled(b->result, b->result->paragraphs.length - 1);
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
static litryn_result sign_values(const builder *b, signer *out, const litryn_typography_values *v)
{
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
    PUT(put_u64(out, (litryn_u64)v->width));
    PUT(put_u64(out, (litryn_u64)v->style));
    PUT(put_u64(out, v->features_on));
    PUT(put_u64(out, v->features_off));
    /* Nor is tracking, but every width reads it. */
    PUT(put_u64(out, v->tracking.numerator));
    PUT(put_u64(out, v->tracking.denominator));
    PUT(put_u64(out, v->tracking.negative));
    /* A prose script's position sets its glyphs or its size and shift. */
    PUT(put_u64(out, v->position));
    /* The character transforms: a horizontal scale every width reads, the rest paint. */
    const litryn_quantity_rational transforms[] = {v->baseline_shift.absolute, v->baseline_shift.em,
                                                   v->horizontal_scale, v->vertical_scale,
                                                   v->slant};
    for (size_t k = 0; k < sizeof(transforms) / sizeof(*transforms); ++k)
    {
        PUT(put_u64(out, transforms[k].numerator));
        PUT(put_u64(out, transforms[k].denominator));
        PUT(put_u64(out, transforms[k].negative));
    }
    /* Maths' face family (`math-font`) and the other OpenType features (`features`), each a
     * length and its bytes. */
    const litryn_typography_text texts[] = {v->math_font, v->features};
    for (size_t k = 0; k < 2; ++k)
    {
        const char *bytes = NULL;
        PUT(litryn_typography_get_text(b->input.typography, texts[k], &bytes));
        PUT(put_u64(out, texts[k].length));
        PUT(put(out, bytes, texts[k].length));
    }
    return LITRYN_OK;
}

/* A typography context's key by value: its values record's (sign_values), signed once for every
 * context pointing at it, as its length and bytes, then what is the context's own. */
static litryn_result put_context(const builder *b, signer *out,
                                 const litryn_typography_context *context)
{
    context_memo *m = b->memo;
    PUT(memo_room(m));
    struct memo_slot *slot = &m->slots[memo_at(m, context->values)];
    if (!slot->values)
    {
        const size_t start = m->bytes.length;
        signer w = {.out = &m->bytes};
        litryn_result made = sign_values(b, &w, context->values);
        made = made == LITRYN_OK ? flush(&w) : made;
        if (made != LITRYN_OK)
        {
            m->bytes.length = start;
            return made;
        }
        *slot = (struct memo_slot){context->values, start, m->bytes.length - start};
        ++m->count;
    }
    PUT(put_u64(out, slot->length));
    PUT(put(out, (const unsigned char *)m->bytes.data + slot->start, slot->length));
    /* Not a shaping input, but line breaking reads it: a paragraph kept here keeps its breaks. */
    PUT(put_u64(out, context->nobreak));
    /* Nor its paragraph's tab stops, which its tabs carry (tab_stops_of), leaders included. */
    const litryn_typography_context *scope =
        litryn_typography_context_at(b->input.typography, context->paragraph_scope);
    litryn_tab_stops stops = {0};
    if (scope &&
        !litryn_tab_table_stops(litryn_typography_tab_lists(b->input.typography),
                                litryn_publishing_tab_stops(scope->paragraph_defaults), &stops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    PUT(put_u64(out, scope != NULL));
    litryn_tab_words words = {0};
    for (litryn_u64 word = 0; litryn_tab_stops_word(&stops, &words, &word);)
    {
        PUT(put_u64(out, word));
    }
    return LITRYN_OK;
}

/* What the line search keys a paragraph's plan by beyond its records and contexts. */
static litryn_result sign_plan(signer *out, const litryn_text_paragraph *input)
{
    PUT(put_u64(out, (litryn_u64)input->kind | (litryn_u64)input->lone_placement << 16));
    const litryn_composition_spec *c = &input->paragraph_composition;
    PUT(put_u64(out, c->present));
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
        /* Its `protrusion-amounts` table by its content digest. */
        if (c->protrusion_amounts)
        {
            PUT(put_u64(out, c->protrusion_amounts));
        }
    }
    return LITRYN_OK;
}

/* Its drop cap (LANGUAGE §4): its lines, letters and style, and its strut, which with its
 * fonts set the cap's size. */
static litryn_result sign_cap(const builder *b, const litryn_text_paragraph *input, signer *out)
{
    const litryn_publishing_paragraph *p = input->paragraph_defaults;
    PUT(put_u64(out, capped(input)));
    if (!capped(input))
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
 * keys a paragraph's plan by beyond its shaping (litryn_paragraph_input_key: the paragraph's kind,
 * its one line's placement and its composition, each item's suppression, each mapping's place,
 * role, typography and decoration), so a paragraph kept here has the same plan inputs too: the
 * search takes its plan without keying it again. A field the plan key gains belongs here as well.
 *
 * First what its chunk gives: its bytes, and each of its items and mappings relative to it, a
 * mapping's supplier by the chunk's ordinal, read from chunk `c` where mark `m` places the
 * paragraph. A chunk's records never change, so this part is the same whenever the chunk and
 * the place are (same_signature compares them so). */
static litryn_result sign_records(const litryn_text_chunk *c, const paragraph_mark *m, signer *out)
{
    if (m->chunk_logical > c->byte_count || m->logical_length > c->byte_count - m->chunk_logical ||
        m->chunk_item > c->item_count || m->item_count > c->item_count - m->chunk_item)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t shift = m->chunk_logical;
    PUT(put_u64(out, m->logical_length));
    PUT(put(out, c->bytes + shift, m->logical_length));
    PUT(put_u64(out, m->item_count));
    for (size_t i = 0; i < m->item_count; ++i)
    {
        const litryn_text_item_record record = litryn_text_chunk_item(c, m->chunk_item + i);
        const litryn_text_item_record *item = &record;
        const litryn_u64 head[] = {(litryn_u64)item->kind, item->logical_start - shift,
                                   item->logical_length, (litryn_u64)item->suppression,
                                   item->mapping_count};
        PUT(put_u64s(out, head, sizeof(head) / sizeof(head[0])));
        for (size_t j = 0; j < item->mapping_count; ++j)
        {
            const litryn_text_mapping_record mapping =
                litryn_text_chunk_mapping(c, item->first_mapping + j);
            const litryn_text_mapping_record *mp = &mapping;
            const litryn_u64 fields[] = {mp->logical_start - shift, mp->logical_length,
                                         (litryn_u64)mp->role, mp->supplier};
            PUT(put_u64s(out, fields, sizeof(fields) / sizeof(fields[0])));
        }
    }
    return LITRYN_OK;
}

/* Its inline objects (LANGUAGE §5), whose items are one U+FFFC each (inline maths with breaks,
 * one per piece and space, all fixed by its notation, signed here): each one's place, box and
 * picture. Whether it has any: `*any`. */
static litryn_result sign_objects(const builder *b, const litryn_text_paragraph *input, signer *out,
                                  bool *any)
{
    const litryn_text_object *o =
        b->input.objects + litryn_text_object_from(&b->input, input->logical_start);
    const litryn_text_object *end = b->input.objects + b->input.object_count;
    *any = o < end && o->logical_start < input->logical_start + input->logical_length;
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
        const size_t resource_length = o->resource ? strlen(o->resource) : 0;
        PUT(put_u64(out, resource_length));
        PUT(put(out, o->resource, resource_length));
        if (!o->artwork)
        {
            /* An image is named by its bytes' digest, its resource name empty. */
            PUT(put(out, o->digest, sizeof(o->digest)));
        }
        const litryn_u64 picture[] = {o->artwork, o->fit, o->align, o->clip, o->margin};
        PUT(put_u64s(out, picture, 5));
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

/* Its first line's style (LANGUAGE §4): each of its suppliers' contexts' twin by value, what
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
    size_t count;
    size_t styled;
    PUT(first_line_request(b, i, words, &count, &styled));
    PUT(put_u64(out, count));
    PUT(put_u64s(out, words, count));
    return put_u64(out, 0);
}

/* What names its inputs among the stores that share one typography store's records, beside its
 * chunk and its place in it (paragraph_mark): which of its suppliers share a context, and each
 * context by the records it points at, which within those stores are its values
 * (litryn_typography_identity_shares): its values record (with its strings), whether it breaks,
 * and its paragraph scope's block (its tab stops). The suppliers are counted from the chunk
 * places, which lie side by side, so that no chunk is read: a chunk's suppliers are its place's
 * up to the next one's. */
static litryn_result sign_identity(const builder *b, size_t i, signer *out)
{
    const litryn_text_chunk_place *place = &b->input.chunks[i];
    const size_t count = place[1].supplier - place->supplier;
    const litryn_text_supplier *suppliers = b->input.suppliers + place->supplier;
    PUT(put_u64(out, count));
    for (size_t k = 0; k < count; ++k)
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
        const size_t at = suppliers[k].context;
        const litryn_typography_context *context = at < b->context_count ? &b->contexts[at] : NULL;
        const litryn_typography_context *scope =
            context && context->paragraph_scope < b->context_count
                ? &b->contexts[context->paragraph_scope]
                : NULL;
        /* Addresses as they are, a fixed width each: what the count and `first` say follows. */
        const void *named[] = {context ? (const void *)context->values : NULL,
                               scope ? (const void *)scope->paragraph_defaults : NULL};
        unsigned char record[1 + sizeof(named)];
        record[0] = (unsigned char)((context != NULL) | (scope != NULL) << 1 |
                                    (context && context->nobreak) << 2);
        memcpy(record + 1, named, sizeof(named));
        PUT(put(out, record, sizeof(record)));
    }
    return LITRYN_OK;
}

/* Then what this evaluation adds: first the plan inputs, then where the paragraph lies in its
 * chunk, which suppliers share a context, and each context by value with its decoration (a
 * mapping's typography is its supplier's, an item's its first mapping's). Whether it has an
 * inline object: `*objects`. */
static litryn_result sign_suppliers(const builder *b, const litryn_text_paragraph *input,
                                    const litryn_text_chunk_place *place, signer *out,
                                    bool *objects)
{
    const litryn_text_chunk *c = place->chunk;
    const litryn_text_supplier *suppliers = b->input.suppliers + place->supplier;
    PUT(sign_plan(out, input));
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
            PUT(put_u64(out, context->values->decoration));
            PUT(put_context(b, out, context));
        }
    }
    PUT(sign_cap(b, input, out));
    PUT(sign_objects(b, input, out, objects));
    return sign_first_line(b, input, place, out);
}

/* Whether a signature holds `c`. A keepable chunk's allocator outlives every holder
 * (litryn_text_reuse), and a later itemization takes the chunk itself. Another is made again by
 * every full realization, so a result holding it would keep alive what a failed one made beside
 * the chunk the last good one holds: it is held only for a paragraph same_pair keeps, whose chunk
 * the last realization had, and only when it was made with the result's allocator, which is then
 * known to outlive the result. */
static bool holdable(const builder *b, const litryn_text_chunk *c)
{
    const litryn_allocator a = b->result->allocator;
    return c->keepable ||
           (b->kept && c->allocator.user == a.user && c->allocator.allocate == a.allocate &&
            c->allocator.deallocate == a.deallocate);
}

/* A filter for the alignment search. Compute it once when signing a
 * paragraph. A match still requires the complete shaping inputs. */
static litryn_u32 text_key(const unsigned char *text, size_t n)
{
    litryn_u32 value = (litryn_u32)n;
    for (size_t i = 0; i < n; ++i)
    {
        value = (value * 16777619u) ^ text[i];
    }
    return value;
}

/* Paragraph i's signature, appended to `bytes`, which `*out` marks (its chunk not yet held). A
 * keepable paragraph's chunk part is its chunk, which its mark holds once kept; another's is
 * signed among its bytes, and its mark holds the chunk too when it may (holdable), which a
 * simple one's identity part then names. */
static litryn_result sign_one(builder *b, size_t i, litryn_vector *bytes, paragraph_mark *out)
{
    /* Chunk i is paragraph i's. */
    const litryn_text_chunk_place *place = &b->input.chunks[i];
    const litryn_text_paragraph *input = &b->input.paragraphs[i];
    paragraph_mark mark = {.start = bytes->length,
                           .chunk = holdable(b, place->chunk) ? place->chunk : NULL,
                           .keepable = place->chunk->keepable,
                           .chunk_logical = input->logical_start - place->logical,
                           .chunk_item = input->first_item - place->item,
                           .logical_length = input->logical_length,
                           .item_count = input->item_count,
                           .first_item = input->first_item};
    const bool lined = b->request->first_line && first_lined(b, i);
    mark.simple = mark.chunk && !lined && !capped(input) && i + 1 < b->input.chunk_count &&
                  place[1].supplier - place->supplier == place->chunk->supplier_count;
    signer w = {.out = bytes};
    if (!mark.keepable)
    {
        PUT(sign_records(place->chunk, &mark, &w));
        PUT(flush(&w));
    }
    if (mark.chunk_logical > place->chunk->byte_count ||
        mark.logical_length > place->chunk->byte_count - mark.chunk_logical)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    mark.sample = mark.logical_length
                      ? text_key(place->chunk->bytes + mark.chunk_logical, mark.logical_length)
                      : 0;
    mark.records = bytes->length - mark.start;
    if (mark.simple)
    {
        PUT(sign_identity(b, i, &w));
        PUT(flush(&w));
    }
    mark.identity = bytes->length - mark.start - mark.records;
    bool objects = false;
    PUT(sign_suppliers(b, input, place, &w, &objects));
    PUT(flush(&w));
    /* With an object it is not simple: its identity part is then never read. */
    mark.simple = mark.simple && !objects;
    mark.end = bytes->length;
    mark.form = lined ? bytes->length - 1 : SIZE_MAX;
    ++b->report.work.signed_paragraphs;
    *out = mark;
    return LITRYN_OK;
}

/* Paragraphs [from, to)'s signatures, appended to `r`'s, their marks holding their chunks. */
static litryn_result sign_range(builder *b, litryn_typesetting_result *r, size_t from, size_t to)
{
    PUT(litryn_vector_reserve_exact(&r->marks, r->marks.length + (to - from)));
    for (size_t i = from; i < to; ++i)
    {
        paragraph_mark mark;
        PUT(sign_one(b, i, &r->signatures, &mark));
        PUT(litryn_vector_append(&r->marks, &mark, 1));
        litryn_text_chunk_hold(mark.chunk);
    }
    r->retained = true;
    return LITRYN_OK;
}

/* Whether paragraph i, against a store sharing the records of the one `previous` was signed
 * against, has the signature of `previous`'s paragraph j without being signed: j simple, and i of
 * the same chunk at the same place, still simple, with the same identity part and plan inputs.
 * The records its contexts point at give their values, tab stops and strings; with the chunk at
 * its place (whose OBJECT items are the paragraph's objects) they give every other byte of the
 * signature (sign_suppliers). The identity and plan inputs are signed into `scratch` and compared
 * with the start of j's own. */
static litryn_result same_identity(const builder *b, const litryn_typesetting_result *previous,
                                   size_t j, size_t i, litryn_vector *scratch, bool *same)
{
    const paragraph_mark *m = (const paragraph_mark *)previous->marks.data + j;
    const litryn_text_chunk_place *place = &b->input.chunks[i];
    const litryn_text_paragraph *input = &b->input.paragraphs[i];
    *same = false;
    if (!m->simple || m->chunk != place->chunk || i + 1 >= b->input.chunk_count ||
        m->chunk_logical != input->logical_start - place->logical ||
        m->chunk_item != input->first_item - place->item ||
        m->logical_length != input->logical_length || m->item_count != input->item_count ||
        capped(input) || (b->request->first_line && first_lined(b, i)))
    {
        return LITRYN_OK;
    }
    litryn_vector_clear(scratch);
    /* Not {.out = scratch}, which would clear its buffer for every paragraph compared. */
    signer w;
    w.out = scratch;
    w.n = 0;
    PUT(sign_identity(b, i, &w));
    PUT(flush(&w));
    if (scratch->length != m->identity)
    {
        return LITRYN_OK;
    }
    PUT(sign_plan(&w, input));
    PUT(flush(&w));
    /* Its identity part, then its contexts part, which starts with its plan inputs: each is
     * self-delimiting, so equal leading bytes are equal parts. */
    const size_t start = m->start + m->records;
    *same = scratch->length <= m->end - start &&
            memcmp((const unsigned char *)previous->signatures.data + start, scratch->data,
                   scratch->length) == 0;
    return LITRYN_OK;
}

/* The chunk part of a signature `m` of `r` marks: among its bytes, or else signed again from its
 * chunk into `scratch`. */
static litryn_result records_of(const litryn_typesetting_result *r, const paragraph_mark *m,
                                litryn_vector *scratch, const unsigned char **bytes, size_t *length)
{
    if (!m->keepable)
    {
        *bytes = (const unsigned char *)r->signatures.data + m->start;
        *length = m->records;
        return LITRYN_OK;
    }
    litryn_vector_clear(scratch);
    signer w = {.out = scratch};
    PUT(sign_records(m->chunk, m, &w));
    PUT(flush(&w));
    *bytes = scratch->data;
    *length = scratch->length;
    return LITRYN_OK;
}

/* Whether the signatures `am` of `a` and `cm` of `c` mark are equal, as if both were all bytes
 * and neither had an identity part: their chunk parts are equal when they hold one chunk at one
 * place, and else compared as signed (records_of, into the two scratch vectors). */
static litryn_result same_signature(const litryn_typesetting_result *a, const paragraph_mark *am,
                                    const litryn_typesetting_result *c, const paragraph_mark *cm,
                                    litryn_vector scratch[2], bool *same)
{
    const size_t a_start = am->start + am->records + am->identity;
    const size_t c_start = cm->start + cm->records + cm->identity;
    *same = am->end - a_start == cm->end - c_start &&
            memcmp((const unsigned char *)a->signatures.data + a_start,
                   (const unsigned char *)c->signatures.data + c_start, am->end - a_start) == 0;
    if (!*same || (am->chunk && am->chunk == cm->chunk))
    {
        /* One chunk: one place gives equal parts, and another a different `where` among the
         * bytes just compared (sign_suppliers). */
        *same = *same && am->chunk_logical == cm->chunk_logical &&
                am->chunk_item == cm->chunk_item && am->logical_length == cm->logical_length &&
                am->item_count == cm->item_count;
        return LITRYN_OK;
    }
    const unsigned char *a_bytes;
    const unsigned char *c_bytes;
    size_t a_length;
    size_t c_length;
    PUT(records_of(a, am, &scratch[0], &a_bytes, &a_length));
    PUT(records_of(c, cm, &scratch[1], &c_bytes, &c_length));
    *same = a_length == c_length && (!a_length || memcmp(a_bytes, c_bytes, a_length) == 0);
    return LITRYN_OK;
}

/* How paragraph i compares with `previous`'s paragraph j (same_pair). */
enum
{
    CHANGED,
    SAME_IDENTITY,
    SAME_SIGNATURE
};

/* How paragraph i compares with `previous`'s paragraph j. Against a store sharing the records of
 * the one `previous` was signed against: by identity, which signs nothing, else signed into `r`'s
 * bytes as `slot` (once, whichever paragraph it is compared with) and compared. Against another, by
 * the marks of `r`, which has every paragraph's. */
static litryn_result same_pair(builder *b, const litryn_typesetting_result *previous, size_t j,
                               litryn_typesetting_result *r, size_t i, probe *slot,
                               litryn_vector scratch[2], unsigned char *how)
{
    const paragraph_mark *was = (const paragraph_mark *)previous->marks.data + j;
    bool same = false;
    *how = CHANGED;
    ++b->report.work.counted.compared;
    if (!b->shares)
    {
        PUT(same_signature(previous, was, r, (const paragraph_mark *)r->marks.data + i, scratch,
                           &same));
        *how = same ? SAME_SIGNATURE : CHANGED;
        return LITRYN_OK;
    }
    PUT(same_identity(b, previous, j, i, &scratch[0], &same));
    if (same)
    {
        *how = SAME_IDENTITY;
        return LITRYN_OK;
    }
    if (slot->at != i)
    {
        b->kept = true;
        const litryn_result signed_one = sign_one(b, i, &r->signatures, &slot->mark);
        b->kept = false;
        PUT(signed_one);
        slot->at = i;
    }
    PUT(same_signature(previous, was, r, &slot->mark, scratch, &same));
    *how = same ? SAME_SIGNATURE : CHANGED;
    return LITRYN_OK;
}

typedef litryn_shape_segment segment;

/* Collect the displacement with the proof of equality. Even when the
 * shaping inputs match, suppressed items between adjacent paragraphs
 * can move the two by different amounts. The suffix is paired backwards. */
static litryn_typesetting_view view_of(const litryn_typesetting_result *r);

static litryn_result kept_segment(const builder *b, const litryn_typesetting_result *previous,
                                  size_t old, size_t now, size_t count, bool reverse,
                                  litryn_vector *segments)
{
    const litryn_text_paragraph *input = &b->input.paragraphs[now];
    const litryn_typesetting_view view = view_of(previous);
    const paragraph_mark *ms = previous->marks.data;
    const size_t byte =
        input->logical_start - litryn_typesetting_paragraph_at(&view, old).logical_start;
    const size_t item = input->first_item - ms[old].first_item;
    if (segments->length)
    {
        segment *last = (segment *)segments->data + segments->length - 1;
        if (!last->made && last->byte == byte && last->item == item &&
            (reverse ? old + count == last->from && now + count == last->at
                     : last->from + last->count == old && last->at + last->count == now))
        {
            if (reverse)
            {
                last->from = old;
                last->at = now;
            }
            last->count += count;
            return LITRYN_OK;
        }
    }
    const segment kept = {.from = old, .at = now, .count = count, .byte = byte, .item = item};
    return litryn_vector_append(segments, &kept, 1);
}

/* Only equal pairs are emitted. The gaps between them are exactly the runs to
 * make again. Probes cache the signature of a paragraph at its new position. */
typedef struct pairing
{
    builder *b;
    const litryn_typesetting_result *previous;
    litryn_typesetting_result *result;
    litryn_vector *scratch, *runs, *replaced, *segments;
    size_t made;
    probe *slots;
    size_t front, old, now;
    size_t old_count, now_count;
} pairing;

static litryn_result compare_pair(void *user, size_t old, size_t now,
                                  litryn_typesetting_comparison *out)
{
    pairing *p = user;
    const size_t j = p->front + old;
    const size_t i = p->front + now;
    /* Both end pairs failed in the outer scan. Their marks are already available. */
    out->proof = CHANGED;
    if ((old || now) && (old + 1 != p->old_count || now + 1 != p->now_count))
    {
        PUT(same_pair(p->b, p->previous, j, p->result, i, &p->slots[now], p->scratch, &out->proof));
    }
    const paragraph_mark *before = p->previous->marks.data;
    const paragraph_mark *after = p->result->marks.data;
    out->before = before[j].sample;
    out->after = out->proof     ? out->before
                 : p->b->shares ? p->slots[now].mark.sample
                                : after[i].sample;
    return LITRYN_OK;
}

static litryn_result gap(pairing *p, size_t old, size_t now)
{
    if (old < p->old || now < p->now)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old == p->old && now == p->now)
    {
        return LITRYN_OK;
    }
    const litryn_edit_range change = {p->front + p->old, p->front + old, now - p->now};
    if (change.length)
    {
        const segment fresh = {
            .from = p->made, .at = p->front + p->now, .count = change.length, .made = true};
        PUT(litryn_vector_append(p->segments, &fresh, 1));
        p->made += change.length;
    }
    return litryn_vector_append(p->runs, &change, 1);
}

static litryn_result keep_pair(void *user, size_t old, size_t now, unsigned char proof)
{
    pairing *p = user;
    PUT(gap(p, old, now));
    PUT(kept_segment(p->b, p->previous, p->front + old, p->front + now, 1, false, p->segments));
    if (proof == SAME_SIGNATURE && p->b->shares)
    {
        PUT(litryn_vector_append(p->replaced, &p->slots[now], 1));
    }
    p->old = old + 1;
    p->now = now + 1;
    return LITRYN_OK;
}

/* Keep common ends, align the middle and record each changed interval. Against a store
 * sharing its records a kept paragraph signed to be compared is listed in replaced.
 * Only paragraphs made again need marks in r. */
static litryn_result pair_paragraphs(builder *b, const litryn_typesetting_result *previous,
                                     litryn_typesetting_result *r, litryn_vector *runs,
                                     litryn_vector *replaced, litryn_vector *segments,
                                     litryn_vector scratch[2])
{
    const size_t now = b->input.paragraph_count;
    const size_t was = previous->marks.length;
    const size_t most = was < now ? was : now;
    probe ends[2] = {{.at = SIZE_MAX}, {.at = SIZE_MAX}};
    unsigned char how = SAME_IDENTITY;
    const litryn_typesetting_source *source = &b->request->source;
    /* A reused store can hold another pass or an intervening publication.
     * Only the pass the driver actually took from certifies these ends.
     * Keep extending them by the usual matching rules, including when a
     * repeated paragraph lets the prefix reach into the certified suffix. */
    const bool driven = b->shares && source->stamp && source->from &&
                        source->from == previous->input_stamp && source->prefix <= most &&
                        source->suffix <= most - source->prefix;
    size_t front = driven ? source->prefix : 0;
    if (front)
    {
        PUT(kept_segment(b, previous, 0, 0, front, false, segments));
    }
    while (front < most)
    {
        if (driven && was == now && front == most - source->suffix)
        {
            PUT(kept_segment(b, previous, front, front, source->suffix, false, segments));
            front = most;
            break;
        }
        PUT(same_pair(b, previous, front, r, front, &ends[0], scratch, &how));
        if (how == CHANGED)
        {
            break;
        }
        if (how == SAME_SIGNATURE && b->shares)
        {
            PUT(litryn_vector_append(replaced, &ends[0], 1));
        }
        PUT(kept_segment(b, previous, front, front, 1, false, segments));
        ++front;
    }
    /* The back's kept by signature, last first, listed in `replaced` after the others. The
     * paragraph the front stopped at, met again, is compared as it was signed there. */
    litryn_vector behind = {0};
    PUT(litryn_vector_init(&behind, r->allocator, sizeof(probe), _Alignof(probe)));
    size_t back = driven ? source->suffix : 0;
    if (back > most - front)
    {
        back = most - front;
    }
    litryn_vector suffix = {0};
    litryn_result s = litryn_vector_init(&suffix, r->allocator, sizeof(segment), _Alignof(segment));
    if (s == LITRYN_OK && back)
    {
        s = kept_segment(b, previous, was - back, now - back, back, true, &suffix);
    }
    while (s == LITRYN_OK && back < most - front)
    {
        probe *end = ends[0].at == now - 1 - back ? &ends[0] : &ends[1];
        s = same_pair(b, previous, was - 1 - back, r, now - 1 - back, end, scratch, &how);
        if (s != LITRYN_OK || how == CHANGED)
        {
            break;
        }
        if (how == SAME_SIGNATURE && b->shares)
        {
            s = litryn_vector_append(&behind, end, 1);
        }
        if (s == LITRYN_OK)
        {
            s = kept_segment(b, previous, was - 1 - back, now - 1 - back, 1, true, &suffix);
        }
        ++back;
    }
    const size_t old_count = was - back - front;
    const size_t now_count = now - back - front;
    litryn_vector slots = {0};
    s = s == LITRYN_OK ? litryn_vector_init(&slots, r->allocator, sizeof(probe), _Alignof(probe))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&slots, now_count) : s;
    probe *slot = slots.data;
    for (size_t k = 0; s == LITRYN_OK && k < now_count; ++k)
    {
        const size_t i = front + k;
        slot[k] = ends[0].at == i ? ends[0] : ends[1].at == i ? ends[1] : (probe){.at = SIZE_MAX};
    }
    pairing pairs = {.b = b,
                     .previous = previous,
                     .result = r,
                     .scratch = scratch,
                     .runs = runs,
                     .replaced = replaced,
                     .segments = segments,
                     .slots = slot,
                     .front = front,
                     .old_count = old_count,
                     .now_count = now_count};
    const litryn_typesetting_pairs middle = {.user = &pairs,
                                             .before = old_count,
                                             .after = now_count,
                                             .compare = compare_pair,
                                             .keep = keep_pair};
    if (s == LITRYN_OK)
    {
        s = litryn_typesetting_pair_runs(&middle, r->allocator);
    }
    if (s == LITRYN_OK)
    {
        s = gap(&pairs, old_count, now_count);
    }
    for (size_t k = suffix.length; s == LITRYN_OK && k-- > 0;)
    {
        s = litryn_vector_append(segments, (const segment *)suffix.data + k, 1);
    }
    litryn_vector_destroy(&suffix);
    for (size_t k = behind.length; s == LITRYN_OK && k-- > 0;)
    {
        s = litryn_vector_append(replaced, (const probe *)behind.data + k, 1);
    }
    /* Against a store sharing its records, the marks of the paragraphs made again: each signed
     * while compared holds only a keepable chunk (holdable), and the others are signed now. */
    const litryn_edit_range *run = runs->data;
    size_t moved = 0;
    for (size_t k = 0; s == LITRYN_OK && b->shares && k < runs->length; ++k)
    {
        const size_t first = run[k].start + moved;
        s = litryn_vector_reserve_exact(&r->marks, r->marks.length + run[k].length);
        for (size_t i = first; s == LITRYN_OK && i < first + run[k].length; ++i)
        {
            paragraph_mark mark;
            const probe *x = i >= front && i < now - back ? &slot[i - front] : NULL;
            if (x && x->at == i)
            {
                mark = x->mark;
                if (!mark.keepable)
                {
                    mark.chunk = NULL;
                    mark.simple = false;
                }
            }
            else
            {
                s = sign_one(b, i, &r->signatures, &mark);
            }
            if (s == LITRYN_OK)
            {
                (void)litryn_vector_append(&r->marks, &mark, 1); /* Reserved. */
                litryn_text_chunk_hold(mark.chunk);
            }
        }
        moved += run[k].length - (run[k].end - run[k].start);
    }
    r->retained = r->retained || b->shares;
    litryn_vector_destroy(&behind);
    litryn_vector_destroy(&slots);
    return s;
}

/* A shaping's scalars, graphemes, glyphs and clusters, numbered as it numbered them: the records
 * results read as pieces (litryn_typesetting_piece), shared by reference. One allocation holds
 * the chunk and its four arrays. It also takes ownership of the paragraph vector. */
typedef struct chunk
{
    litryn_allocator allocator;
    size_t references;
    size_t size; /* Of the allocation. */
    litryn_vector paragraphs;
    litryn_typesetting_scalar *scalars;
    litryn_typesetting_grapheme *graphemes;
    litryn_typesetting_glyph *glyphs;
    litryn_typesetting_cluster *clusters;
    bool listed; /* While a join lists the chunks its pieces read. */
} chunk;

/* The largest alignment of the chunk and its records. */
#define LARGER(a, b) ((a) > (b) ? (a) : (b))
#define CHUNK_ALIGN \
    LARGER( \
        LARGER(_Alignof(chunk), _Alignof(litryn_typesetting_scalar)), \
        LARGER(LARGER(_Alignof(litryn_typesetting_grapheme), _Alignof(litryn_typesetting_glyph)), \
               _Alignof(litryn_typesetting_cluster)))

static void chunk_drop(chunk *c)
{
    if (c && !--c->references)
    {
        litryn_vector_destroy(&c->paragraphs);
        litryn_deallocate(c->allocator, c, c->size, CHUNK_ALIGN);
    }
}

void litryn_typesetting_chunk_hold(const void *held)
{
    ++((chunk *)held)->references;
}

void litryn_typesetting_chunk_let_go(const void *held)
{
    chunk_drop((chunk *)held);
}

/* Room for `count` records of `size` bytes aligned to `align`, after `*at` bytes. */
static bool chunk_room(size_t *at, size_t count, size_t size, size_t align, size_t *place)
{
    const size_t start = (*at + align - 1) / align * align;
    if (start < *at || (size && count > (SIZE_MAX - start) / size))
    {
        return false;
    }
    *place = start;
    *at = start + count * size;
    return true;
}

/* A chunk for lengths[k] records of each kind, its records to be written. */
static litryn_result chunk_make(litryn_allocator allocator,
                                const size_t lengths[LITRYN_TYPESETTING_KINDS], chunk **out)
{
    size_t at = sizeof(chunk);
    size_t place[LITRYN_TYPESETTING_KINDS];
    if (!chunk_room(&at, lengths[LITRYN_TYPESETTING_SCALARS], sizeof(litryn_typesetting_scalar),
                    _Alignof(litryn_typesetting_scalar), &place[LITRYN_TYPESETTING_SCALARS]) ||
        !chunk_room(&at, lengths[LITRYN_TYPESETTING_GRAPHEMES], sizeof(litryn_typesetting_grapheme),
                    _Alignof(litryn_typesetting_grapheme), &place[LITRYN_TYPESETTING_GRAPHEMES]) ||
        !chunk_room(&at, lengths[LITRYN_TYPESETTING_GLYPHS], sizeof(litryn_typesetting_glyph),
                    _Alignof(litryn_typesetting_glyph), &place[LITRYN_TYPESETTING_GLYPHS]) ||
        !chunk_room(&at, lengths[LITRYN_TYPESETTING_CLUSTERS], sizeof(litryn_typesetting_cluster),
                    _Alignof(litryn_typesetting_cluster), &place[LITRYN_TYPESETTING_CLUSTERS]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *block = NULL;
    PUT(litryn_allocate(allocator, at, CHUNK_ALIGN, &block));
    unsigned char *bytes = block;
    chunk *c = block;
    *c = (chunk){
        .allocator = allocator,
        .references = 1,
        .size = at,
        .scalars = (litryn_typesetting_scalar *)(void *)(bytes + place[LITRYN_TYPESETTING_SCALARS]),
        .graphemes =
            (litryn_typesetting_grapheme *)(void *)(bytes + place[LITRYN_TYPESETTING_GRAPHEMES]),
        .glyphs = (litryn_typesetting_glyph *)(void *)(bytes + place[LITRYN_TYPESETTING_GLYPHS]),
        .clusters =
            (litryn_typesetting_cluster *)(void *)(bytes + place[LITRYN_TYPESETTING_CLUSTERS])};
    *out = c;
    return LITRYN_OK;
}

static litryn_typesetting_piece piece_of(const chunk *c, size_t paragraph, size_t paragraph_end)
{
    return (litryn_typesetting_piece){.scalars = c->scalars,
                                      .graphemes = c->graphemes,
                                      .glyphs = c->glyphs,
                                      .clusters = c->clusters,
                                      .chunk = c,
                                      .paragraph = paragraph,
                                      .paragraph_end = paragraph_end};
}

static litryn_typesetting_view view_of(const litryn_typesetting_result *r)
{
    return (litryn_typesetting_view){
        .itemization = r->itemization,
        .paragraph_count = r->paragraph_count,
        .run_count = r->run_count,
        .has_caps = r->has_caps,
        .first_styled = r->first_styled,
        .scalar_count = r->total[LITRYN_TYPESETTING_SCALARS],
        .grapheme_count = r->total[LITRYN_TYPESETTING_GRAPHEMES],
        .glyph_count = r->total[LITRYN_TYPESETTING_GLYPHS],
        .cluster_count = r->total[LITRYN_TYPESETTING_CLUSTERS],
        .pieces = r->pieces.data,
        .piece_count = r->pieces.length,
        .index = {r->index[0].data, r->index[1].data, r->index[2].data, r->index[3].data},
        .tab_lists = &r->tab_lists};
}

/* Record counts before paragraph `at` (runs, and so glyphs and clusters, are in paragraph
 * order), of paragraphs and runs with these totals. Index deltas between results are applied
 * modulo the field width: every final value is within the 32 bits checked. */
typedef litryn_shape_counts counts;

static counts before(const litryn_typesetting_result *r, size_t at)
{
    const litryn_typesetting_view v = view_of(r);
    counts c;
    if (at < v.paragraph_count)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&v, at);
        c = (counts){p.first_scalar, p.first_grapheme, p.first_run, 0, 0};
    }
    else
    {
        c = (counts){v.scalar_count, v.grapheme_count, v.run_count, 0, 0};
    }
    if (c.run < v.run_count)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&v, c.run);
        c.glyph = run.first_glyph;
        c.cluster = run.first_cluster;
    }
    else
    {
        c.glyph = v.glyph_count;
        c.cluster = v.cluster_count;
    }
    return c;
}

/* Past this many pieces a result keeps an index of them (litryn_typesetting_view.index); with
 * fewer, a record's piece is found by a search as short. */
#define INDEXED_PIECES 8u

static void index_destroy(litryn_vector index[LITRYN_TYPESETTING_KINDS])
{
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        litryn_vector_destroy(&index[k]);
    }
}

/* The index of `count` pieces holding `total` records of each kind: for each block, the last
 * piece starting at or before its first record. */
static litryn_result index_make(litryn_allocator allocator, const litryn_typesetting_piece *p,
                                size_t count, const size_t total[LITRYN_TYPESETTING_KINDS],
                                litryn_vector index[LITRYN_TYPESETTING_KINDS])
{
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        index[k] = (litryn_vector){0};
    }
    for (unsigned k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        const size_t blocks = total[k] / LITRYN_TYPESETTING_BLOCK + 1;
        litryn_result s =
            litryn_vector_init(&index[k], allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
        s = s == LITRYN_OK ? litryn_vector_reserve_exact(&index[k], blocks) : s;
        if (s != LITRYN_OK)
        {
            index_destroy(index);
            return s;
        }
        litryn_u32 *to = index[k].data;
        size_t at = 0;
        for (size_t j = 0; j < blocks; ++j)
        {
            const size_t first = j * LITRYN_TYPESETTING_BLOCK;
            while (at + 1 < count && p[at + 1].first[k] <= first)
            {
                ++at;
            }
            to[j] = (litryn_u32)at;
        }
        index[k].length = blocks;
    }
    return LITRYN_OK;
}

/* The records shaped become one chunk, which the result's one piece reads; the vectors they were
 * shaped into are freed. A later shaping keeps the paragraphs it does not change as pieces of this
 * chunk and puts those it shapes in a chunk of their own (litryn_typesetting_shape): none of its
 * records is ever copied again, so whatever holds a chunk holds the records shaped with it. */
static litryn_result publish(litryn_typesetting_result *r)
{
    PUT(litryn_vector_reserve_exact(&r->pieces, 1));
    PUT(litryn_vector_reserve_exact(&r->chunks, 1));
    litryn_vector *shaped[] = {&r->scalars, &r->graphemes, &r->glyphs, &r->clusters};
    const size_t lengths[] = {r->scalars.length, r->graphemes.length, r->glyphs.length,
                              r->clusters.length};
    chunk *c = NULL;
    PUT(chunk_make(r->allocator, lengths, &c));
    litryn_shape_run_block *records = NULL;
    r->run_count = r->runs.length;
    const litryn_result status = litryn_shape_take_runs(&r->runs, &records);
    if (status != LITRYN_OK)
    {
        chunk_drop(c);
        return status;
    }
    void *const to[] = {c->scalars, c->graphemes, c->glyphs, c->clusters};
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        if (lengths[k])
        {
            memcpy(to[k], shaped[k]->data, lengths[k] * shaped[k]->element_size);
        }
        r->total[k] = lengths[k];
        litryn_vector_destroy(shaped[k]);
        *shaped[k] = (litryn_vector){0};
    }
    c->paragraphs = r->paragraphs;
    r->paragraphs = (litryn_vector){0};
    r->paragraph_count = c->paragraphs.length;
    litryn_typesetting_piece piece = piece_of(c, 0, r->paragraph_count);
    piece.run_block = records;
    piece.paragraphs = c->paragraphs.data;
    piece.first_styled = r->first_styled;
    PUT(litryn_vector_append(&r->chunks, &c, 1)); /* Reserved: cannot fail. */
    PUT(litryn_vector_append(&r->pieces, &piece, 1));
    index_destroy(r->index); /* One piece: a record's is found without one. */
    return LITRYN_OK;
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
            const litryn_typography_context *own = litryn_typography_context_at(
                b->input.typography,
                litryn_text_item_at(&b->input, &b->key_item_at, found.item + item).context);
            const litryn_typography_context *scope =
                own ? litryn_typography_context_at(b->input.typography, own->paragraph_scope)
                    : NULL;
            const size_t style = scope ? scope->paragraph_defaults->drop_cap_context : 0;
            const litryn_typography_context *cap =
                style ? litryn_typography_context_at(b->input.typography, style - 1) : NULL;
            if (!scope || (style && !cap))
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
            litryn_typesetting_capitals(&run.record->key))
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

/* Room in `v` for `count` elements, and a little more when it grows, as its count grows by a few
 * at a time. */
static litryn_result room(litryn_vector *v, size_t count)
{
    return count <= v->capacity
               ? LITRYN_OK
               : litryn_vector_reserve_exact(v, count > SIZE_MAX - count / 64 ? count
                                                                              : count + count / 64);
}

/* Blocks of elements of `size` bytes in `base`, in order and apart where they are and where they
 * go, each's `count` moved from `from` to `at`: those moving back first in order, then those
 * moving on last first, so that none is written over before it is read. */
typedef struct block
{
    size_t from, at, count;
} block;

static size_t move_blocks(void *base, size_t size, const block *blocks, size_t n)
{
    unsigned char *p = base;
    size_t moved = 0;
    for (size_t k = 0; k < n; ++k)
    {
        if (blocks[k].at < blocks[k].from && blocks[k].count)
        {
            memmove(p + blocks[k].at * size, p + blocks[k].from * size, blocks[k].count * size);
            moved += blocks[k].count;
        }
    }
    for (size_t k = n; k-- > 0;)
    {
        if (blocks[k].at > blocks[k].from && blocks[k].count)
        {
            memmove(p + blocks[k].at * size, p + blocks[k].from * size, blocks[k].count * size);
            moved += blocks[k].count;
        }
    }
    return moved;
}

/* Room in `previous` for its marks and signatures with `made`'s added (splice_marks). */
static litryn_result marks_room(litryn_typesetting_result *previous,
                                const litryn_typesetting_result *made, size_t now)
{
    if (made->signatures.length > SIZE_MAX - previous->signatures.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    PUT(room(&previous->marks, now > previous->marks.length ? now : previous->marks.length));
    return room(&previous->signatures, previous->signatures.length + made->signatures.length);
}

/* `previous`'s marks of its paragraphs kept moved where the segments put them, those of each run
 * made again replaced by `made`'s, and those `replaced` lists replaced by theirs: the marks put
 * in hold their chunks and those taken out let theirs go. `made`'s bytes are added to its own;
 * the bytes of the marks taken out are no mark's (garbage) until compact. Room is made
 * (marks_room) and `blocks` has a block per segment: nothing fails. Returns the marks moved or
 * renumbered. */
static size_t splice_marks(const builder *b, litryn_typesetting_result *previous,
                           litryn_typesetting_result *made, const litryn_vector *replaced,
                           const litryn_vector *runs, const litryn_vector *segments, block *blocks)
{
    paragraph_mark *marks = previous->marks.data;
    const size_t now = b->input.paragraph_count;
    const size_t base = previous->signatures.length;
    if (made->signatures.length)
    {
        memcpy((unsigned char *)previous->signatures.data + base, made->signatures.data,
               made->signatures.length);
    }
    previous->signatures.length = base + made->signatures.length;
    const litryn_edit_range *run = runs->data;
    for (size_t k = 0; k < runs->length; ++k)
    {
        for (size_t i = run[k].start; i < run[k].end; ++i)
        {
            previous->garbage += marks[i].end - marks[i].start;
            litryn_text_chunk_drop(marks[i].chunk);
        }
    }
    const segment *g = segments->data;
    size_t n = 0;
    for (size_t k = 0; k < segments->length; ++k)
    {
        if (!g[k].made)
        {
            blocks[n++] = (block){g[k].from, g[k].at, g[k].count};
        }
    }
    size_t copied = move_blocks(marks, sizeof(*marks), blocks, n);
    const paragraph_mark *fresh = made->marks.data;
    for (size_t k = 0; k < segments->length; ++k)
    {
        if (g[k].made)
        {
            memcpy(marks + g[k].at, fresh + g[k].from, g[k].count * sizeof(*marks));
            for (size_t i = g[k].at; i < g[k].at + g[k].count; ++i)
            {
                marks[i].start += base;
                marks[i].end += base;
                marks[i].form = marks[i].form == SIZE_MAX ? SIZE_MAX : marks[i].form + base;
            }
        }
        else if (g[k].item)
        {
            /* Past a run its items may have moved. */
            for (size_t i = g[k].at; i < g[k].at + g[k].count; ++i)
            {
                marks[i].first_item += g[k].item;
            }
            copied += g[k].count;
        }
    }
    made->marks.length = 0; /* Their chunks are held by `previous` now. */
    previous->marks.length = now;
    const probe *x = replaced->data;
    for (size_t k = 0; k < replaced->length; ++k)
    {
        paragraph_mark *to = &marks[x[k].at];
        previous->garbage += to->end - to->start;
        litryn_text_chunk_drop(to->chunk);
        *to = x[k].mark;
        to->start += base;
        to->end += base;
        to->form = to->form == SIZE_MAX ? SIZE_MAX : to->form + base;
        litryn_text_chunk_hold(to->chunk);
    }
    return copied;
}

/* Room in `fresh` for `previous`'s signatures' bytes that a mark will have once splice_marks has
 * put `made`'s and `replaced` in, when the bytes no mark has will then be more than half of them:
 * compact moves them there. `fresh` is left empty otherwise. */
static litryn_result compact_room(const litryn_typesetting_result *previous,
                                  const litryn_typesetting_result *made,
                                  const litryn_vector *replaced, const litryn_vector *runs,
                                  litryn_vector *fresh)
{
    const paragraph_mark *marks = previous->marks.data;
    size_t garbage = previous->garbage;
    const litryn_edit_range *run = runs->data;
    for (size_t k = 0; k < runs->length; ++k)
    {
        for (size_t i = run[k].start; i < run[k].end; ++i)
        {
            garbage += marks[i].end - marks[i].start;
        }
    }
    /* A replaced mark's paragraph, numbered as `previous` numbers it: they are listed in order. */
    litryn_edit_walk walk = litryn_edit_walk_of(runs->data, runs->length);
    const probe *x = replaced->data;
    for (size_t k = 0; k < replaced->length; ++k)
    {
        const size_t j = litryn_edit_walk_from(&walk, x[k].at);
        if (j >= previous->marks.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        garbage += marks[j].end - marks[j].start;
    }
    const size_t length = previous->signatures.length + made->signatures.length;
    if (garbage <= length / 2)
    {
        return LITRYN_OK;
    }
    PUT(litryn_vector_init(fresh, previous->allocator, 1, 1));
    return litryn_vector_reserve_exact(fresh, length - garbage);
}

/* Its signatures' bytes moved to `fresh`, made room for by compact_room, without those no mark
 * has; nothing when compact_room made none. */
static void compact(litryn_typesetting_result *r, litryn_vector *fresh)
{
    if (fresh->element_size == 0)
    {
        return;
    }
    paragraph_mark *marks = r->marks.data;
    for (size_t i = 0; i < r->marks.length; ++i)
    {
        const size_t length = marks[i].end - marks[i].start;
        if (length)
        {
            memcpy((unsigned char *)fresh->data + fresh->length,
                   (const unsigned char *)r->signatures.data + marks[i].start, length);
        }
        const size_t moved = fresh->length - marks[i].start;
        marks[i].start = fresh->length;
        marks[i].end = fresh->length + length;
        marks[i].form = marks[i].form == SIZE_MAX ? SIZE_MAX : marks[i].form + moved;
        fresh->length += length;
    }
    litryn_vector_destroy(&r->signatures);
    r->signatures = *fresh;
    *fresh = (litryn_vector){0};
    r->garbage = 0;
}

/* Counts a with c added, or taken away, modular. */
static counts counts_add(counts a, counts c)
{
    return (counts){a.scalar + c.scalar, a.grapheme + c.grapheme, a.run + c.run, a.glyph + c.glyph,
                    a.cluster + c.cluster};
}

static counts counts_less(counts a, counts c)
{
    return (counts){a.scalar - c.scalar, a.grapheme - c.grapheme, a.run - c.run, a.glyph - c.glyph,
                    a.cluster - c.cluster};
}

/* Intersect shaped runs and paragraphs with the segments, retaining
 * whole blocks. Until commitment all old and newly shaped blocks are
 * borrowed. A failed join leaves the previous result unchanged. */
static litryn_result join(builder *b, litryn_typesetting_result *old,
                          const litryn_typesetting_result *middle, const litryn_vector *segments)
{
    const size_t now = b->input.paragraph_count;
    segment *g = segments->data;
    const size_t n = segments->length;
    /* Per segment its records' counts before it where they are read, after it there, and before
     * it now. */
    litryn_vector numbers = {0};
    litryn_vector pieces = {0};
    litryn_vector chunks = {0};
    litryn_vector keys = {0};
    litryn_shape_run_block *rekeyed = NULL;
    litryn_vector index[LITRYN_TYPESETTING_KINDS] = {{0}};
    litryn_result s =
        litryn_vector_init(&numbers, old->allocator, sizeof(counts), _Alignof(counts));
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&numbers, 3 * n + 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&numbers);
        return s;
    }
    counts *read = numbers.data;
    counts *read_end = read + n;
    counts *at = read + 2 * n;
    counts total = {0};
    size_t kept_runs = 0;
    for (size_t k = 0; k < n; ++k)
    {
        const litryn_typesetting_result *from = g[k].made ? middle : old;
        read[k] = before(from, g[k].from);
        read_end[k] = before(from, g[k].from + g[k].count);
        at[k] = total;
        total = counts_add(total, counts_less(read_end[k], read[k]));
        kept_runs += g[k].made ? 0 : read_end[k].run - read[k].run;
    }
    const size_t lengths[] = {total.scalar, total.grapheme, total.run, total.glyph, total.cluster};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        if (lengths[i] >= UINT32_MAX)
        {
            s = LITRYN_ERROR_LIMIT;
        }
    }
    /* A kept run's key names strings by offset (litryn_typesetting_key): where this store holds
     * the strings the old one did, at the same offsets, they name the same bytes. */
    const bool same_strings = b->same_strings;
    s = s == LITRYN_OK
            ? litryn_vector_init(&pieces, old->allocator, sizeof(litryn_typesetting_piece),
                                 _Alignof(litryn_typesetting_piece))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&chunks, old->allocator, sizeof(chunk *), _Alignof(chunk *))
            : s;
    s = s == LITRYN_OK ? litryn_vector_init(&keys, old->allocator, sizeof(litryn_typesetting_run),
                                            _Alignof(litryn_typesetting_run))
                       : s;
    if (s == LITRYN_OK && !same_strings && kept_runs)
    {
        /* Every kept run's key read again, each run's first scalar's: its strings moved. */
        const litryn_typesetting_view seen = view_of(old);
        s = litryn_vector_reserve_exact(&keys, kept_runs);
        for (size_t k = 0; s == LITRYN_OK && k < n; ++k)
        {
            for (size_t i = g[k].from; !g[k].made && s == LITRYN_OK && i < g[k].from + g[k].count;
                 ++i)
            {
                s = rekey(b, &seen, i, g[k].item,
                          (litryn_typesetting_run *)keys.data + keys.length);
                keys.length += litryn_typesetting_paragraph_at(&seen, i).run_count;
            }
        }
    }
    s = s == LITRYN_OK ? litryn_shape_take_runs(&keys, &rekeyed) : s;
    litryn_vector_destroy(&keys);
    /* The two sources of the segments are each in order. */
    size_t key_start = 0;
    size_t kept = old->first_styled;
    size_t made_at = middle->first_styled;
    for (size_t k = 0; s == LITRYN_OK && k < n; ++k)
    {
        const litryn_typesetting_view v = view_of(g[k].made ? middle : old);
        s = litryn_shape_add_pieces(&pieces, &v, &g[k], g[k].made ? &made_at : &kept, at[k],
                                    counts_less(at[k], read[k]), rekeyed, key_start,
                                    &b->report.work.counted);
        key_start += g[k].made ? 0 : read_end[k].run - read[k].run;
    }
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&chunks, pieces.length) : s;
    s = s == LITRYN_OK && pieces.length > INDEXED_PIECES
            ? index_make(old->allocator, pieces.data, pieces.length,
                         (const size_t[]){lengths[0], lengths[1], lengths[3], lengths[4]}, index)
            : s;
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&numbers);
        litryn_vector_destroy(&pieces);
        litryn_vector_destroy(&chunks);
        litryn_shape_drop_runs(rekeyed);
        index_destroy(index);
        return s;
    }
    /* Nothing fails from here. */
    old->paragraph_count = now;
    old->run_count = lengths[2];
    old->first_styled = SIZE_MAX;
    old->has_caps = false;
    for (size_t k = 0; k < n; ++k)
    {
        old->has_caps |= g[k].has_caps;
    }
    if (rekeyed)
    {
        b->report.work.counted.copied += kept_runs;
    }
    litryn_vector_destroy(&numbers);
    /* The chunks the pieces read are held, the old ones dropped. */
    litryn_typesetting_piece *ps = pieces.data;
    for (size_t i = 0; i < pieces.length; ++i)
    {
        if (old->first_styled == SIZE_MAX)
        {
            old->first_styled = ps[i].first_styled;
        }
        if (ps[i].run_block)
        {
            ++ps[i].run_block->references;
        }
        chunk *c = (chunk *)ps[i].chunk;
        if (!c->listed)
        {
            c->listed = true;
            ++c->references;
            (void)litryn_vector_append(&chunks, &c, 1);
        }
    }
    chunk **held = chunks.data;
    for (size_t i = 0; i < chunks.length; ++i)
    {
        held[i]->listed = false;
    }
    chunk **dropped = old->chunks.data;
    for (size_t i = 0; i < old->chunks.length; ++i)
    {
        chunk_drop(dropped[i]);
    }
    litryn_shape_drop_runs(rekeyed);
    litryn_shape_drop_pieces(&old->pieces);
    litryn_vector_destroy(&old->chunks);
    old->pieces = pieces;
    old->chunks = chunks;
    index_destroy(old->index);
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        old->index[k] = index[k];
    }
    old->total[LITRYN_TYPESETTING_SCALARS] = lengths[0];
    old->total[LITRYN_TYPESETTING_GRAPHEMES] = lengths[1];
    old->total[LITRYN_TYPESETTING_GLYPHS] = lengths[3];
    old->total[LITRYN_TYPESETTING_CLUSTERS] = lengths[4];
    old->itemization = b->request->itemization;
    return LITRYN_OK;
}

void litryn_typesetting_rebind(litryn_typesetting_result *r,
                               const litryn_text_itemization *itemization)
{
    if (r && itemization)
    {
        r->itemization = itemization;
        r->input_stamp = 0; /* Equivalent content need not share the driver's records. */
    }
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
        .first_styled = SIZE_MAX,
        .generation = q->first_generation > after ? q->first_generation : after};
    const size_t sizes[] = {sizeof(litryn_typesetting_paragraph),
                            sizeof(litryn_typesetting_scalar),
                            sizeof(litryn_typesetting_grapheme),
                            sizeof(litryn_typesetting_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_typesetting_cluster),
                            1,
                            sizeof(paragraph_mark),
                            sizeof(litryn_typesetting_piece),
                            sizeof(chunk *)};
    const size_t aligns[] = {_Alignof(litryn_typesetting_paragraph),
                             _Alignof(litryn_typesetting_scalar),
                             _Alignof(litryn_typesetting_grapheme),
                             _Alignof(litryn_typesetting_run),
                             _Alignof(litryn_typesetting_glyph),
                             _Alignof(litryn_typesetting_cluster),
                             1,
                             _Alignof(paragraph_mark),
                             _Alignof(litryn_typesetting_piece),
                             _Alignof(chunk *)};
    litryn_vector *vectors[] = {&result->paragraphs, &result->scalars, &result->graphemes,
                                &result->runs,       &result->glyphs,  &result->clusters,
                                &result->signatures, &result->marks,   &result->pieces,
                                &result->chunks};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], aligns[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->environment, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->strings, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->changes, allocator, sizeof(litryn_edit_range),
                                    _Alignof(litryn_edit_range));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_tab_table_init(&result->tab_lists, allocator);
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
         !same_allocator(previous->allocator, allocator) ||
         previous->environment.length != request->environment_length ||
         (request->environment_length &&
          memcmp(previous->environment.data, request->environment, request->environment_length))))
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
        status = litryn_shape_joined_init(&b.joined, allocator);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.output.wire, allocator, sizeof(litryn_typesetting_shaper_glyph),
                               _Alignof(litryn_typesetting_shaper_glyph));
    }
    const litryn_typography_store *store = litryn_typography_store_of(input.typography);
    const size_t now = input.paragraph_count;
    litryn_vector scratch[2] = {{0}, {0}};
    litryn_vector replaced = {0};
    litryn_vector runs = {0};
    litryn_vector segments = {0};
    litryn_vector blocks = {0};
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
        status = status == LITRYN_OK
                     ? litryn_vector_init(&segments, allocator, sizeof(segment), _Alignof(segment))
                     : status;
        status = status == LITRYN_OK
                     ? litryn_vector_init(&blocks, allocator, sizeof(block), _Alignof(block))
                     : status;
    }
    /* The store's identity, which the result will hold: the one `given` holds moves to it when
     * nothing else holds that, so a shaping whose result goes unused leaves no more behind. */
    litryn_typography_identity *spare = NULL;
    if (status == LITRYN_OK && request->retain && store)
    {
        status = litryn_typography_identity_reserve(allocator, store, given ? given->store : NULL,
                                                    &spare);
    }
    /* Against a store sharing the records of the one `previous` was signed against, whose
     * identity it holds (litryn_typography_identity_shares), a paragraph of the same chunk, place
     * and contexts' records keeps its signature unsigned (same_identity): only the paragraphs
     * shaped and the kept ones not kept so are signed, and the marks of the others stay where
     * they are. Against another store every paragraph is signed. */
    const bool by_identity = previous && litryn_typography_identity_shares(previous->store, store);
    /* The strings `previous` holds are this store's only if it is the same store. */
    const bool same_store =
        by_identity && previous->store == litryn_typography_store_identity(store);
    b.shares = by_identity;
    b.contexts = store ? litryn_typography_store_contexts(store, &b.context_count) : NULL;
    context_memo memo = {.allocator = allocator};
    b.memo = &memo;
    if (status == LITRYN_OK && request->retain)
    {
        status = litryn_vector_init(&memo.bytes, allocator, 1, 1);
    }
    if (status == LITRYN_OK && request->retain && previous && !by_identity)
    {
        /* About the last signatures' size, so signing does not grow them by copying. */
        const size_t last = previous->signatures.length - previous->garbage;
        status = litryn_vector_reserve_exact(&result->signatures,
                                             last > SIZE_MAX - last / 64 ? last : last + last / 64);
    }
    if (status == LITRYN_OK && request->retain && !by_identity)
    {
        status = sign_range(&b, result, 0, now);
        /* Signed whole, they are kept as they are while later shapings keep them by identity: no
         * more room than they need, which the estimate above may exceed (a chunk kept now is no
         * longer signed among the bytes). */
        const litryn_vector *v = &result->signatures;
        if (status == LITRYN_OK && v->capacity - v->length > v->length / 32)
        {
            status = litryn_vector_shrink_exact(&result->signatures);
        }
    }
    /* The paragraphs kept, and the runs made again between them. */
    if (status == LITRYN_OK && previous)
    {
        status = pair_paragraphs(&b, previous, result, &runs, &replaced, &segments, scratch);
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
                                         store, previous->strings.data, previous->strings.length);
        if (b.same_strings)
        {
            prior = view_of(previous);
            b.prior = &prior;
        }
    }
    if (status == LITRYN_OK && previous && made == now)
    {
        previous = NULL; /* Nothing kept. */
    }
    if (status == LITRYN_OK && request->retain && !same_store)
    {
        /* Its store's strings, unless those `previous` keeps are of the same store. */
        status = litryn_typography_store_strings(store, &result->strings);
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
    /* A middle joining `previous` names its lists: a failure only adds lists none names. */
    b.tab_lists = previous ? &previous->tab_lists : &result->tab_lists;
    if (status == LITRYN_OK && !previous)
    {
        status = shape_range(&b, 0, now, prior.paragraph_count == now ? 0 : SIZE_MAX);
    }
    /* Each run made again, its marks the result's in order against a store sharing its records. */
    size_t moved = 0;
    size_t shaped = 0;
    for (size_t k = 0; status == LITRYN_OK && previous && k < runs.length; ++k)
    {
        const size_t first = run[k].start + moved;
        b.signed_from = by_identity ? first - shaped : 0;
        status = shape_range(&b, first, first + run[k].length,
                             run[k].length == run[k].end - run[k].start ? run[k].start : SIZE_MAX);
        shaped += run[k].length;
        moved += run[k].length - (run[k].end - run[k].start);
    }
    litryn_vector_destroy(&b.codepoints);
    litryn_vector_destroy(&b.output.wire);
    litryn_shape_joined_destroy(&b.joined);
    litryn_math_layout_destroy(&b.math);
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED)
    {
        status = publish(result);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED && previous)
    {
        /* The middle joins the kept paragraphs; the new signatures replace the old. */
        b.report.work.kept_paragraphs = now - made;
        b.report.was = previous->paragraph_count;
        b.report.previous_generation = previous->generation;
        /* Against a store sharing its records the marks kept stay, others replaced; against
         * another every mark is replaced. */
        litryn_vector fresh = {0};
        status = litryn_vector_reserve_exact(&blocks, segments.length ? segments.length : 1);
        status = status == LITRYN_OK && by_identity ? marks_room(previous, result, now) : status;
        status = status == LITRYN_OK && by_identity
                     ? compact_room(previous, result, &replaced, &runs, &fresh)
                     : status;
        status = status == LITRYN_OK ? join(&b, previous, result, &segments) : status;
        if (status == LITRYN_OK && by_identity)
        {
            b.report.work.counted.copied +=
                splice_marks(&b, previous, result, &replaced, &runs, &segments, blocks.data);
            compact(previous, &fresh);
        }
        else if (status == LITRYN_OK)
        {
            litryn_vector swap = previous->signatures;
            previous->signatures = result->signatures;
            result->signatures = swap;
            swap = previous->marks;
            previous->marks = result->marks;
            result->marks = swap;
            previous->garbage = 0;
        }
        if (status == LITRYN_OK)
        {
            /* The runs are the patched result's, stated by the report. */
            const litryn_vector swap = previous->changes;
            previous->changes = runs;
            runs = swap;
            b.report.changes = previous->changes.data;
            b.report.change_count = previous->changes.length;
        }
        litryn_vector_destroy(&fresh);
        if (status == LITRYN_OK)
        {
            if (!same_store)
            {
                const litryn_vector swap = previous->strings;
                previous->strings = result->strings;
                result->strings = swap;
            }
            litryn_typesetting_destroy(result);
            result = previous;
            ++result->generation;
        }
    }
    litryn_vector_destroy(&replaced);
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&segments);
    litryn_vector_destroy(&blocks);
    if (status == LITRYN_OK && b.report.outcome == LITRYN_TYPESETTING_SHAPED && request->retain &&
        store)
    {
        const litryn_typography_identity *own = given ? given->store : NULL;
        if (given)
        {
            given->store = NULL;
        }
        result->input_stamp = request->source.stamp;
        result->store = litryn_typography_identity_take(allocator, store, own, spare);
        spare = NULL;
    }
    litryn_typography_identity_drop(spare);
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
    litryn_tab_table_destroy(&result->tab_lists);
    litryn_vector_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->scalars);
    litryn_vector_destroy(&result->graphemes);
    litryn_vector_destroy(&result->runs);
    litryn_vector_destroy(&result->glyphs);
    litryn_vector_destroy(&result->clusters);
    chunk **chunks = result->chunks.data;
    for (size_t i = 0; i < result->chunks.length; ++i)
    {
        chunk_drop(chunks[i]);
    }
    litryn_vector_destroy(&result->chunks);
    litryn_shape_drop_pieces(&result->pieces);
    index_destroy(result->index);
    litryn_vector_destroy(&result->signatures);
    const paragraph_mark *marks = result->marks.data;
    for (size_t i = 0; i < result->marks.length; ++i)
    {
        litryn_text_chunk_drop(marks[i].chunk);
    }
    litryn_vector_destroy(&result->marks);
    litryn_vector_destroy(&result->environment);
    litryn_vector_destroy(&result->strings);
    litryn_vector_destroy(&result->changes);
    litryn_typography_identity_drop(result->store);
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

/* A cut may shorten a group without changing the setup it describes.
 * Verify the facts independently against every run the group covers. */
static bool groups_valid(const litryn_typesetting_view *view)
{
    for (size_t i = 0; i < view->run_count;)
    {
        const litryn_typesetting_run_group group = litryn_typesetting_group_at(view, i);
        if (group.past <= i || group.past > view->run_count)
        {
            return false;
        }
        for (; i < group.past; ++i)
        {
            const litryn_typesetting_run *record = litryn_typesetting_run_at(view, i).record;
            const bool tracked = record->key.tracking.numerator != 0;
            if (group.face.value != record->face.value || group.tracked != tracked ||
                group.negative != (tracked && record->key.tracking.negative))
            {
                return false;
            }
        }
    }
    return true;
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
    if (!groups_valid(&va) || !groups_valid(&vc) || va.first_styled != vc.first_styled ||
        va.has_caps != vc.has_caps || va.paragraph_count != vc.paragraph_count ||
        va.scalar_count != vc.scalar_count || va.grapheme_count != vc.grapheme_count ||
        va.run_count != vc.run_count || va.glyph_count != vc.glyph_count ||
        va.cluster_count != vc.cluster_count)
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
            x->base_level != y->base_level || x->first_scalar != y->first_scalar ||
            x->scalar_count != y->scalar_count || x->first_grapheme != y->first_grapheme ||
            x->grapheme_count != y->grapheme_count || x->first_run != y->first_run ||
            x->run_count != y->run_count || x->first_line != y->first_line ||
            x->first_line_probe != y->first_line_probe || x->has_cap != y->has_cap ||
            x->regional != y->regional ||
            ((x->has_cap || x->regional || x->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE) &&
             litryn_typesetting_next_styled(&va, i) != litryn_typesetting_next_styled(&vc, i)))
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
            !script_equal(x->script, y->script))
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
            x->logical_length != y->logical_length || xv.context_start != yv.context_start ||
            x->context_length != y->context_length || !key_same(&x->key, &y->key) ||
            x->face.value != y->face.value || x->level != y->level ||
            x->direction != y->direction || !script_equal(x->script, y->script) ||
            x->units_per_em != y->units_per_em || x->capabilities != y->capabilities ||
            xv.first_glyph != yv.first_glyph || x->glyph_count != y->glyph_count ||
            xv.first_cluster != yv.first_cluster || x->cluster_count != y->cluster_count ||
            x->drop_cap != y->drop_cap || x->cap_text_face.value != y->cap_text_face.value ||
            x->cap_text_units_per_em != y->cap_text_units_per_em ||
            !key_same(&(litryn_typesetting_key){.size = x->cap_text_size},
                      &(litryn_typesetting_key){.size = y->cap_text_size}) ||
            x->object != y->object || x->math != y->math || x->object_margin != y->object_margin ||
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
            x->math_gap != y->math_gap || x->math_penalty != y->math_penalty ||
            x->joins_next != y->joins_next)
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

litryn_result litryn_typesetting_line_script(const litryn_u32 *scalars, size_t count,
                                             litryn_typesetting_script *out, bool *single)
{
    if ((count && !scalars) || !out || !single)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *single = false;
    *out = (litryn_typesetting_script){{'Z', 'y', 'y', 'y'}};
    if (!count)
    {
        *single = true;
        return LITRYN_OK;
    }
    if (count > UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    SBCodepointSequence sequence = {.stringEncoding = SBStringEncodingUTF32,
                                    .stringBuffer = (void *)scalars,
                                    .stringLength = (SBUInteger)count};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
    if (algorithm == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    bool ltr = true;
    const SBBidiType *types = SBAlgorithmGetBidiTypesPtr(algorithm);
    for (size_t i = 0; i < count && ltr; ++i)
    {
        ltr = types[i] != SBBidiTypeB;
    }
    SBParagraphRef paragraph =
        ltr ? SBAlgorithmCreateParagraph(algorithm, 0, (SBUInteger)count, 0) : NULL;
    if (ltr && paragraph == NULL)
    {
        SBAlgorithmRelease(algorithm);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (paragraph)
    {
        const SBLevel *levels = SBParagraphGetLevelsPtr(paragraph);
        ltr = SBParagraphGetLength(paragraph) == count;
        for (size_t i = 0; i < count && ltr; ++i)
        {
            ltr = levels[i] == 0;
        }
        SBParagraphRelease(paragraph);
    }
    SBAlgorithmRelease(algorithm);
    if (!ltr)
    {
        return LITRYN_OK;
    }
    SBScriptLocatorRef locator = SBScriptLocatorCreate();
    if (locator == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    SBScriptLocatorLoadCodepoints(locator, &sequence);
    size_t runs = 0;
    while (SBScriptLocatorMoveNext(locator))
    {
        const uint32_t tag = SBScriptGetUnicodeTag(SBScriptLocatorGetAgent(locator)->script);
        *out = (litryn_typesetting_script){{(unsigned char)(tag >> 24), (unsigned char)(tag >> 16),
                                            (unsigned char)(tag >> 8), (unsigned char)tag}};
        ++runs;
    }
    SBScriptLocatorRelease(locator);
    *single = runs == 1;
    return LITRYN_OK;
}
