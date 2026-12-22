/* Page layout once physical order is known. */
#include "litryn/vector.h"
#include "publishing_internal.h"

static litryn_result page_sides(collector *c)
{
    litryn_publishing *m = c->model;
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
    return LITRYN_OK;
}

/* Place the body frames at the resolved occurrences. */
litryn_result litryn_publish_page_layout(collector *c)
{
    litryn_publishing *m = c->model;
    TRY(page_sides(c));
    TRY(litryn_publish_page_text(c));
    if (m->generated_frame_count > SIZE_MAX - m->frames.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve_exact(&m->frames, m->frames.length + m->generated_frame_count));
    litryn_publishing_sequence *sequences = m->sequences.data;
    const size_t count = m->sequences.length;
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
        litryn_quantity_length left_width = width;
        if (m->binding && !(litryn_publish_difference(t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                                      t->margins_left[3], &left_width) &&
                            litryn_publish_difference(left_width, t->margins_left[1], &left_width)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t sets[2] = {SIZE_MAX, SIZE_MAX};
        for (size_t j = 0; j <= t->boundary_count; ++j)
        {
            const occurrence_range range = litryn_publish_occurrence_range(m, t, j);
            /* A side break's blank carries no column rule. */
            const bool blank = range.opening == LITRYN_PUBLISHING_PAGE_BLANK;
            for (unsigned n = 0; n < range.count; ++n)
            {
                const unsigned k = range.offset + n + 1;
                const size_t on = range.page + n;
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
                g.lengths[LITRYN_PUBLISHING_X] = margins[3];
                g.lengths[LITRYN_PUBLISHING_Y] = t->lengths[LITRYN_PUBLISHING_MARGIN_TOP];
                g.lengths[LITRYN_PUBLISHING_WIDTH] = left ? left_width : width;
                g.lengths[LITRYN_PUBLISHING_HEIGHT] = height;
                g.lengths[LITRYN_PUBLISHING_INSET] =
                    (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
                g.lengths[LITRYN_PUBLISHING_GUTTER] = t->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER];
                TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
                if (sets[left] == SIZE_MAX)
                {
                    TRY(litryn_publish_columns_add(m, &g, &sets[left]));
                    if (sets[!left] != SIZE_MAX)
                    {
                        column_set *other = (column_set *)m->column_sets.data + sets[!left];
                        other->next = m->frames.length;
                    }
                }
                else
                {
                    column_set *set = (column_set *)m->column_sets.data + sets[left];
                    ++set->count;
                }
                g.column_set = sets[left];
                TRY(litryn_vector_push(&m->frames, &g, sizeof(g)));
            }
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
