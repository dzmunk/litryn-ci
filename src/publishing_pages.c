/* Page order, occurrence positions, numbering and the frames they generate. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <limits.h>
#include <string.h>

/* The page of a flow's occurrence `occurrence` (one-based). */
size_t litryn_publish_occurrence_page(const litryn_publishing *m, size_t sequence,
                                      unsigned occurrence)
{
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + sequence;
    const page_gap *gaps = m->page_gaps.data;
    size_t lo = 0;
    size_t hi = t->gap_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (gaps[t->first_gap + mid].after < occurrence)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t preceding = lo ? gaps[t->first_gap + lo - 1].preceding : 0;
    return t->first_page + (occurrence - 1) + preceding;
}

/* What composition found a break to make of flow `sequence`'s occurrence (its marks are ordered,
 * litryn_publishing_occurrences): LITRYN_PUBLISHING_PAGE_OPENED, _BLANK, or zero. */
static unsigned char occurrence_opening(const collector *c, size_t sequence, unsigned occurrence)
{
    const litryn_publishing_occurrences *o = c->occurrences;
    size_t low = 0;
    size_t high = o && o->marks ? o->mark_count : 0;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const litryn_publishing_page_mark *k = &o->marks[mid];
        if (k->sequence == sequence && k->occurrence == occurrence)
        {
            return (unsigned char)k->kind;
        }
        if (k->sequence < sequence || (k->sequence == sequence && k->occurrence < occurrence))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return 0;
}

static litryn_result generated_page(collector *c, size_t sequence, const char *stem,
                                    unsigned occurrence)
{
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)c->model->sequences.data + sequence;
    if (c->model->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.id = "",
                                .width = t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                .height = t->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT],
                                .sequence = sequence,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .occurrence = occurrence,
                                .opening = occurrence_opening(c, sequence, occurrence),
                                .owner = t->owner};
    memcpy(p.margins, t->lengths + LITRYN_PUBLISHING_MARGIN_TOP, sizeof(p.margins));
    memcpy(p.bleed, t->bleed, sizeof(p.bleed));
    {
        const litryn_publishing_edges *slug[] = {&c->model->document_slug};
        litryn_publish_edges_for(
            slug, 1, c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE,
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}}, p.slug);
    }
    TRY(litryn_publish_held_numbered(c->model, stem, occurrence, &p.id));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&c->model->pages, &p, 1);
}

/* The blank page before root spread `first`'s first page, on its paper: no content and no
 * decorations, never source. */
static litryn_result spread_blank(collector *c, const litryn_publishing_page *first)
{
    litryn_publishing *m = c->model;
    if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.id = "",
                                .width = first->width,
                                .height = first->height,
                                .own_origin = first->spread,
                                .declaration = first->spread,
                                .sequence = SIZE_MAX,
                                .owner = first->owner,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .opening = LITRYN_PUBLISHING_PAGE_BLANK,
                                .bleed_edges = first->bleed_edges,
                                .margin_edges = first->margin_edges};
    memcpy(p.margins, first->margins, sizeof(p.margins));
    memcpy(p.bleed, first->bleed, sizeof(p.bleed));
    memcpy(p.slug, first->slug, sizeof(p.slug));
    size_t blanks = 0;
    const litryn_publishing_page *pages = m->pages.data;
    for (size_t k = 0; k < m->pages.length; ++k)
    {
        blanks += pages[k].sequence == SIZE_MAX && pages[k].opening == LITRYN_PUBLISHING_PAGE_BLANK;
    }
    TRY(litryn_publish_held_numbered(m, "@blank", blanks + 1, &p.id));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&m->pages, &p, 1);
}

/* Translate declared page indices only while the matching map is alive. */
static litryn_result remap_declared_pages(litryn_publishing *m, const size_t *map, size_t count)
{
    litryn_publishing_frame *frames = m->frames.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (frames[i].sequence == SIZE_MAX && (!map || frames[i].page >= count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        frames[i].page =
            frames[i].sequence != SIZE_MAX
                ? litryn_publish_occurrence_page(m, frames[i].sequence, frames[i].occurrence)
                : map[frames[i].page];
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
    m->page_gaps.length = 0;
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
    const litryn_publishing_page *written = declared.data;
    size_t slot = 0; /* Declared pages placed so far: a flow's `position` counts these. */
    for (size_t at = 0; r == LITRYN_OK && at <= declared.length; ++at)
    {
        /* A page written inside a paginate's text is placed with that flow, below. */
        if (at < declared.length && written[at].inserted)
        {
            continue;
        }
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            if (sequences[i].position != slot)
            {
                continue;
            }
            sequences[i].first_page = sequences[i].occurrences ? m->pages.length : SIZE_MAX;
            sequences[i].first_gap = m->page_gaps.length;
            sequences[i].gap_count = 0;
            /* Its pages are named `@id/occurrence`. */
            const char *parts[] = {"@", sequences[i].id, "/"};
            const char *stem = NULL;
            r = sequences[i].occurrences ? litryn_publish_held_join(m, parts, 3, &stem) : r;
            /* A spread written in its text waits for a left page with a binding (LANGUAGE §4
             * rule 3): it and what follows it in source then stand after a later occurrence. */
            unsigned wait = 0;
            for (unsigned n = 0; r == LITRYN_OK && n < sequences[i].occurrences; ++n)
            {
                const unsigned k = n + 1;
                r = generated_page(c, i, stem, k);
                const size_t next = m->pages.length;
                /* Then the pages written in its text whose position falls on this occurrence. */
                size_t ordinal = 0;
                for (size_t j = 0; r == LITRYN_OK && j < declared.length; ++j)
                {
                    if (!written[j].inserted)
                    {
                        continue;
                    }
                    const size_t mine = ordinal++;
                    if (written[j].inserted != i + 1)
                    {
                        continue;
                    }
                    unsigned after = c->occurrences && c->occurrences->after &&
                                             mine < c->occurrences->after_count
                                         ? c->occurrences->after[mine]
                                         : 0;
                    if (!after || after > sequences[i].occurrences)
                    {
                        after = sequences[i].occurrences;
                    }
                    after = after < wait ? wait : after;
                    if (after != k)
                    {
                        continue;
                    }
                    if (m->binding && written[j].spread.length &&
                        (m->pages.length % 2 == 0) != m->first_page_left)
                    {
                        if (k < sequences[i].occurrences)
                        {
                            /* Its text fills the next page first. */
                            wait = k + 1;
                            continue;
                        }
                        /* The text ends on a page before a right one: one blank page. */
                        r = spread_blank(c, written + j);
                        if (r != LITRYN_OK)
                        {
                            break;
                        }
                    }
                    if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
                    {
                        r = LITRYN_ERROR_LIMIT;
                        break;
                    }
                    map[j] = m->pages.length;
                    r = litryn_vector_append(&m->pages, written + j, 1);
                }
                /* No occurrence follows a trailing insertion. */
                if (r == LITRYN_OK && m->pages.length != next && k < sequences[i].occurrences)
                {
                    const page_gap gap = {
                        .after = k, .preceding = m->pages.length - sequences[i].first_page - k};
                    r = litryn_vector_append(&m->page_gaps, &gap, 1);
                    if (r == LITRYN_OK)
                    {
                        ++sequences[i].gap_count;
                    }
                }
            }
        }
        if (r == LITRYN_OK && at < declared.length)
        {
            ++slot;
            /* With a binding a root spread starts on a left page: one blank page before it when
             * it would start on a right one (LANGUAGE §4 rule 3). */
            if (m->binding && written[at].spread.length &&
                (m->pages.length % 2 == 0) != m->first_page_left)
            {
                r = spread_blank(c, written + at);
                if (r != LITRYN_OK)
                {
                    break;
                }
            }
            if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            map[at] = m->pages.length;
            r = litryn_vector_append(&m->pages, (const litryn_publishing_page *)declared.data + at,
                                     1);
        }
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
    /* With a binding, a page's side follows from its place (LANGUAGE §7), and its margins are
     * those of its side. */
    {
        litryn_publishing_page *all = m->pages.data;
        const litryn_publishing_sequence *flows = m->sequences.data;
        for (size_t k = 0; m->binding && k < m->pages.length; ++k)
        {
            all[k].side = (k % 2 == 0) != m->first_page_left ? LITRYN_PUBLISHING_SIDE_RIGHT
                                                             : LITRYN_PUBLISHING_SIDE_LEFT;
            const size_t flow = all[k].sequence != SIZE_MAX ? all[k].sequence
                                : all[k].inserted           ? all[k].inserted - 1
                                                            : SIZE_MAX;
            const litryn_publishing_edges *levels[] = {
                &m->document_margin, flow != SIZE_MAX ? &flows[flow].margin_edges : NULL,
                all[k].sequence == SIZE_MAX ? &all[k].margin_edges : NULL};
            litryn_publish_margins_for(levels, 3, all[k].side, all[k].width, all[k].height,
                                       all[k].margins);
            /* Its bleed and slug by edge too: inside and outside follow the side. */
            const litryn_publishing_edges *bleeds[] = {
                &m->document_bleed, flow != SIZE_MAX ? &flows[flow].bleed_edges : NULL,
                all[k].sequence == SIZE_MAX ? &all[k].bleed_edges : NULL};
            const litryn_publishing_edges *slug[] = {&m->document_slug};
            const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
            litryn_publish_edges_for(bleeds, 3, all[k].side, zero, all[k].bleed);
            litryn_publish_edges_for(slug, 1, all[k].side, zero, all[k].slug);
            litryn_publish_spine_bleed(all[k].spine, all[k].bleed);
        }
        /* A page's leaf placed by `area:` was read as on a right page: on a left page it takes
         * that box of its own side (LANGUAGE §5, §7). */
        litryn_publishing_frame *placed_frames = m->frames.data;
        for (size_t i = 0; m->binding && i < m->frames.length; ++i)
        {
            litryn_publishing_frame *f = placed_frames + i;
            if (f->area && !f->generated && !litryn_publish_in_artwork(m, f->node) &&
                f->page < m->pages.length && all[f->page].side == LITRYN_PUBLISHING_SIDE_LEFT &&
                !litryn_publish_area_rect(f->area, all[f->page].width, all[f->page].height,
                                          all[f->page].bleed, all[f->page].margins, f->lengths))
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
        }
        litryn_publishing_graphic *placed_graphics = m->graphics.data;
        for (size_t i = 0; m->binding && i < m->graphics.length; ++i)
        {
            litryn_publishing_graphic *g = placed_graphics + i;
            if (g->area && !litryn_publish_in_artwork(m, g->node) && g->page < m->pages.length &&
                all[g->page].side == LITRYN_PUBLISHING_SIDE_LEFT &&
                !litryn_publish_area_rect(g->area, all[g->page].width, all[g->page].height,
                                          all[g->page].bleed, all[g->page].margins, g->lengths))
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
        }
    }
    /* Page numbers (LANGUAGE §7): every page counts, in page order, from 1; a producer's
     * `start:` sets the count at its first page; the numbering is the page's own, else its
     * paginate's, else the document's, else arabic. */
    {
        litryn_publishing_page *all = m->pages.data;
        const litryn_publishing_sequence *flows = m->sequences.data;
        unsigned number = 0;
        for (size_t k = 0; k < m->pages.length; ++k)
        {
            litryn_publishing_page *page = all + k;
            const size_t flow = page->sequence != SIZE_MAX ? page->sequence
                                : page->inserted           ? page->inserted - 1
                                                           : SIZE_MAX;
            const litryn_publishing_numbering *own =
                page->sequence == SIZE_MAX ? &page->numbering : NULL;
            const litryn_publishing_numbering *chosen =
                own && own->style                                 ? own
                : flow != SIZE_MAX && flows[flow].numbering.style ? &flows[flow].numbering
                : m->document_numbering.style                     ? &m->document_numbering
                                                                  : NULL;
            const litryn_publishing_numbering arabic = {.style =
                                                            LITRYN_PUBLISHING_NUMBERING_ARABIC};
            const unsigned start = own && own->start ? own->start
                                   : page->sequence != SIZE_MAX && page->occurrence == 1
                                       ? flows[page->sequence].numbering.start
                                       : 0;
            /* A page number holds 4294967295 at most, and numbers nothing past it. */
            number = start ? start : number < UINT_MAX ? number + 1 : number;
            const litryn_publishing_numbering *format = chosen ? chosen : &arabic;
            page->number = number;
            page->label_style = format->style;
            page->label_prefix = format->prefix_length;
            TRY(litryn_publish_page_label(m, format, number, &page->label));
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_publishing_sequence *t = sequences + i;
        if (!t->occurrences)
        {
            continue;
        }
        litryn_quantity_length width = {0};
        litryn_quantity_length height = {0};
        if (!litryn_publish_sequence_body(t, &width, &height))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_story *story = (litryn_publishing_story *)m->stories.data + t->story;
        size_t last = story->first_frame;
        for (size_t at = last; at != SIZE_MAX;
             at = ((litryn_publishing_frame *)m->frames.data)[at].next)
        {
            last = at;
        }
        /* One text area a page: the page minus the flow's margins, in its columns. */
        t->first_frame = m->frames.length;
        const page_gap *gaps = m->page_gaps.data;
        size_t gap = 0;
        size_t preceding = 0;
        for (unsigned n = 0; n < t->occurrences; ++n)
        {
            if (gap < t->gap_count && gaps[t->first_gap + gap].after == n)
            {
                preceding = gaps[t->first_gap + gap].preceding;
                ++gap;
            }
            const unsigned k = n + 1;
            const size_t on = t->first_page + n + preceding;
            /* A blank page a side break inserts carries nothing, column rules included. */
            const bool blank = ((const litryn_publishing_page *)m->pages.data)[on].opening ==
                               LITRYN_PUBLISHING_PAGE_BLANK;
            litryn_publishing_frame g = {.id = "",
                                         .page_id = "",
                                         .story_id = "",
                                         .next_id = "",
                                         .shape_id = "",
                                         .page = on,
                                         .story = t->story,
                                         .next = m->frames.length + 1,
                                         .sequence = i,
                                         .occurrence = k,
                                         .generated = true,
                                         .columns = t->columns,
                                         .column_balance = t->column_balance,
                                         .rule_box = blank ? 0 : t->rule_box,
                                         .node = SIZE_MAX};
            /* The occurrence's frame is named as its page is, `@id/occurrence`. */
            g.page_id = ((const litryn_publishing_page *)m->pages.data)[g.page].id;
            g.id = g.page_id;
            g.story_id = story->id;
            /* On a left page the side's margins: inside and outside trade places. */
            const bool left = ((const litryn_publishing_page *)m->pages.data)[g.page].side ==
                              LITRYN_PUBLISHING_SIDE_LEFT;
            const litryn_quantity_length *margins =
                left ? t->margins_left : t->lengths + LITRYN_PUBLISHING_MARGIN_TOP;
            litryn_quantity_length measure = width;
            if (left && !(litryn_publish_difference(t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                                    margins[3], &measure) &&
                          litryn_publish_difference(measure, margins[1], &measure)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            g.lengths[LITRYN_PUBLISHING_X] = margins[3];
            g.lengths[LITRYN_PUBLISHING_Y] = t->lengths[LITRYN_PUBLISHING_MARGIN_TOP];
            g.lengths[LITRYN_PUBLISHING_WIDTH] = measure;
            g.lengths[LITRYN_PUBLISHING_HEIGHT] = height;
            g.lengths[LITRYN_PUBLISHING_INSET] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            g.lengths[LITRYN_PUBLISHING_GUTTER] = t->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER];
            TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&m->frames, &g, 1));
        }
        if (m->frames.length > t->first_frame)
        {
            ((litryn_publishing_frame *)m->frames.data)[m->frames.length - 1].next = SIZE_MAX;
        }
        litryn_publishing_frame *all = m->frames.data;
        if (last == SIZE_MAX)
        {
            story->first_frame = t->first_frame;
        }
        else
        {
            all[last].next = t->first_frame;
        }
    }
    return LITRYN_OK;
}
