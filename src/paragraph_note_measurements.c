#include "paragraph_optimizer_internal.h"
#include <string.h>

/* The virtual suffix is a single measurement of a paragraph range.
 * It carries no placement of the text or of the area on a page. */
void litryn_note_measurements_drop(litryn_note_measurements *m)
{
    if (!m || --m->references)
    {
        return;
    }
    litryn_vector_destroy(&m->tops);
    litryn_vector_destroy(&m->lanes);
    litryn_vector_destroy(&m->first);
    litryn_vector_destroy(&m->joins);
    litryn_vector_destroy(&m->request);
    litryn_vector_destroy(&m->groups);
    litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_note_measurements));
}

bool litryn_optimizer_simple_flow(const litryn_optimizer_builder *b)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return !b->request->line_measure_count && !b->band_flow &&
           (!f || (!f->cell_count && !f->split_count && !f->span_count && !f->anchor_count &&
                   !f->balance && !f->first_line_count && !f->cap_count));
}

bool litryn_note_measurements_match(const litryn_optimizer_builder *b,
                                    const litryn_note_measurements *m)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t count = f->note_body_count - b->notes_from;
    return m && m->request.length && litryn_optimizer_simple_flow(b) && m->gap == f->note_gap &&
           m->measure == litryn_optimizer_body_measure(f) && m->first.length == f->note_count + 1 &&
           m->request.length == b->reuse_request.length &&
           !memcmp(m->request.data, b->reuse_request.data, m->request.length) &&
           m->groups.length == count &&
           !memcmp(m->groups.data, f->note_bodies + b->notes_from, count * sizeof(unsigned));
}

litryn_result litryn_note_measurements_create(litryn_optimizer_builder *b, litryn_allocator a)
{
    litryn_note_measurements *m;
    litryn_result s =
        litryn_allocate(a, sizeof(*m), _Alignof(litryn_note_measurements), (void **)&m);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_paragraph_flow *f = b->request->flow;
    *m = (litryn_note_measurements){.allocator = a,
                                    .references = 1,
                                    .gap = f->note_gap,
                                    .measure = litryn_optimizer_body_measure(f)};
    b->notes = m;
    s = litryn_vector_init(&m->tops, a, sizeof(litryn_layout_unit), _Alignof(litryn_layout_unit));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&m->lanes, a, sizeof(litryn_note_lane), _Alignof(litryn_note_lane));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&m->first, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&m->joins, a, 1, 1);
    }
    if (s == LITRYN_OK && b->reuse_staging && litryn_optimizer_simple_flow(b))
    {
        s = litryn_vector_init(&m->request, a, 1, 1);
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&m->request, b->reuse_request.data, b->reuse_request.length);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_init(&m->groups, a, sizeof(unsigned), _Alignof(unsigned));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&m->groups, f->note_bodies + b->notes_from,
                                     f->note_body_count - b->notes_from);
        }
    }
    return s;
}

static bool equal(const litryn_vector *a, const litryn_vector *b, size_t width)
{
    return a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length * width));
}

bool litryn_note_measurements_equal(const litryn_note_measurements *a,
                                    const litryn_note_measurements *b)
{
    return a == b ||
           (a && b && a->gap == b->gap && a->measure == b->measure &&
            equal(&a->tops, &b->tops, sizeof(litryn_layout_unit)) &&
            equal(&a->lanes, &b->lanes, sizeof(litryn_note_lane)) &&
            equal(&a->first, &b->first, sizeof(size_t)) && equal(&a->joins, &b->joins, 1));
}
