/* Page positions use the physical ranges built during expansion. */
#include "publishing_internal.h"
#include <string.h>

size_t litryn_publish_page_cycle(const litryn_publishing *model,
                                 const litryn_publishing_page_run *run, size_t first, size_t event)
{
    if (event == first || (first == run->first && run->occurrence == 1 && model->placements.length))
    {
        return 1;
    }
    const size_t end = run->first + run->count;
    return (event < end ? event : end) - first;
}

/* The last sample with this start tells us how many sides it spans. */
static const litryn_publishing_page *range_at(const litryn_publishing *m, size_t index)
{
    const litryn_publishing_page *pages = m->pages.data;
    size_t lo = 0;
    size_t hi = m->pages.length;
    while (lo + 1 < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (pages[mid].run.first <= index)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return pages + (lo + 1 - pages[lo].run.period);
}

static const litryn_publishing_page *definition(const litryn_publishing_page *first, size_t index)
{
    return first + ((index - first->run.first) & (first->run.period - 1));
}

static const litryn_publishing_layer_run *
layers_at(const litryn_publishing *m, const litryn_publishing_page_run *r, size_t index)
{
    const litryn_publishing_layer_run *span = &r->layers;
    if (r->further_count && index - r->first >= span->count)
    {
        const litryn_publishing_layer_run *runs = m->layer_runs.data;
        size_t lo = r->further;
        size_t hi = lo + r->further_count;
        while (lo + 1 < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (runs[mid].first <= index)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        span = runs + lo;
    }
    return span;
}

const litryn_publishing_page *litryn_publishing_page_definition_at(const litryn_publishing *m,
                                                                   size_t index)
{
    if (!m || index >= m->page_count)
    {
        return NULL;
    }
    index = litryn_publishing_whole_page(&m, index);
    return definition(range_at(m, index), index);
}

litryn_publishing_page_view litryn_publishing_page_at(const litryn_publishing *m, size_t index)
{
    if (!m || index >= m->page_count)
    {
        return (litryn_publishing_page_view){0};
    }
    index = litryn_publishing_whole_page(&m, index);
    const litryn_publishing_page *first = range_at(m, index);
    const litryn_publishing_page_run *r = &first->run;
    const size_t delta = index - r->first;
    const litryn_publishing_page *p = definition(first, index);
    const litryn_publishing_layer_run *span = layers_at(m, r, index);
    const size_t cycle = (index - span->first) / r->period;
    const litryn_publishing_page_binding *b =
        span->binding + ((index - span->first) - cycle * r->period);
    const page_text *text = r->text ? r->text + delta : NULL;
    return (litryn_publishing_page_view){.definition = p,
                                         .id = r->occurrence && text ? text->id : p->own_id,
                                         .label = text ? text->label : NULL,
                                         .number = text ? text->number : 0,
                                         .occurrence =
                                             r->occurrence ? r->occurrence + (unsigned)delta : 0,
                                         .first_instance = b->first_instance,
                                         .instance_count = b->instance_count,
                                         .first_copy = b->first_copy + cycle * span->copies,
                                         .first_layer = b->first_layer,
                                         .layer_count = b->layer_count,
                                         .body_layer = b->body_layer};
}

/* Only a derived name can refer to an occurrence. Its suffix selects at
 * most one candidate per flow. The whole current id must still match. */
static unsigned occurrence_hint(const char *id)
{
    const char *suffix = *id == '@' ? strrchr(id, '/') : NULL;
    unsigned n = 0;
    while (suffix && *++suffix)
    {
        const unsigned digit = (unsigned)(*suffix - '0');
        if (digit > 9 || n > (LITRYN_PUBLISHING_PAGE_NUMBERS - digit) / 10)
        {
            return 0;
        }
        n = n * 10 + digit;
    }
    return n;
}

size_t litryn_publish_page_index(const litryn_publishing *m, const char *id)
{
    if (!id || !*id)
    {
        return SIZE_MAX;
    }
    const unsigned occurrence = occurrence_hint(id);
    const litryn_publishing_page *pages = m->pages.data;
    for (size_t i = 0; i < m->pages.length; i += pages[i].run.period)
    {
        const litryn_publishing_page_run *r = &pages[i].run;
        if (!r->occurrence)
        {
            if (!strcmp(pages[i].own_id, id))
            {
                return r->first;
            }
        }
        else if (occurrence >= r->occurrence)
        {
            const size_t j = occurrence - r->occurrence;
            if (j < r->count && !strcmp(r->text[j].id, id))
            {
                return r->first + j;
            }
        }
    }
    return SIZE_MAX;
}
