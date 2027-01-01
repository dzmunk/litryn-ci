/* Page layout once physical order is known. */
#include "litryn/vector.h"
#include "publishing_internal.h"

static litryn_result place_area_leaves(collector *c)
{
    litryn_publishing *m = c->model;
    /* A page's leaf placed by `area:` was read as on a right page: on a left page it takes
     * that box of its own side (LANGUAGE §5, §7). */
    litryn_publishing_frame *placed_frames = m->frames.data;
    for (size_t i = 0; m->binding && i < m->frames.length; ++i)
    {
        litryn_publishing_frame *f = placed_frames + i;
        if (f->area && !f->generated && !litryn_publish_in_artwork(m, f->node) &&
            f->own_page < m->page_count &&
            litryn_publish_page_side(m, f->own_page) == LITRYN_PUBLISHING_SIDE_LEFT)
        {
            const litryn_publishing_paper *paper =
                litryn_publishing_page_definition_at(m, f->own_page)->paper;
            if (!litryn_publish_area_rect(f->area, paper->width, paper->height, paper->bleed,
                                          paper->margins, f->lengths))
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
        }
    }
    litryn_publishing_graphic *placed_graphics = m->graphics.data;
    for (size_t i = 0; m->binding && i < m->graphics.length; ++i)
    {
        litryn_publishing_graphic *g = placed_graphics + i;
        if (g->area && !litryn_publish_in_artwork(m, g->node) && g->page < m->page_count &&
            litryn_publish_page_side(m, g->page) == LITRYN_PUBLISHING_SIDE_LEFT)
        {
            const litryn_publishing_paper *paper =
                litryn_publishing_page_definition_at(m, g->page)->paper;
            if (!litryn_publish_area_rect(g->area, paper->width, paper->height, paper->bleed,
                                          paper->margins, g->lengths))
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
    TRY(place_area_leaves(c));
    TRY(litryn_publish_page_text(c));
    if (m->generated_frame_count > SIZE_MAX - m->frames.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t next_frame = m->frames.length;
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
             at = ((litryn_publishing_frame *)m->frames.data)[at].own_next)
        {
            last = at;
        }
        /* One text area a page: the page minus the flow's margins, in its columns. */
        t->first_frame = next_frame;
        next_frame += t->occurrences;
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
            /* A contiguous range alternates sides when bound. Count
             * uses of each side without visiting individual occurrences. */
            const unsigned period = m->binding ? 2 : 1;
            for (unsigned n = 0; n < period && n < range.count; ++n)
            {
                const size_t on = range.page + n;
                const bool left = litryn_publish_page_side(m, on) == LITRYN_PUBLISHING_SIDE_LEFT;
                const size_t uses = 1 + (range.count - 1 - n) / period;
                if (sets[left] != SIZE_MAX)
                {
                    column_set *set = (column_set *)m->column_sets.data + sets[left];
                    set->count += uses;
                    continue;
                }
                litryn_publishing_frame g = {.own_id = "",
                                             .own_page_id = "",
                                             .story_id = "",
                                             .next_id = "",
                                             .shape_id = "",
                                             .own_page = on,
                                             .story = t->story,
                                             .own_next = SIZE_MAX,
                                             .sequence = i,

                                             .generated = true,
                                             .columns = t->columns,
                                             .column_balance = t->column_balance,

                                             .node = SIZE_MAX};
                g.story_id = story->id;
                const litryn_quantity_length *margins =
                    left ? t->margins_left : t->lengths + LITRYN_PUBLISHING_MARGIN_TOP;
                g.lengths[LITRYN_PUBLISHING_X] = margins[3];
                g.lengths[LITRYN_PUBLISHING_Y] = t->lengths[LITRYN_PUBLISHING_MARGIN_TOP];
                g.lengths[LITRYN_PUBLISHING_WIDTH] = left ? left_width : width;
                g.lengths[LITRYN_PUBLISHING_HEIGHT] = height;
                for (size_t k = LITRYN_PUBLISHING_INSET_TOP; k <= LITRYN_PUBLISHING_INSET_LEFT; ++k)
                {
                    g.lengths[k] =
                        (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
                }
                g.lengths[LITRYN_PUBLISHING_GUTTER] = t->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER];
                TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
                TRY(litryn_publish_columns_add(m, &g, &sets[left]));
                column_set *columns = m->column_sets.data;
                columns[sets[left]].count = uses;
                if (sets[!left] != SIZE_MAX)
                {
                    columns[sets[!left]].next = t->first_frame + range.offset + n;
                }
                g.column_set = sets[left];
                TRY(litryn_vector_push(&m->body_frames, &g, sizeof(g)));
            }
        }
        litryn_publishing_frame *all = m->frames.data;
        if (last == SIZE_MAX)
        {
            story->first_frame = t->first_frame;
        }
        else
        {
            all[last].own_next = t->first_frame;
        }
    }
    return next_frame == litryn_publish_frame_count(m) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}
