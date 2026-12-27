#include "blocks.h"
#include "linebreak.h"
#include <stddef.h>

void litryn_linebreak_chunk_hold(const litryn_linebreak_chunk *held)
{
    if (held)
    {
        ++((litryn_linebreak_chunk *)(void *)held)->references;
    }
}

void litryn_linebreak_chunk_let_go(const litryn_linebreak_chunk *held)
{
    litryn_linebreak_chunk *c = (litryn_linebreak_chunk *)(void *)held;
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c,
                          offsetof(litryn_linebreak_chunk, records) +
                              c->count * sizeof(*c->records),
                          _Alignof(litryn_linebreak_chunk));
    }
}

litryn_linebreak_paragraph litryn_linebreak_read(const litryn_linebreak_view *v,
                                                 litryn_linebreak_reader *r, size_t i)
{
    /* As far as walking there costs less than the index's depth. */
    enum
    {
        NEAR = 8
    };

    if (r->paragraphs != v->paragraphs || i < r->first || i >= r->end || i + NEAR < r->at ||
        i > r->at + NEAR)
    {
        litryn_blocks_place place;
        litryn_blocks_place_at(v->paragraphs, i, &place);
        *r = (litryn_linebreak_reader){.paragraphs = v->paragraphs,
                                       .run = place.run,
                                       .first = place.first,
                                       .end = place.first + place.count,
                                       .at = i,
                                       .logical = place.prefix[0],
                                       .opportunities = place.prefix[1]};
    }
    for (; r->at < i; ++r->at)
    {
        r->logical += r->run[r->at - r->first].logical_length;
        r->opportunities += r->run[r->at - r->first].opportunity_count;
    }
    for (; r->at > i; --r->at)
    {
        r->logical -= r->run[r->at - 1 - r->first].logical_length;
        r->opportunities -= r->run[r->at - 1 - r->first].opportunity_count;
    }
    litryn_linebreak_paragraph p = r->run[i - r->first];
    p.input_paragraph = i;
    p.logical_start = r->logical;
    p.first_opportunity = r->opportunities;
    return p;
}

litryn_linebreak_paragraph litryn_linebreak_paragraph_at(const litryn_linebreak_view *v, size_t i)
{
    litryn_linebreak_reader reader = {0};
    return litryn_linebreak_read(v, &reader, i);
}

litryn_linebreak_opportunity litryn_linebreak_opportunity_at(const litryn_linebreak_view *v,
                                                             litryn_linebreak_paragraph *at,
                                                             size_t i)
{
    if (i < at->first_opportunity || i - at->first_opportunity >= at->opportunity_count)
    {
        *at = litryn_linebreak_paragraph_at(v, litryn_blocks_find(v->paragraphs, 1, i));
    }
    return litryn_linebreak_paragraph_opportunity(at, i - at->first_opportunity);
}

bool litryn_linebreak_equal(const litryn_linebreak_result *a, const litryn_linebreak_result *c)
{
    litryn_linebreak_view va;
    litryn_linebreak_view vc;
    if (litryn_linebreak_get(a, &va) != LITRYN_OK || litryn_linebreak_get(c, &vc) != LITRYN_OK ||
        va.paragraph_count != vc.paragraph_count || va.opportunity_count != vc.opportunity_count ||
        va.undivided_count != vc.undivided_count ||
        litryn_blocks_check(va.paragraphs) != LITRYN_OK ||
        litryn_blocks_check(vc.paragraphs) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < va.undivided_count; ++i)
    {
        const litryn_linebreak_undivided *x = &va.undivided[i];
        const litryn_linebreak_undivided *y = &vc.undivided[i];
        if (x->paragraph != y->paragraph || x->logical_start != y->logical_start ||
            x->logical_end != y->logical_end || x->pack != y->pack)
        {
            return false;
        }
    }
    for (size_t i = 0; i < va.paragraph_count; ++i)
    {
        const litryn_linebreak_paragraph left = litryn_linebreak_paragraph_at(&va, i);
        const litryn_linebreak_paragraph right = litryn_linebreak_paragraph_at(&vc, i);
        const litryn_linebreak_paragraph *p = &left;
        const litryn_linebreak_paragraph *q = &right;
        if (p->input_paragraph != q->input_paragraph || p->logical_start != q->logical_start ||
            p->logical_length != q->logical_length ||
            p->first_opportunity != q->first_opportunity ||
            p->opportunity_count != q->opportunity_count ||
            p->chunk->count != p->opportunity_count || q->chunk->count != q->opportunity_count)
        {
            return false;
        }
        for (size_t k = 0; k < p->opportunity_count; ++k)
        {
            const litryn_linebreak_opportunity x = litryn_linebreak_paragraph_opportunity(p, k);
            const litryn_linebreak_opportunity y = litryn_linebreak_paragraph_opportunity(q, k);
            if (x.paragraph != y.paragraph || x.logical_boundary != y.logical_boundary ||
                x.kind != y.kind || x.safety != y.safety || x.uax_mandatory != y.uax_mandatory ||
                x.separator_start != y.separator_start ||
                x.separator_length != y.separator_length || x.hard_break != y.hard_break ||
                x.terminal != y.terminal || x.mandatory_through != y.mandatory_through ||
                x.separator_from != y.separator_from)
            {
                return false;
            }
        }
    }
    return true;
}
