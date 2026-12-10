#include "hyphenation_liang.h"
#include "litryn/vector.h"
#include <string.h>

typedef struct liang_node
{
    litryn_u32 first_edge, edge_count, first_weight, weight_count;
} liang_node;

typedef struct liang_edge
{
    litryn_u32 symbol, child;
} liang_edge;

typedef struct liang_mapping
{
    litryn_u32 scalar, symbol;
} liang_mapping;

typedef struct liang_exception
{
    litryn_u32 first_symbol, symbol_count, first_break, break_count;
} liang_exception;

typedef struct liang_pack
{
    const char *language;
    litryn_u32 left_min, right_min, depth;
    const liang_node *nodes;
    const liang_edge *edges;
    const unsigned char *weights;
    const liang_exception *exceptions;
    const litryn_u32 *exception_words, *exception_breaks;
    const liang_mapping *mapping;
    litryn_u32 nodes_count, edges_count, weights_count, exceptions_count;
    litryn_u32 exception_words_count, exception_breaks_count, mapping_count;
} liang_pack;

#include "../dependencies/hyphenation/da/generated.inc"
#include "../dependencies/hyphenation/en-us/generated.inc"

struct litryn_hyphenation_liang_registry
{
    const liang_pack *packs[2];
};

static const litryn_hyphenation_liang_registry builtin = {.packs = {&en_us_pack, &da_pack}};

typedef struct word_symbol
{
    litryn_u32 value;
    size_t logical_start, logical_end;
} word_symbol;

typedef struct matcher
{
    const liang_pack *pack;
    litryn_vector word, scores;
    litryn_hyphenation_emit_fn emit;
    void *sink;
    litryn_hyphenation_liang_work work;
} matcher;

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define COUNT(field) \
    do \
    { \
        if (m->work.field == UINT64_MAX) \
            return LITRYN_ERROR_LIMIT; \
        ++m->work.field; \
    } while (0)

const litryn_hyphenation_liang_registry *litryn_hyphenation_liang_builtin(void)
{
    return &builtin;
}

static litryn_u32 map(const liang_pack *p, litryn_u32 scalar)
{
    size_t lo = 0;
    size_t hi = p->mapping_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (p->mapping[mid].scalar == scalar)
        {
            return p->mapping[mid].symbol;
        }
        if (p->mapping[mid].scalar < scalar)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return 0;
}

static litryn_u32 child(const liang_pack *p, litryn_u32 node, litryn_u32 symbol)
{
    const liang_node *n = &p->nodes[node];
    size_t lo = n->first_edge;
    size_t hi = lo + n->edge_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (p->edges[mid].symbol == symbol)
        {
            return p->edges[mid].child;
        }
        if (p->edges[mid].symbol < symbol)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return UINT32_MAX;
}

static const liang_exception *exception(matcher *m)
{
    const liang_pack *p = m->pack;
    const word_symbol *word = m->word.data;
    size_t lo = 0;
    size_t hi = p->exceptions_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        const liang_exception *e = &p->exceptions[mid];
        size_t count = m->word.length < e->symbol_count ? m->word.length : e->symbol_count;
        int order = 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_u32 c = p->exception_words[e->first_symbol + i];
            if (word[i].value != c)
            {
                order = word[i].value < c ? -1 : 1;
                break;
            }
        }
        if (!order)
        {
            order = m->word.length < e->symbol_count   ? -1
                    : m->word.length > e->symbol_count ? 1
                                                       : 0;
        }
        if (!order)
        {
            return e;
        }
        if (order < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    return NULL;
}

static litryn_result match(matcher *m)
{
    size_t count = m->word.length;
    if (!count)
    {
        return LITRYN_OK;
    }
    COUNT(words);
    if (count > m->work.peak_word)
    {
        m->work.peak_word = count;
    }
    const liang_pack *p = m->pack;
    if (count < p->left_min || count - p->left_min < p->right_min)
    {
        return LITRYN_OK;
    }
    /* Scores correspond to boundaries in sentinel + word + sentinel. */
    TRY(litryn_vector_reserve(&m->scores, count + 3));
    unsigned char *scores = m->scores.data;
    memset(scores, 0, count + 3);
    COUNT(exception_lookups);
    const liang_exception *e = exception(m);
    const word_symbol *word = m->word.data;
    if (e)
    {
        COUNT(exception_hits);
        for (size_t i = 0; i < e->break_count; ++i)
        {
            scores[p->exception_breaks[e->first_break + i] + 1] = 1;
        }
    }
    else
    {
        for (size_t start = 0; start < count + 2; ++start)
        {
            litryn_u32 node = 0;
            for (size_t at = start; at < count + 2 && at - start < p->depth; ++at)
            {
                litryn_u32 symbol = at == 0 || at == count + 1 ? 0 : word[at - 1].value;
                COUNT(transitions);
                node = child(p, node, symbol);
                if (node == UINT32_MAX)
                {
                    break;
                }
                const liang_node *n = &p->nodes[node];
                if (n->weight_count)
                {
                    COUNT(overlays);
                }
                for (size_t i = 0; i < n->weight_count; ++i)
                {
                    unsigned char weight = p->weights[n->first_weight + i];
                    if (weight > scores[start + i])
                    {
                        scores[start + i] = weight;
                    }
                }
            }
        }
    }
    for (size_t i = p->left_min; i <= count - p->right_min; ++i)
    {
        if (scores[i + 1] & 1)
        {
            TRY(m->emit(m->sink, word[0].logical_start,
                        word[count - 1].logical_end - word[0].logical_start,
                        word[i].logical_start));
            COUNT(candidates);
        }
    }
    return LITRYN_OK;
}

static litryn_result scan(matcher *m, const litryn_hyphenation_provider_request *q)
{
    const litryn_typesetting_view *v = q->typesetting;
    size_t end = q->first_grapheme + q->grapheme_count;
    size_t byte = q->logical_start;
    for (size_t i = q->first_grapheme; i < end; ++i)
    {
        const litryn_typesetting_grapheme *g = &v->graphemes[i];
        if (g->logical_start != byte ||
            g->logical_length > q->logical_start + q->logical_length - byte ||
            g->first_scalar < q->first_scalar ||
            g->first_scalar > q->first_scalar + q->scalar_count || !g->scalar_count ||
            g->scalar_count > q->first_scalar + q->scalar_count - g->first_scalar)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        byte += g->logical_length;
        COUNT(graphemes);
        /* Authored SHY is orthographic metadata, not a word edge or symbol.
         * The next real symbol retains its byte start after any SHYs, so a
         * matching break maps to the authored boundary without copied text. */
        if (g->scalar_count == 1 && !g->hard_break && v->scalars[g->first_scalar].value == 0x00ad)
        {
            continue;
        }
        litryn_u32 symbol = g->scalar_count == 1 && !g->hard_break
                                ? map(m->pack, v->scalars[g->first_scalar].value)
                                : 0;
        if (!symbol)
        {
            TRY(match(m));
            litryn_vector_clear(&m->word);
        }
        else
        {
            if (m->word.length >= UINT32_MAX - 3 || m->word.length >= SIZE_MAX - 3)
            {
                return LITRYN_ERROR_LIMIT;
            }
            word_symbol value = {
                .value = symbol, .logical_start = g->logical_start, .logical_end = byte};
            TRY(litryn_vector_append(&m->word, &value, 1));
            COUNT(symbols);
        }
    }
    if (byte != q->logical_start + q->logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return match(m);
}

litryn_result litryn_hyphenation_liang_provide(void *user,
                                               const litryn_hyphenation_provider_request *request,
                                               litryn_hyphenation_emit_fn emit, void *sink,
                                               bool *available)
{
    const litryn_hyphenation_provider_request *q = request;
    litryn_hyphenation_liang_context *context = user;
    if (!context || !litryn_allocator_is_valid(context->allocator) ||
        context->registry != &builtin || !q || !q->typesetting || !emit || !available ||
        (!q->language && q->language_length) || q->logical_start > q->utf8_length ||
        q->logical_length > q->utf8_length - q->logical_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_view *v = q->typesetting;
    if (q->first_grapheme > v->grapheme_count ||
        q->grapheme_count > v->grapheme_count - q->first_grapheme ||
        q->first_scalar > v->scalar_count || q->scalar_count > v->scalar_count - q->first_scalar ||
        (q->grapheme_count && !v->graphemes) || (q->scalar_count && !v->scalars))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    matcher state = {.emit = emit, .sink = sink, .work = context->work};
    matcher *m = &state;
    COUNT(calls);
    for (size_t i = 0; i < 2; ++i)
    {
        const liang_pack *p = context->registry->packs[i];
        if (q->language && q->language_length == strlen(p->language) &&
            !memcmp(q->language, p->language, q->language_length))
        {
            m->pack = p;
            if (i == 0)
            {
                COUNT(english_spans);
            }
            else
            {
                COUNT(danish_spans);
            }
            break;
        }
    }
    if (!m->pack)
    {
        COUNT(unavailable);
        context->work = m->work;
        *available = false;
        return LITRYN_OK;
    }
    litryn_result status = litryn_vector_init(&m->word, context->allocator, sizeof(word_symbol),
                                              _Alignof(word_symbol));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&m->scores, context->allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = scan(m, q);
    }
    litryn_vector_destroy(&m->scores);
    litryn_vector_destroy(&m->word);
    if (status == LITRYN_OK)
    {
        context->work = m->work;
        *available = true;
    }
    return status;
}
