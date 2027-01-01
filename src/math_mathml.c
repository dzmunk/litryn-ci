#include "math_mathml.h"
#include <string.h>

typedef struct emitter
{
    const litryn_math_tree *tree;
    const unsigned char *payload;
    size_t length;
    litryn_vector *out;
} emitter;

#define TRY(x) \
    do \
    { \
        const litryn_result tried = (x); \
        if (tried != LITRYN_OK) \
            return tried; \
    } while (0)

static litryn_result put(emitter *e, const char *text)
{
    return litryn_vector_append(e->out, text, strlen(text));
}

/* XML text: `&`, `<`, `>` and `"` as references, everything else as it is. */
static litryn_result put_text(emitter *e, const unsigned char *bytes, size_t count)
{
    size_t from = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const char *entity = bytes[i] == '&'   ? "&amp;"
                             : bytes[i] == '<' ? "&lt;"
                             : bytes[i] == '>' ? "&gt;"
                             : bytes[i] == '"' ? "&quot;"
                                               : NULL;
        if (entity)
        {
            TRY(litryn_vector_append(e->out, bytes + from, i - from));
            TRY(put(e, entity));
            from = i + 1;
        }
    }
    return litryn_vector_append(e->out, bytes + from, count - from);
}

static litryn_result put_codepoint(emitter *e, litryn_u32 cp)
{
    unsigned char bytes[4];
    size_t n = 0;
    if (cp < 0x80)
    {
        bytes[n++] = (unsigned char)cp;
    }
    else if (cp < 0x800)
    {
        bytes[n++] = (unsigned char)(0xC0 | (cp >> 6));
        bytes[n++] = (unsigned char)(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        bytes[n++] = (unsigned char)(0xE0 | (cp >> 12));
        bytes[n++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[n++] = (unsigned char)(0x80 | (cp & 0x3F));
    }
    else
    {
        bytes[n++] = (unsigned char)(0xF0 | (cp >> 18));
        bytes[n++] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[n++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[n++] = (unsigned char)(0x80 | (cp & 0x3F));
    }
    return put_text(e, bytes, n);
}

static bool digit(litryn_u32 cp)
{
    return (cp >= '0' && cp <= '9') || (cp >= 0x1D7CE && cp <= 0x1D7FF);
}

/* An ordinary character that names something (a letter, Greek, a mathematical alphanumeric, the
 * letterlike symbols maths writes as identifiers) is an `mi`; any other character an `mo`. */
static bool identifier(litryn_u32 cp)
{
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0x370 && cp <= 0x3FF) ||
           (cp >= 0x1D400 && cp <= 0x1D7CD) || cp == 0x210E || cp == 0x2113 || cp == 0x2118 ||
           (cp >= 0x2135 && cp <= 0x2138) || cp == 0x221E || cp == 0x2202 || cp == 0x2205 ||
           cp == 0x2207;
}

/* A combining accent's spacing form, which MathML sets over its base. */
static litryn_u32 spacing_accent(litryn_u32 cp)
{
    static const litryn_u32 pairs[][2] = {{0x0300, 0x0060}, {0x0301, 0x00B4}, {0x0302, 0x02C6},
                                          {0x0303, 0x02DC}, {0x0304, 0x00AF}, {0x0306, 0x02D8},
                                          {0x0307, 0x02D9}, {0x0308, 0x00A8}, {0x030A, 0x02DA},
                                          {0x030C, 0x02C7}, {0x20D7, 0x2192}};
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        if (pairs[i][0] == cp)
        {
            return pairs[i][1];
        }
    }
    return cp;
}

static litryn_result node(emitter *e, size_t index, bool display);

static litryn_result element(emitter *e, const char *open, litryn_u32 cp, const char *close)
{
    TRY(put(e, open));
    TRY(put_codepoint(e, cp));
    return put(e, close);
}

/* A list's atoms, a run of digits (with a point between two) one `mn`; in an `mrow` unless it
 * is one atom and `wrap` is false. */
static litryn_result list(emitter *e, const size_t *items, size_t count, bool display, bool wrap)
{
    const litryn_math_node *nodes = e->tree->nodes;
    const bool row = wrap || count != 1;
    TRY(row ? put(e, "<mrow>") : LITRYN_OK);
    for (size_t i = 0; i < count;)
    {
        const litryn_math_node *n = &nodes[items[i]];
        if (n->kind == LITRYN_MATH_CHAR && digit(n->codepoint))
        {
            TRY(put(e, "<mn>"));
            for (; i < count && nodes[items[i]].kind == LITRYN_MATH_CHAR; ++i)
            {
                const litryn_u32 cp = nodes[items[i]].codepoint;
                const bool point = cp == '.' && i + 1 < count &&
                                   nodes[items[i + 1]].kind == LITRYN_MATH_CHAR &&
                                   digit(nodes[items[i + 1]].codepoint);
                if (!digit(cp) && !point)
                {
                    break;
                }
                TRY(put_codepoint(e, cp));
            }
            TRY(put(e, "</mn>"));
            continue;
        }
        TRY(node(e, items[i++], display));
    }
    return row ? put(e, "</mrow>") : LITRYN_OK;
}

static litryn_result part(emitter *e, size_t index, bool display)
{
    return index == LITRYN_MATH_NONE ? put(e, "<mrow></mrow>") : node(e, index, display);
}

static litryn_result space(emitter *e, int mu)
{
    if (!mu)
    {
        return put(e, "<mtext>\xc2\xa0</mtext>"); /* The face's own space. */
    }
    /* mu is 1/18 em: four decimals, rounded half away from zero, in integers. */
    const unsigned long magnitude = (unsigned long)(mu < 0 ? -mu : mu);
    const unsigned long units = (magnitude * 20000ul + 18ul) / 36ul;
    char width[48];
    size_t n = 0;
    width[n++] = '"';
    if (mu < 0)
    {
        width[n++] = '-';
    }
    char whole[24];
    size_t w = 0;
    unsigned long value = units / 10000ul;
    do
    {
        whole[w++] = (char)('0' + value % 10ul);
        value /= 10ul;
    } while (value);
    while (w)
    {
        width[n++] = whole[--w];
    }
    unsigned long fraction = units % 10000ul;
    width[n++] = '.';
    for (unsigned long unit = 1000ul; unit; unit /= 10ul)
    {
        width[n++] = (char)('0' + fraction / unit);
        fraction %= unit;
    }
    while (width[n - 1] == '0')
    {
        --n;
    }
    if (width[n - 1] == '.')
    {
        --n;
    }
    memcpy(width + n, "em\"/>", 6);
    TRY(put(e, "<mspace width="));
    return put(e, width);
}

static litryn_result node(emitter *e, size_t index, bool display)
{
    if (index >= e->tree->node_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_math_node *n = &e->tree->nodes[index];
    switch (n->kind)
    {
        case LITRYN_MATH_LIST:
            return list(e, e->tree->items + n->first, n->count, display, false);
        case LITRYN_MATH_CHAR:
            if (digit(n->codepoint))
            {
                return element(e, "<mn>", n->codepoint, "</mn>");
            }
            return n->atom == LITRYN_MATH_ORD && identifier(n->codepoint)
                       ? element(e, "<mi>", n->codepoint, "</mi>")
                       : element(e, "<mo>", n->codepoint, "</mo>");
        case LITRYN_MATH_TEXT:
        {
            if (n->text_start > e->length || n->text_length > e->length - n->text_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const bool named = n->atom == LITRYN_MATH_OP;
            TRY(put(e, named ? "<mi>" : "<mtext>"));
            TRY(put_text(e, e->payload + n->text_start, n->text_length));
            return put(e, named ? "</mi>" : "</mtext>");
        }
        case LITRYN_MATH_SCRIPTS:
        {
            const litryn_math_node *base =
                n->a[0] < e->tree->node_count ? &e->tree->nodes[n->a[0]] : NULL;
            /* Display style, or `\\limits` in a line, sets a large or named operator's limits
             * above and below. */
            const bool limits = base && base->limits && (display || base->always_limits) &&
                                (base->kind == LITRYN_MATH_LARGE ||
                                 (base->kind == LITRYN_MATH_TEXT && base->atom == LITRYN_MATH_OP));
            const bool both = n->sub != LITRYN_MATH_NONE && n->sup != LITRYN_MATH_NONE;
            const char *name = both                         ? (limits ? "munderover" : "msubsup")
                               : n->sub != LITRYN_MATH_NONE ? (limits ? "munder" : "msub")
                               : limits                     ? "mover"
                                                            : "msup";
            TRY(put(e, "<"));
            TRY(put(e, name));
            TRY(put(e, ">"));
            TRY(part(e, n->a[0], display));
            TRY(n->sub != LITRYN_MATH_NONE ? node(e, n->sub, false) : LITRYN_OK);
            TRY(n->sup != LITRYN_MATH_NONE ? node(e, n->sup, false) : LITRYN_OK);
            TRY(put(e, "</"));
            TRY(put(e, name));
            return put(e, ">");
        }
        case LITRYN_MATH_FRACTION:
            TRY(put(e, n->binom ? "<mrow><mo>(</mo><mfrac linethickness=\"0\">" : "<mfrac>"));
            TRY(part(e, n->a[0], false));
            TRY(part(e, n->a[1], false));
            return put(e, n->binom ? "</mfrac><mo>)</mo></mrow>" : "</mfrac>");
        case LITRYN_MATH_RADICAL:
            if (n->a[1] == LITRYN_MATH_NONE)
            {
                TRY(put(e, "<msqrt>"));
                TRY(part(e, n->a[0], display));
                return put(e, "</msqrt>");
            }
            TRY(put(e, "<mroot>"));
            TRY(part(e, n->a[0], display));
            TRY(node(e, n->a[1], false));
            return put(e, "</mroot>");
        case LITRYN_MATH_LARGE:
            /* `\\limits` keeps its limits above and below in a line too. */
            return element(e,
                           n->always_limits ? "<mo largeop=\"true\" movablelimits=\"false\">"
                                            : "<mo largeop=\"true\">",
                           n->codepoint, "</mo>");
        case LITRYN_MATH_ACCENT:
            TRY(put(e, "<mover accent=\"true\">"));
            TRY(part(e, n->a[0], display));
            TRY(element(e, "<mo>", spacing_accent(n->codepoint), "</mo>"));
            return put(e, "</mover>");
        case LITRYN_MATH_FENCED:
        case LITRYN_MATH_MATRIX:
        {
            TRY(put(e, "<mrow>"));
            if (n->codepoint)
            {
                TRY(element(e, "<mo fence=\"true\">", n->codepoint, "</mo>"));
            }
            if (n->kind == LITRYN_MATH_FENCED)
            {
                TRY(part(e, n->a[0], display));
            }
            else
            {
                if (n->a[0] >= e->tree->node_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_math_node *rows = &e->tree->nodes[n->a[0]];
                TRY(put(e, "<mtable>"));
                for (size_t r = 0; r < rows->count; ++r)
                {
                    const litryn_math_node *row = &e->tree->nodes[e->tree->items[rows->first + r]];
                    TRY(put(e, "<mtr>"));
                    for (size_t c = 0; c < row->count; ++c)
                    {
                        TRY(put(e, "<mtd>"));
                        TRY(node(e, e->tree->items[row->first + c], false));
                        TRY(put(e, "</mtd>"));
                    }
                    TRY(put(e, "</mtr>"));
                }
                TRY(put(e, "</mtable>"));
            }
            if (n->right)
            {
                TRY(element(e, "<mo fence=\"true\">", n->right, "</mo>"));
            }
            return put(e, "</mrow>");
        }
        case LITRYN_MATH_SPACE:
            return space(e, n->mu);
        case LITRYN_MATH_ALIGN:
        case LITRYN_MATH_NEWLINE:
            return LITRYN_OK; /* Only an equation's top level has them (below). */
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* An equation's lines and alignment points: an `mtable`, its columns right, left, right, … as
 * TeX's `align` sets them. */
static litryn_result aligned(emitter *e, const size_t *items, size_t count)
{
    const litryn_math_node *nodes = e->tree->nodes;
    size_t columns = 1;
    for (size_t i = 0, cells = 1; i < count; ++i)
    {
        cells = nodes[items[i]].kind == LITRYN_MATH_NEWLINE ? 1
                : nodes[items[i]].kind == LITRYN_MATH_ALIGN ? cells + 1
                                                            : cells;
        columns = cells > columns ? cells : columns;
    }
    TRY(put(e, "<mtable columnalign=\""));
    for (size_t c = 0; c < columns; ++c)
    {
        TRY(put(e, c ? (c % 2 ? " left" : " right") : "right"));
    }
    TRY(put(e, "\"><mtr><mtd>"));
    size_t from = 0;
    for (size_t i = 0; i <= count; ++i)
    {
        const litryn_math_kind kind = i < count ? nodes[items[i]].kind : LITRYN_MATH_NEWLINE;
        if (kind != LITRYN_MATH_ALIGN && kind != LITRYN_MATH_NEWLINE)
        {
            continue;
        }
        TRY(list(e, items + from, i - from, true, false));
        TRY(put(e, kind == LITRYN_MATH_ALIGN ? "</mtd><mtd>" : "</mtd></mtr>"));
        if (kind == LITRYN_MATH_NEWLINE && i < count)
        {
            TRY(put(e, "<mtr><mtd>"));
        }
        from = i + 1;
    }
    return put(e, "</mtable>");
}

static litryn_result math(emitter *e, bool display)
{
    TRY(put(e, display ? "<math xmlns=\"http://www.w3.org/1998/Math/MathML\" display=\"block\">"
                       : "<math xmlns=\"http://www.w3.org/1998/Math/MathML\">"));
    TRY(put(e, "<semantics>"));
    if (e->tree->root >= e->tree->node_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_math_node *root = &e->tree->nodes[e->tree->root];
    const size_t *items = e->tree->items + root->first;
    bool table = false;
    for (size_t i = 0; display && i < root->count; ++i)
    {
        const litryn_math_kind kind = e->tree->nodes[items[i]].kind;
        table |= kind == LITRYN_MATH_ALIGN || kind == LITRYN_MATH_NEWLINE;
    }
    if (table)
    {
        TRY(put(e, "<mrow>"));
        TRY(aligned(e, items, root->count));
        TRY(put(e, "</mrow>"));
    }
    else
    {
        TRY(list(e, items, root->count, display, true));
    }
    TRY(put(e, "<annotation encoding=\"application/x-tex\">"));
    TRY(put_text(e, e->payload, e->length));
    return put(e, "</annotation></semantics></math>");
}

litryn_result litryn_math_mathml(const litryn_math_tree *tree, const unsigned char *payload,
                                 size_t length, bool display, litryn_vector *out)
{
    if (!tree || !tree->nodes || !out || (!payload && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    emitter e = {tree, payload, length, out};
    const size_t start = out->length;
    const litryn_result made = math(&e, display);
    if (made != LITRYN_OK)
    {
        out->length = start;
    }
    return made;
}
