/* Paper geometry is independent of page identity and numbering. */
#include "layout_unit.h"
#include "litryn/vector.h"
#include "publishing_internal.h"

/* During collection the table can grow, which moves it: then, and where taken pages were put
 * beside it, every page is bound again. */
void litryn_publish_bind_papers(litryn_publishing *m)
{
    litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_paper *papers = m->papers.data;
    for (size_t i = 0; i < m->pages.length; ++i)
    {
        pages[i].paper = papers + i;
    }
}

litryn_result litryn_publish_written_page(litryn_publishing *m, litryn_publishing_page *p,
                                          const litryn_publishing_paper *paper)
{
    const size_t capacity = m->papers.capacity;
    TRY(litryn_vector_push(&m->papers, paper, sizeof(*paper)));
    if (m->papers.capacity != capacity)
    {
        litryn_publish_bind_papers(m);
    }
    p->paper = (const litryn_publishing_paper *)m->papers.data + m->papers.length - 1;
    const litryn_result r = litryn_vector_push(&m->pages, p, sizeof(*p));
    if (r != LITRYN_OK)
    {
        --m->papers.length;
    }
    return r;
}

/* Once page order starts, pointers stay fixed. A spread can add one blank
 * before its first page, and a flow needs at most one sheet per side. */
litryn_result litryn_publish_prepare_papers(litryn_publishing *m)
{
    if (m->papers.length != m->pages.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t count = m->papers.length;
    const litryn_publishing_page *page = m->pages.data;
    for (size_t i = 0; m->binding && i < m->pages.length; ++i)
    {
        count += page[i].spread.length != 0;
    }
    const litryn_publishing_sequence *t = m->sequences.data;
    for (size_t i = 0; i < m->sequences.length; ++i)
    {
        count += t[i].occurrences > 0;
        count += m->binding && t[i].occurrences > 1;
    }
    TRY(litryn_vector_reserve_exact(&m->papers, count));
    litryn_publish_bind_papers(m);
    return LITRYN_OK;
}

unsigned char litryn_publish_page_side(const litryn_publishing *m, size_t page)
{
    if (!m->binding)
    {
        return LITRYN_PUBLISHING_SIDE_NONE;
    }
    return (page % 2 == 0) != m->first_page_left ? LITRYN_PUBLISHING_SIDE_RIGHT
                                                 : LITRYN_PUBLISHING_SIDE_LEFT;
}

/* The exact graph remains usable even if an output coordinate is out of
 * range. Defer that refusal to the consumer of the corresponding box. */
static litryn_result trim(litryn_publishing_paper *paper)
{
    TRY(litryn_layout_from_length(paper->width, &paper->trim_width));
    TRY(litryn_layout_from_length(paper->height, &paper->trim_height));
    return paper->trim_width && paper->trim_height ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result extent(litryn_publishing_paper *paper)
{
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_layout_unit bleed = 0;
        litryn_layout_unit slug = 0;
        if (paper->bleed[i].absolute.numerator)
        {
            TRY(litryn_layout_from_length(paper->bleed[i], &bleed));
        }
        if (paper->slug[i].absolute.numerator)
        {
            TRY(litryn_layout_from_length(paper->slug[i], &slug));
        }
        paper->bleed_units[i] = bleed;
        paper->media_units[i] = slug > bleed ? slug : bleed;
    }
    return LITRYN_OK;
}

static void measure(litryn_publishing_paper *paper)
{
    paper->trim_status = trim(paper);
    paper->extent_status = extent(paper);
}

/* A declaration keeps its own slot. A spread blank starts with the paper
 * of the spread's first page but has its own side and no spine. */
litryn_result litryn_publish_bind_paper(litryn_publishing *m, litryn_publishing_page *p,
                                        size_t written)
{
    const litryn_publishing_sequence *flows = m->sequences.data;
    const size_t sequence = p->sequence;
    const litryn_publishing_sequence *flow = sequence != SIZE_MAX ? flows + sequence
                                             : p->inserted        ? flows + p->inserted - 1
                                                                  : NULL;
    litryn_publishing_paper *papers = m->papers.data;
    litryn_publishing_paper *paper = NULL;
    if (written != SIZE_MAX)
    {
        paper = papers + written;
        p->side = litryn_publish_page_side(m, m->page_count);
        if (!m->binding)
        {
            measure(paper);
            return LITRYN_OK;
        }
    }
    else
    {
        if (m->papers.length >= m->papers.capacity)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        paper = papers + m->papers.length++;
        if (sequence != SIZE_MAX)
        {
            *paper = (litryn_publishing_paper){
                .width = flow->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                .height = flow->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT]};
            const litryn_quantity_length *margins =
                p->side == LITRYN_PUBLISHING_SIDE_LEFT
                    ? flow->margins_left
                    : flow->lengths + LITRYN_PUBLISHING_MARGIN_TOP;
            memcpy(paper->margins, margins, sizeof(paper->margins));
        }
        else
        {
            *paper = *p->paper;
            p->side = litryn_publish_page_side(m, m->page_count);
        }
        p->paper = paper;
    }
    if (sequence == SIZE_MAX)
    {
        const litryn_publishing_edges *levels[] = {
            &m->document_margin, flow ? &flow->margin_edges : NULL, &paper->margin_edges};
        litryn_publish_margins_for(levels, 3, p->side, paper->width, paper->height, paper->margins);
    }
    const litryn_publishing_edges *bleeds[] = {&m->document_bleed, flow ? &flow->bleed_edges : NULL,
                                               &paper->bleed_edges};
    const litryn_publishing_edges *slug[] = {&m->document_slug};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publish_edges_for(bleeds, 3, p->side, zero, paper->bleed);
    litryn_publish_edges_for(slug, 1, p->side, zero, paper->slug);
    litryn_publish_spine_bleed(p->spine, paper->bleed);
    measure(paper);
    return LITRYN_OK;
}
