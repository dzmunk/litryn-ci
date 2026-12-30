#include "typesetting_analysis.h"
#include "utf8.h"

#include <SheenBidi/SBAlgorithm.h>
#include <SheenBidi/SBCodepoint.h>
#include <SheenBidi/SBScriptLocator.h>
#include <stdint.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

litryn_result litryn_shape_analysis_init(litryn_shape_analysis *a, litryn_allocator allocator)
{
    *a = (litryn_shape_analysis){0};
    TRY(litryn_vector_init(&a->codepoints, allocator, sizeof(litryn_u32), _Alignof(litryn_u32)));
    TRY(litryn_vector_init(&a->levels, allocator, 1, 1));
    TRY(litryn_vector_init(&a->paired, allocator, sizeof(bool), _Alignof(bool)));
    return litryn_vector_init(&a->scripts, allocator, sizeof(litryn_typesetting_script),
                              _Alignof(litryn_typesetting_script));
}

void litryn_shape_analysis_destroy(litryn_shape_analysis *a)
{
    litryn_vector_destroy(&a->codepoints);
    litryn_vector_destroy(&a->levels);
    litryn_vector_destroy(&a->scripts);
    litryn_vector_destroy(&a->paired);
}

litryn_result litryn_shape_read(litryn_shape_analysis *a, const unsigned char *utf8, size_t length)
{
    litryn_vector_clear(&a->codepoints);
    TRY(litryn_vector_reserve(&a->codepoints, length));
    litryn_u32 *text = a->codepoints.data;
    size_t count = 0;
    for (size_t at = 0; at < length;)
    {
        litryn_u32 value = utf8[at];
        size_t bytes = 1;
        if (value >= 0x80)
        {
            bytes = litryn_utf8_scalar_at(utf8 + at, length - at);
            if (!bytes)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            value = litryn_utf8_scalar_of(utf8 + at, bytes);
        }
        text[count++] = value == '\n' ? 0x2028 : value;
        at += bytes;
    }
    a->codepoints.length = count;
    return LITRYN_OK;
}

static SBCodepointSequence sequence_of(const litryn_u32 *text, size_t count)
{
    return (SBCodepointSequence){.stringEncoding = SBStringEncodingUTF32,
                                 .stringBuffer = (void *)text,
                                 .stringLength = (SBUInteger)count};
}

/* A text's embedding levels, all of it read as one paragraph. */
typedef struct bidi
{
    SBAlgorithmRef algorithm;
    SBParagraphRef paragraph;
} bidi;

static void bidi_close(bidi *b)
{
    if (b->paragraph)
    {
        SBParagraphRelease(b->paragraph);
    }
    if (b->algorithm)
    {
        SBAlgorithmRelease(b->algorithm);
    }
    *b = (bidi){0};
}

static litryn_result bidi_open(const SBCodepointSequence *text, SBLevel base, bidi *out)
{
    /* Conservative representability cap for pinned dependency scratch allocations
     * (length+2 links/types/flags and queue blocks). A limit is never truncation. */
    if (text->stringLength > UINT32_MAX || text->stringLength > (SIZE_MAX - 65536) / 256)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (bidi){.algorithm = SBAlgorithmCreate(text)};
    if (out->algorithm)
    {
        out->paragraph = SBAlgorithmCreateParagraph(out->algorithm, 0, text->stringLength, base);
    }
    if (!out->paragraph)
    {
        bidi_close(out);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    return LITRYN_OK;
}

/* Whether no character before a text's last ends its paragraph. */
static bool bidi_whole(const bidi *b, const SBCodepointSequence *text)
{
    return SBParagraphGetOffset(b->paragraph) == 0 &&
           SBParagraphGetLength(b->paragraph) == text->stringLength;
}

static litryn_typesetting_script script_tag(SBScript script)
{
    const uint32_t tag = SBScriptGetUnicodeTag(script);
    return (litryn_typesetting_script){.tag = {(unsigned char)(tag >> 24),
                                               (unsigned char)(tag >> 16),
                                               (unsigned char)(tag >> 8), (unsigned char)tag}};
}

/* A text's runs of one script: how many, the last one's, and in `each` (NULL for none) every
 * character's. */
static litryn_result scripts_of(const SBCodepointSequence *text, litryn_typesetting_script *each,
                                litryn_typesetting_script *last, size_t *runs)
{
    SBScriptLocatorRef locator = SBScriptLocatorCreate();
    if (locator == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    SBScriptLocatorLoadCodepoints(locator, text);
    size_t covered = 0;
    *runs = 0;
    while (SBScriptLocatorMoveNext(locator))
    {
        const SBScriptAgent *agent = SBScriptLocatorGetAgent(locator);
        const size_t length = (size_t)agent->length;
        if ((size_t)agent->offset != covered || length == 0 ||
            length > (size_t)text->stringLength - covered)
        {
            break;
        }
        *last = script_tag(agent->script);
        for (size_t i = covered; each && i < covered + length; ++i)
        {
            each[i] = *last;
        }
        covered += length;
        ++*runs;
    }
    SBScriptLocatorRelease(locator);
    return covered == (size_t)text->stringLength ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_shape_analyze(litryn_shape_analysis *a, litryn_typesetting_direction policy)
{
    const size_t count = a->codepoints.length;
    const SBCodepointSequence text = sequence_of(a->codepoints.data, count);
    litryn_vector_clear(&a->levels);
    litryn_vector_clear(&a->scripts);
    a->base_level = policy == LITRYN_TYPESETTING_RTL ? 1 : 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    bidi b;
    TRY(bidi_open(&text, policy == LITRYN_TYPESETTING_AUTO ? SBLevelDefaultLTR : a->base_level,
                  &b));
    litryn_result s = bidi_whole(&b, &text) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    if (s == LITRYN_OK)
    {
        const SBLevel *levels = SBParagraphGetLevelsPtr(b.paragraph);
        a->base_level = SBParagraphGetBaseLevel(b.paragraph);
        s = litryn_vector_append(&a->levels, levels, count);
    }
    bidi_close(&b);
    TRY(s);
    TRY(litryn_vector_reserve(&a->scripts, count));
    litryn_typesetting_script last;
    size_t runs;
    TRY(scripts_of(&text, a->scripts.data, &last, &runs));
    a->scripts.length = count;
    return LITRYN_OK;
}

litryn_result litryn_shape_analyze_plain(litryn_shape_analysis *a, unsigned char letters)
{
    const size_t count = a->codepoints.length;
    const litryn_typesetting_script script = script_tag(letters ? letters : SBScriptZYYY);
    TRY(litryn_vector_reserve(&a->levels, count));
    TRY(litryn_vector_reserve(&a->scripts, count));
    a->levels.length = a->scripts.length = count;
    a->base_level = 0;
    if (count)
    {
        memset(a->levels.data, 0, count);
    }
    for (size_t i = 0; i < count; ++i)
    {
        ((litryn_typesetting_script *)a->scripts.data)[i] = script;
    }
    return LITRYN_OK;
}

litryn_shape_reach litryn_shape_reach_beyond(litryn_u32 c)
{
    /* U+2329 and U+232A pair with U+3008 and U+3009 for a direction, not for a script. The other
     * four pairs have a script of their own, which is not always that of the text in them. */
    if ((c >= 0x2029 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0x2329 ||
        c == 0x232a || (c >= 0xf3a && c <= 0xf3d) || c == 0x169b || c == 0x169c)
    {
        return LITRYN_SHAPE_FAR;
    }
    if (c < 0x2045 || (c >= 0x3020 && c < 0xfe59) || c > 0xff63 || !SBCodepointGetMirror(c))
    {
        return LITRYN_SHAPE_NEAR;
    }
    const SBGeneralCategory category = SBCodepointGetGeneralCategory(c);
    return category == SBGeneralCategoryPS   ? LITRYN_SHAPE_OPENS
           : category == SBGeneralCategoryPE ? LITRYN_SHAPE_CLOSES
                                             : LITRYN_SHAPE_NEAR;
}

litryn_result litryn_shape_pair(litryn_shape_analysis *a)
{
    const litryn_u32 *const text = a->codepoints.data;
    const size_t count = a->codepoints.length;

    struct
    {
        litryn_u32 partner;
        size_t at;
    } open[LITRYN_SHAPE_OPEN_MOST];

    size_t depth = 0;
    TRY(litryn_vector_reserve(&a->paired, count));
    a->paired.length = count;
    bool *const paired = a->paired.data;
    a->loose = (litryn_shape_loose){0};
    if (count)
    {
        memset(paired, 0, count * sizeof(*paired));
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_shape_reach reach = litryn_shape_reach_of(text[i]);
        if (reach == LITRYN_SHAPE_OPENS)
        {
            if (depth == LITRYN_SHAPE_OPEN_MOST)
            {
                /* The algorithm then pairs none of them. */
                memset(paired, 0, count * sizeof(*paired));
                a->loose.far = true;
                return LITRYN_OK;
            }
            open[depth].partner = SBCodepointGetMirror(text[i]);
            open[depth++].at = i;
            a->loose.open = depth > a->loose.open ? depth : a->loose.open;
        }
        else if (reach == LITRYN_SHAPE_CLOSES)
        {
            size_t k = depth;
            while (k && open[k - 1].partner != text[i])
            {
                --k;
            }
            a->loose.closes |= !k;
            if (k)
            {
                a->loose.opens |= k < depth; /* What opens inside a pair closes in it or never. */
                depth = k - 1;
                paired[open[depth].at] = paired[i] = true;
            }
        }
        a->loose.far |= reach == LITRYN_SHAPE_FAR;
    }
    a->loose.opens |= depth != 0;
    return LITRYN_OK;
}

/* SheenBidi's scripts are numbered from zero, with the two that take their neighbours' first. */
static SBScript letter_script(litryn_u32 c)
{
    if (c < 0x80)
    {
        return (c | 0x20u) - 'a' < 26u ? SBScriptLATN : SBScriptNil;
    }
    const SBScript script = SBCodepointGetScript(c);
    return script > SBScriptZYYY ? script : SBScriptNil;
}

litryn_typesetting_line_end litryn_typesetting_line_end_of(litryn_u32 scalar)
{
    if (scalar > 0x20 && scalar < 0x7f)
    {
        return LITRYN_TYPESETTING_END_KEEPS;
    }
    switch (SBCodepointGetBidiType(scalar))
    {
        case SBBidiTypeWS:
        case SBBidiTypeLRI:
        case SBBidiTypeRLI:
        case SBBidiTypeFSI:
        case SBBidiTypePDI:
            return LITRYN_TYPESETTING_END_RESETS;
        case SBBidiTypeBN:
        case SBBidiTypeLRE:
        case SBBidiTypeRLE:
        case SBBidiTypeLRO:
        case SBBidiTypeRLO:
        case SBBidiTypePDF:
            return LITRYN_TYPESETTING_END_FOLLOWS;
        case SBBidiTypeB:
        case SBBidiTypeS:
            return LITRYN_TYPESETTING_END_PARTS;
        default:
            return LITRYN_TYPESETTING_END_KEEPS;
    }
}

bool litryn_shape_plain(const litryn_u32 *text, size_t count, unsigned char *letters)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (litryn_shape_directed(text[i]))
        {
            return false;
        }
        const SBScript script = letter_script(text[i]);
        if (script != SBScriptNil && script != *letters)
        {
            if (*letters)
            {
                return false;
            }
            *letters = script;
        }
    }
    return true;
}

bool litryn_shape_settles(litryn_u32 c)
{
    if (c < 0x80)
    {
        return (c | 0x20u) - 'a' < 26u;
    }
    const SBBidiType type = SBCodepointGetBidiType(c);
    return (type == SBBidiTypeL || type == SBBidiTypeR || type == SBBidiTypeAL) &&
           letter_script(c) != SBScriptNil;
}

bool litryn_shape_transparent(litryn_u32 c)
{
    if (c < 0x300 && c != 0xad)
    {
        return false;
    }
    const SBGeneralCategory category = SBCodepointGetGeneralCategory(c);
    return category == SBGeneralCategoryMN || category == SBGeneralCategoryME ||
           category == SBGeneralCategoryCF;
}

litryn_result litryn_typesetting_line_script(const litryn_u32 *scalars, size_t count,
                                             litryn_typesetting_script *out, bool *single)
{
    if ((count && !scalars) || !out || !single)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *single = !count;
    *out = script_tag(SBScriptZYYY);
    if (!count)
    {
        return LITRYN_OK;
    }
    const SBCodepointSequence text = sequence_of(scalars, count);
    bidi b;
    TRY(bidi_open(&text, 0, &b));
    bool ltr =
        bidi_whole(&b, &text) && SBAlgorithmGetBidiTypesPtr(b.algorithm)[count - 1] != SBBidiTypeB;
    const SBLevel *levels = SBParagraphGetLevelsPtr(b.paragraph);
    for (size_t i = 0; i < count && ltr; ++i)
    {
        ltr = levels[i] == 0;
    }
    bidi_close(&b);
    if (!ltr)
    {
        return LITRYN_OK;
    }
    size_t runs = 0;
    TRY(scripts_of(&text, NULL, out, &runs));
    *single = runs == 1;
    return LITRYN_OK;
}
