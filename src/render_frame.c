#include "render_frame.h"
#include <string.h>

struct litryn_render_frame
{
    litryn_allocator allocator;
    litryn_text_display *display;
    litryn_evaluated_view *semantics;
};

/* Whether mapping i of a display names text of its line's paragraph, as the semantics hold it. */
static bool mapping_valid(const litryn_text_display_view *d, litryn_text_display_reader *read,
                          const litryn_evaluated_snapshot *s, size_t i)
{
    const litryn_line_compose_mapping m = litryn_text_display_read_mapping(read, i);
    if (m.line >= d->line_count || m.logical_start > s->text_length ||
        m.logical_length > s->text_length - m.logical_start)
    {
        return false;
    }
    const litryn_text_paragraph p_at =
        litryn_text_paragraph_get(&s->records, litryn_text_display_read_paragraph(read, m.line));
    const litryn_text_paragraph *p = &p_at;
    if (m.logical_start < p->logical_start ||
        m.logical_start - p->logical_start > p->logical_length ||
        m.logical_length > p->logical_length - (m.logical_start - p->logical_start))
    {
        return false;
    }
    if (m.origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL)
    {
        return true;
    }
    litryn_text_cursor at = {0};
    size_t held;
    for (size_t done = 0; done < m.logical_length; done += held)
    {
        const unsigned char *text =
            litryn_text_sequence_piece(s->records.chunks, litryn_text_view_cursor(&s->records, &at),
                                       m.logical_start + done, m.logical_length - done, &held);
        if (!held || !litryn_text_display_text_is(d, m.display_start + done, text, held))
        {
            return false;
        }
    }
    return m.display_length == m.logical_length;
}

litryn_result litryn_render_frame_create(litryn_allocator a, litryn_text_display *display,
                                         litryn_evaluated_view *semantics,
                                         const litryn_text_itemization *input, bool whole,
                                         litryn_render_frame **out)
{
    if (!out || litryn_text_display_validate_input(display, input) != LITRYN_OK ||
        litryn_evaluated_validate_input(semantics, input) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    litryn_result status = litryn_text_display_get(display, &d);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    status = litryn_evaluated_get(semantics, &s);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_text_near near = {0};
    s.records.near = &near; /* Its lines read their paragraphs in order. */
    if (d.publication != s.identity.publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = 0; p < d.page_count; ++p)
    {
        size_t least = 0;
        size_t most = 0;
        litryn_text_display_page_paragraphs(&d, p, &least, &most);
        if (least <= most && most >= s.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The display's mappings are the composition's first ones, those of its lines. */
    const litryn_line_compose_view *c = d.composition;
    const bool every = whole || !c->piece_count || !c->result;
    for (size_t i = 0; every && i < d.mapping_count; ++i)
    {
        if (!mapping_valid(&d, &d_read, &s, i))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t k = 0; !every && k < c->piece_count; ++k)
    {
        const litryn_line_compose_piece *piece = &c->pieces[k];
        const size_t end = piece->end[LITRYN_LINE_COMPOSE_MAPPINGS] < d.mapping_count
                               ? piece->end[LITRYN_LINE_COMPOSE_MAPPINGS]
                               : d.mapping_count;
        for (size_t i = piece->first[LITRYN_LINE_COMPOSE_MAPPINGS];
             piece->chunk == c->result && i < end; ++i)
        {
            if (!mapping_valid(&d, &d_read, &s, i))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_render_frame *r = NULL;
    status = litryn_allocate(a, sizeof(*r), _Alignof(litryn_render_frame), (void **)&r);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *r = (litryn_render_frame){a, display, semantics};
    *out = r;
    return LITRYN_OK;
}

void litryn_render_frame_destroy(litryn_render_frame *r)
{
    if (!r)
    {
        return;
    }
    litryn_text_display_destroy(r->display);
    litryn_evaluated_destroy(r->semantics);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_render_frame));
}

const litryn_text_display *litryn_render_frame_display(const litryn_render_frame *r)
{
    return r ? r->display : NULL;
}

const litryn_evaluated_view *litryn_render_frame_semantics(const litryn_render_frame *r)
{
    return r ? r->semantics : NULL;
}
