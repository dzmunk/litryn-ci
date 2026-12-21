#include "blocks.h"
#include "hyphenation.h"

litryn_hyphenation_paragraph litryn_hyphenation_paragraph_at(const litryn_hyphenation_view *v,
                                                             size_t i)
{
    size_t first;
    size_t count;
    size_t base[LITRYN_BLOCK_METRICS];
    const litryn_hyphenation_paragraph *span =
        litryn_blocks_span(v->paragraphs, i, &first, &count, base);
    litryn_hyphenation_paragraph p = span[i - first];
    p.paragraph = i;
    p.logical_start += base[0] - span->logical_start;
    p.first_scalar += base[1] - span->first_scalar;
    p.first_grapheme += base[2] - span->first_grapheme;
    p.first_span += base[3] - span->first_span;
    p.first_candidate += base[4] - span->first_candidate;
    return p;
}

size_t litryn_hyphenation_unavailable(const litryn_hyphenation_view *v, size_t i)
{
    return litryn_blocks_find(v->paragraphs, 5, i);
}

litryn_hyphenation_span litryn_hyphenation_span_at(const litryn_hyphenation_view *v, size_t *at,
                                                   size_t i)
{
    *at = litryn_blocks_find(v->paragraphs, 3, i);
    const litryn_hyphenation_paragraph p = litryn_hyphenation_paragraph_at(v, *at);
    return litryn_hyphenation_paragraph_span(&p, i - p.first_span);
}

litryn_hyphenation_candidate litryn_hyphenation_candidate_at(const litryn_hyphenation_view *v,
                                                             size_t *at, size_t i)
{
    *at = litryn_blocks_find(v->paragraphs, 4, i);
    const litryn_hyphenation_paragraph p = litryn_hyphenation_paragraph_at(v, *at);
    return litryn_hyphenation_paragraph_candidate(&p, i - p.first_candidate);
}

bool litryn_hyphenation_equal(const litryn_hyphenation_result *a,
                              const litryn_hyphenation_result *c)
{
    litryn_hyphenation_view va;
    litryn_hyphenation_view vc;
    if (litryn_hyphenation_get(a, &va) != LITRYN_OK ||
        litryn_hyphenation_get(c, &vc) != LITRYN_OK || va.paragraph_count != vc.paragraph_count ||
        va.span_count != vc.span_count || va.candidate_count != vc.candidate_count ||
        va.unavailable_count != vc.unavailable_count ||
        litryn_blocks_check(va.paragraphs) != LITRYN_OK ||
        litryn_blocks_check(vc.paragraphs) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < va.unavailable_count; ++i)
    {
        if (litryn_hyphenation_unavailable(&va, i) != litryn_hyphenation_unavailable(&vc, i))
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.paragraph_count; ++i)
    {
        const litryn_hyphenation_paragraph left = litryn_hyphenation_paragraph_at(&va, i);
        const litryn_hyphenation_paragraph right = litryn_hyphenation_paragraph_at(&vc, i);
        const litryn_hyphenation_paragraph *p = &left;
        const litryn_hyphenation_paragraph *q = &right;
        if (p->key != q->key || p->logical_start != q->logical_start ||
            p->logical_length != q->logical_length || p->first_scalar != q->first_scalar ||
            p->scalar_count != q->scalar_count || p->first_grapheme != q->first_grapheme ||
            p->grapheme_count != q->grapheme_count)
        {
            return false;
        }
        if (p->paragraph != q->paragraph || p->first_span != q->first_span ||
            p->span_count != q->span_count || p->first_candidate != q->first_candidate ||
            p->candidate_count != q->candidate_count)
        {
            return false;
        }
        for (size_t k = 0; k < p->span_count; ++k)
        {
            const litryn_hyphenation_span x = litryn_hyphenation_paragraph_span(p, k);
            const litryn_hyphenation_span y = litryn_hyphenation_paragraph_span(q, k);
            litryn_typography_text xl;
            litryn_typography_text yl;
            if (x.paragraph != y.paragraph || x.logical_start != y.logical_start ||
                x.logical_length != y.logical_length || x.first_scalar != y.first_scalar ||
                x.scalar_count != y.scalar_count || x.first_grapheme != y.first_grapheme ||
                x.grapheme_count != y.grapheme_count || x.available != y.available ||
                x.first_candidate != y.first_candidate || x.candidate_count != y.candidate_count ||
                litryn_hyphenation_span_language(&va, &x, &xl) != LITRYN_OK ||
                litryn_hyphenation_span_language(&vc, &y, &yl) != LITRYN_OK ||
                xl.offset != yl.offset || xl.length != yl.length)
            {
                return false;
            }
        }
        for (size_t k = 0; k < p->candidate_count; ++k)
        {
            const litryn_hyphenation_candidate x = litryn_hyphenation_paragraph_candidate(p, k);
            const litryn_hyphenation_candidate y = litryn_hyphenation_paragraph_candidate(q, k);
            if (x.paragraph != y.paragraph || x.span != y.span || x.word_start != y.word_start ||
                x.word_length != y.word_length || x.logical_boundary != y.logical_boundary)
            {
                return false;
            }
        }
    }
    return true;
}
