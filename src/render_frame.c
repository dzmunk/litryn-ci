#include "render_frame.h"
#include <string.h>

struct litryn_render_frame
{
    litryn_allocator allocator;
    litryn_text_display *display;
    litryn_evaluated_view *semantics;
};

litryn_result litryn_render_frame_create(litryn_allocator a, litryn_text_display *display,
                                         litryn_evaluated_view *semantics,
                                         const litryn_text_itemization *input,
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
    status = litryn_evaluated_get(semantics, &s);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (d.publication != s.identity.publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < d.line_count; ++i)
    {
        if (d.lines[i].paragraph >= s.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < d.mapping_count; ++i)
    {
        const litryn_line_compose_mapping *m = &d.mappings[i];
        if (m->line >= d.line_count || m->logical_start > s.text_length ||
            m->logical_length > s.text_length - m->logical_start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *p = &s.paragraphs[d.lines[m->line].paragraph];
        if (m->logical_start < p->logical_start ||
            m->logical_start - p->logical_start > p->logical_length ||
            m->logical_length > p->logical_length - (m->logical_start - p->logical_start))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (m->origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL &&
            (m->display_length != m->logical_length ||
             (m->logical_length &&
              memcmp(d.display + m->display_start, s.text + m->logical_start, m->logical_length))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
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
