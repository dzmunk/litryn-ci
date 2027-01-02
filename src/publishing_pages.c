/* Page order and occurrence positions. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <string.h>

occurrence_range litryn_publish_occurrence_range(const litryn_publishing *model,
                                                 const litryn_publishing_sequence *flow,
                                                 size_t index)
{
    const page_boundary *boundaries = model->page_boundaries.data;
    const size_t at = flow->first_boundary + index;
    const unsigned offset = index ? boundaries[at - 1].after : 0;
    const size_t preceding = index ? boundaries[at - 1].preceding : 0;
    const unsigned end = index < flow->boundary_count ? boundaries[at].after : flow->occurrences;
    return (occurrence_range){.page = flow->first_page + offset + preceding,
                              .offset = offset,
                              .count = end - offset,
                              .opening = index ? boundaries[at - 1].opening : flow->first_opening};
}

/* A drawn object belongs to a written page or to artwork. On generated pages
 * artwork can wrap through decorations, selected by first occurrence and side
 * (node_placed). Objects in text can interrupt that pattern on any page. */
static unsigned body_count(const litryn_publishing *m, size_t page, unsigned occurrence,
                           unsigned remaining)
{
    if (occurrence == 1 && m->placements.length && m->object_wraps.blocks)
    {
        return 1;
    }
    if (m->anchor_pages.length)
    {
        const litryn_publishing_anchor_range anchors = litryn_publishing_page_anchors(m, page);
        if (anchors.count)
        {
            return 1;
        }
        if (anchors.next - page < remaining)
        {
            return (unsigned)(anchors.next - page);
        }
    }
    return remaining;
}

litryn_publishing_geometry_range litryn_publishing_geometry_at(const litryn_publishing *m,
                                                               litryn_publishing_geometry_kind kind,
                                                               size_t page, size_t *boundary)
{
    if (!m || !boundary || page >= m->page_count ||
        (kind != LITRYN_PUBLISHING_PAPER_GEOMETRY && kind != LITRYN_PUBLISHING_BODY_GEOMETRY) ||
        (kind == LITRYN_PUBLISHING_PAPER_GEOMETRY && m->stand))
    {
        return (litryn_publishing_geometry_range){0};
    }
    /* Pages of a flow in a row are a text's own in a row. */
    page = litryn_publishing_whole_page(&m, page);
    const litryn_publishing_page_view position = litryn_publishing_page_at(m, page);
    const litryn_publishing_page *p = position.definition;
    if (p->sequence == SIZE_MAX)
    {
        return kind == LITRYN_PUBLISHING_PAPER_GEOMETRY
                   ? (litryn_publishing_geometry_range){.count = 1, .period = 1}
                   : (litryn_publishing_geometry_range){0};
    }
    const litryn_publishing_sequence *flow =
        (const litryn_publishing_sequence *)m->sequences.data + p->sequence;
    const size_t index = position.occurrence == 1 ? 0 : *boundary;
    if (index > flow->boundary_count)
    {
        return (litryn_publishing_geometry_range){0};
    }
    const occurrence_range range = litryn_publish_occurrence_range(m, flow, index);
    if (page < range.page || page - range.page >= range.count ||
        range.count > m->page_count - range.page ||
        position.occurrence != range.offset + (page - range.page) + 1)
    {
        return (litryn_publishing_geometry_range){0};
    }
    const unsigned remaining = range.count - (unsigned)(page - range.page);
    const unsigned count = kind == LITRYN_PUBLISHING_BODY_GEOMETRY
                               ? body_count(m, page, position.occurrence, remaining)
                               : remaining;
    *boundary = count == remaining ? index + 1 : index;
    return (litryn_publishing_geometry_range){.count = count,
                                              .period = m->binding && count > 1 ? 2 : 1};
}

/* The page of a flow's occurrence `occurrence` (one-based). */
size_t litryn_publish_occurrence_page(const litryn_publishing *m, size_t sequence,
                                      unsigned occurrence)
{
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + sequence;
    const page_boundary *boundaries = m->page_boundaries.data;
    size_t lo = 0;
    size_t hi = t->boundary_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (boundaries[t->first_boundary + mid].after < occurrence)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const occurrence_range range = litryn_publish_occurrence_range(m, t, lo);
    return range.page + (occurrence - 1 - range.offset);
}

/* Ordered inputs to the page ranges. Each mark and each insertion is
 * consumed at most once, even when a spread has to wait for the other side. */
typedef struct page_order
{
    const litryn_publishing_page *written;
    size_t count, *map;
    size_t blanks, mark;
} page_order;

static litryn_result generated_pages(collector *c, size_t sequence, occurrence_range range,
                                     const litryn_publishing_paper **sides)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + sequence;
    if (range.count > LITRYN_PUBLISHING_PAGE_NUMBERS - m->page_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.own_id = "",
                                .sequence = sequence,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .opening = range.opening,
                                .owner = t->owner};
    const size_t samples = m->binding && range.count > 1 ? 2 : 1;
    p.run = (litryn_publishing_page_run){.first = range.page,
                                         .count = range.count,
                                         .period = samples,
                                         .occurrence = range.offset + 1,
                                         .layers = {.first = range.page, .count = range.count}};
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, samples));
    for (size_t n = 0; n < samples; ++n)
    {
        p.side = litryn_publish_page_side(m, range.page + n);
        const size_t side = p.side == LITRYN_PUBLISHING_SIDE_LEFT;
        if (!sides[side])
        {
            TRY(litryn_publish_bind_paper(m, &p, SIZE_MAX));
            sides[side] = p.paper;
        }
        p.paper = sides[side];
        TRY(litryn_vector_push(&m->pages, &p, sizeof(p)));
    }
    m->page_count += range.count;
    return LITRYN_OK;
}

static litryn_result single_page(litryn_publishing *m, litryn_publishing_page *p)
{
    p->run = (litryn_publishing_page_run){.first = m->page_count,
                                          .count = 1,
                                          .period = 1,
                                          .layers = {.first = m->page_count, .count = 1}};
    TRY(litryn_vector_append(&m->pages, p, 1));
    ++m->page_count;
    return LITRYN_OK;
}

/* The blank page before spread `first`'s first page, on its paper: no content and no
 * decorations, never source. */
static litryn_result spread_blank(collector *c, const litryn_publishing_page *first, size_t number)
{
    litryn_publishing *m = c->model;
    if (m->page_count >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.own_id = "",
                                .paper = first->paper,
                                .own_origin = first->spread,
                                .declaration = first->spread,
                                .sequence = SIZE_MAX,
                                .owner = first->owner,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .opening = LITRYN_PUBLISHING_PAGE_BLANK};
    TRY(litryn_publish_bind_paper(m, &p, SIZE_MAX));
    TRY(litryn_publish_held_numbered(m, "@blank", number, &p.own_id));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return single_page(m, &p);
}

static bool needs_left(const litryn_publishing *m, const litryn_publishing_page *p)
{
    return p->spread.length &&
           litryn_publish_page_side(m, m->page_count) == LITRYN_PUBLISHING_SIDE_RIGHT;
}

static litryn_result place_written(collector *c, page_order *order, size_t at)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_page *p = order->written + at;
    if (needs_left(m, p))
    {
        TRY(spread_blank(c, p, ++order->blanks));
    }
    if (m->page_count >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    order->map[at] = m->page_count;
    ((size_t *)m->page_places.data)[at] = m->pages.length;
    if (p->inserted)
    {
        TRY(litryn_vector_append(&m->insertions, order->map + at, 1));
    }
    litryn_publishing_page placed = *p;
    TRY(litryn_publish_bind_paper(m, &placed, at));
    return single_page(m, &placed);
}

static unsigned insertion_after(const litryn_publishing_occurrences *o, size_t index, unsigned end)
{
    const unsigned after = o && o->after && index < o->after_count ? o->after[index] : 0;
    return after && after < end ? after : end;
}

/* Return the longest stretch up to the next insertion with the same break
 * kind. Marks outside the current sizing pass do not apply. */
static occurrence_range next_range(const litryn_publishing_occurrences *o, page_order *order,
                                   size_t sequence, size_t page, unsigned offset, unsigned end)
{
    const size_t count = o && o->marks ? o->mark_count : 0;
    while (order->mark < count && o->marks[order->mark].sequence < sequence)
    {
        ++order->mark;
    }
    occurrence_range range = {.page = page, .offset = offset, .count = end - offset};
    if (order->mark < count && o->marks[order->mark].sequence == sequence)
    {
        const litryn_publishing_page_mark *first = o->marks + order->mark;
        if (first->occurrence == offset + 1)
        {
            range.opening = (unsigned char)first->kind;
            range.count = 1;
            ++order->mark;
            while (order->mark < count && range.count < end - offset)
            {
                const litryn_publishing_page_mark *mark = o->marks + order->mark;
                if (mark->sequence != sequence || mark->kind != range.opening ||
                    mark->occurrence != offset + range.count + 1)
                {
                    break;
                }
                ++range.count;
                ++order->mark;
            }
        }
        else if (first->occurrence <= end)
        {
            range.count = first->occurrence - offset - 1;
        }
    }
    return range;
}

/* The prefix before each range is all the information random access
 * and body layout need to bind the same occurrences to physical pages. */
static litryn_result place_flow(collector *c, page_order *order, size_t sequence)
{
    litryn_publishing *m = c->model;
    litryn_publishing_sequence *t = (litryn_publishing_sequence *)m->sequences.data + sequence;
    t->first_page = t->occurrences ? m->page_count : SIZE_MAX;
    t->first_boundary = m->page_boundaries.length;
    t->boundary_count = 0;
    if (!t->occurrences)
    {
        return LITRYN_OK;
    }
    unsigned offset = 0;
    unsigned char opening = 0;
    size_t placed = 0;
    const litryn_publishing_paper *sides[2] = {NULL, NULL};
    bool interrupted = false;
    while (offset < t->occurrences)
    {
        const unsigned end =
            placed < t->insertion_count
                ? insertion_after(c->occurrences, t->first_insertion + placed, t->occurrences)
                : t->occurrences;
        /* A spread waiting for a left page lets the text fill the next page. */
        const occurrence_range range = next_range(c->occurrences, order, sequence, m->page_count,
                                                  offset, end > offset ? end : offset + 1);
        if (!offset)
        {
            t->first_opening = range.opening;
        }
        else if (interrupted || opening != range.opening)
        {
            const page_boundary boundary = {.after = offset,
                                            .preceding = range.page - t->first_page - offset,
                                            .opening = range.opening};
            TRY(litryn_vector_append(&m->page_boundaries, &boundary, 1));
            ++t->boundary_count;
        }
        TRY(generated_pages(c, sequence, range, sides));
        offset += range.count;
        opening = range.opening;
        interrupted = false;
        while (placed < t->insertion_count)
        {
            const size_t mine = t->first_insertion + placed;
            if (insertion_after(c->occurrences, mine, t->occurrences) > offset)
            {
                break;
            }
            const size_t at = t->position + mine;
            if (at >= order->count || order->written[at].inserted != sequence + 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (offset < t->occurrences && needs_left(m, order->written + at))
            {
                break;
            }
            TRY(place_written(c, order, at));
            ++placed;
            interrupted = true;
        }
    }
    return LITRYN_OK;
}

/* Translate declared page indices only while the matching map is alive. */
static litryn_result remap_declared_pages(litryn_publishing *m, const size_t *map, size_t count)
{
    litryn_publishing_frame *frames = m->frames.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (frames[i].sequence == SIZE_MAX && (!map || frames[i].own_page >= count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        frames[i].own_page =
            frames[i].sequence != SIZE_MAX
                ? litryn_publish_occurrence_page(m, frames[i].sequence, frames[i].own_occurrence)
                : map[frames[i].own_page];
    }
    litryn_publishing_graphic *graphics = m->graphics.data;
    for (size_t i = 0; i < m->graphics.length; ++i)
    {
        if (litryn_publish_in_artwork(m, graphics[i].node))
        {
            continue;
        }
        if (graphics[i].sequence == SIZE_MAX && (!map || graphics[i].page >= count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        graphics[i].page =
            graphics[i].sequence != SIZE_MAX
                ? litryn_publish_occurrence_page(m, graphics[i].sequence, graphics[i].occurrence)
                : map[graphics[i].page];
    }
    litryn_publishing_image *images = m->images.data;
    for (size_t i = 0; i < m->images.length; ++i)
    {
        if (litryn_publish_in_artwork(m, images[i].node))
        {
            continue;
        }
        if (images[i].sequence == SIZE_MAX && (!map || images[i].page >= count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        images[i].page =
            images[i].sequence != SIZE_MAX
                ? litryn_publish_occurrence_page(m, images[i].sequence, images[i].occurrence)
                : map[images[i].page];
    }
    return LITRYN_OK;
}

/* Resolve occurrence counts, then rebuild page order with every flow's group at
 * its declaration position and append each flow's body frames. */
litryn_result litryn_publish_expand_pages(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_sequence *sequences = m->sequences.data;
    const litryn_publishing_story *stories = m->stories.data;
    const size_t count = m->sequences.length;
    const bool counted = c->occurrences && c->occurrences->counts;
    if (counted && c->occurrences->count != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Marks are ordered by flow and occurrence, each one kind, on a flow of this graph. */
    for (size_t i = 0; c->occurrences && c->occurrences->marks && i < c->occurrences->mark_count;
         ++i)
    {
        const litryn_publishing_page_mark *k = &c->occurrences->marks[i];
        const litryn_publishing_page_mark *before = i ? k - 1 : NULL;
        if (k->sequence >= count || !k->occurrence ||
            (k->kind != LITRYN_PUBLISHING_PAGE_OPENED && k->kind != LITRYN_PUBLISHING_PAGE_BLANK) ||
            (before && (before->sequence > k->sequence ||
                        (before->sequence == k->sequence && before->occurrence >= k->occurrence))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_publishing_sequence *t = sequences + i;
        t->minimum = stories[t->story].first_frame == SIZE_MAX;
        const unsigned floor = t->minimum;
        t->occurrences = floor;
        if (counted)
        {
            if (c->occurrences->counts[i] < floor)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            t->occurrences = c->occurrences->counts[i];
        }
    }
    m->page_boundaries.length = 0;
    m->insertions.length = 0;
    litryn_vector declared = m->pages;
    /* Every page must be numberable: refuse before generating any (DEVELOPMENT "No artificial
     * limits"). */
    size_t total = declared.length;
    for (size_t i = 0; i < count; ++i)
    {
        if (sequences[i].occurrences > LITRYN_PUBLISHING_PAGE_NUMBERS - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        total += sequences[i].occurrences;
    }
    /* Where each declared page lands among all pages, sized to them (DEVELOPMENT "No artificial
     * limits"). */
    TRY(litryn_publish_prepare_papers(m));
    size_t *map = NULL;
    if (declared.length > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t declared_count = declared.length;
    const size_t map_bytes = declared_count * sizeof(size_t);
    if (declared_count)
    {
        TRY(litryn_allocate(m->allocator, map_bytes, _Alignof(size_t), (void **)&map));
    }
    litryn_result r = litryn_vector_init(&m->pages, m->allocator, sizeof(litryn_publishing_page),
                                         _Alignof(litryn_publishing_page));
    if (r != LITRYN_OK)
    {
        m->pages = declared;
        if (map)
        {
            litryn_deallocate(m->allocator, map, map_bytes, _Alignof(size_t));
        }
        return r;
    }
    m->generated_frame_count = total - declared_count;
    /* Only the written rows are known before resolving side breaks. */
    r = litryn_vector_reserve(&m->pages, declared_count);
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&m->page_places, declared_count) : r;
    m->page_places.length = r == LITRYN_OK ? declared_count : 0;
    const litryn_publishing_page *written = declared.data;
    page_order order = {.written = written, .count = declared_count, .map = map};
    size_t flow = 0;
    size_t slot = 0; /* Declared pages placed so far: a flow's `position` counts these. */
    for (size_t at = 0; r == LITRYN_OK && at <= declared.length; ++at)
    {
        /* A page written inside a paginate's text is placed with that flow, below. */
        if (at < declared.length && written[at].inserted)
        {
            continue;
        }
        while (r == LITRYN_OK && flow < count && sequences[flow].position == slot)
        {
            r = place_flow(c, &order, flow++);
        }
        if (r == LITRYN_OK && at < declared.length)
        {
            ++slot;
            r = place_written(c, &order, at);
        }
    }
    if (r == LITRYN_OK && (flow != count || m->insertions.length != declared_count - slot))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_destroy(&declared);
    if (r == LITRYN_OK)
    {
        r = remap_declared_pages(m, map, declared_count);
    }
    if (map)
    {
        litryn_deallocate(m->allocator, map, map_bytes, _Alignof(size_t));
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    m->source_graphic_count = m->graphics.length;
    m->source_image_count = m->images.length;
    m->source_frame_count = m->frames.length;
    return litryn_publish_page_layout(c);
}
