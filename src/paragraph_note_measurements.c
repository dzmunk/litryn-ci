#include "paragraph_reuse_internal.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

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
    litryn_text_notes_destroy(&m->notes);
    litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_note_measurements));
}

static bool equal(const litryn_vector *a, const litryn_vector *b, size_t width)
{
    return a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length * width));
}

/* Whether they were made for as many notes as `now` has, each of as many paragraphs, where their
 * bodies have as many. */
static bool notes_alike(const litryn_note_measurements *m, const litryn_text_notes *now)
{
    const size_t count = litryn_text_notes_count(now);
    return litryn_text_notes_count(&m->notes) == count &&
           (!count ||
            litryn_text_notes_alike(&m->notes, 0, now, 0, m->paragraphs) == m->paragraphs);
}

bool litryn_note_measurements_equal(const litryn_note_measurements *a,
                                    const litryn_note_measurements *b)
{
    return a == b ||
           (a && b && a->gap == b->gap && a->measure == b->measure &&
            equal(&a->tops, &b->tops, sizeof(litryn_layout_unit)) &&
            equal(&a->lanes, &b->lanes, sizeof(litryn_note_lane)) &&
            equal(&a->first, &b->first, sizeof(size_t)) && equal(&a->joins, &b->joins, 1) &&
            a->paragraphs == b->paragraphs && notes_alike(a, &b->notes));
}

/* Lines [x, x + count) of `a` and [y, y + count) of `b`, each as high and going with the next. */
static bool lines_alike(const litryn_note_measurements *a, size_t x,
                        const litryn_note_measurements *b, size_t y, size_t count)
{
    const litryn_layout_unit *p = (const litryn_layout_unit *)a->tops.data + x;
    const litryn_layout_unit *q = (const litryn_layout_unit *)b->tops.data + y;
    for (size_t i = 1; i <= count; ++i)
    {
        if (p[i] - p[0] != q[i] - q[0])
        {
            return false;
        }
    }
    return !count || !memcmp((const unsigned char *)a->joins.data + x,
                             (const unsigned char *)b->joins.data + y, count);
}

bool litryn_note_alike(const litryn_note_measurements *a, size_t j,
                       const litryn_note_measurements *b, size_t k)
{
    if (!a || !b || j + 1 >= a->first.length || k + 1 >= b->first.length)
    {
        return false;
    }
    const size_t *p = (const size_t *)a->first.data + j;
    const size_t *q = (const size_t *)b->first.data + k;
    return p[1] - p[0] == q[1] - q[0] && lines_alike(a, p[0], b, q[0], p[1] - p[0]);
}

/* Whether the line before the first one owed goes with it by a keep, which gave way there. */
static bool gave(const litryn_note_measurements *m, const litryn_optimizer_cursor *at)
{
    return at->pending && litryn_note_joined(m, at->pending - 1) == LITRYN_NOTE_KEPT;
}

bool litryn_note_owed_alike(const litryn_note_measurements *a, const litryn_optimizer_cursor *x,
                            const litryn_note_measurements *b, const litryn_optimizer_cursor *y)
{
    const size_t owed = x->due - x->pending;
    if (!owed || y->due - y->pending != owed)
    {
        return y->due - y->pending == owed;
    }
    return a && b && x->due <= litryn_note_line_count(a) && y->due <= litryn_note_line_count(b) &&
           lines_alike(a, x->pending, b, y->pending, owed) &&
           (!x->held || gave(a, x) == gave(b, y));
}

static litryn_result create(litryn_optimizer_builder *b)
{
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_note_measurements *m;
    TRY(litryn_allocate(a, sizeof(*m), _Alignof(litryn_note_measurements), (void **)&m));
    *m = (litryn_note_measurements){.allocator = a,
                                    .references = 1,
                                    .gap = f->note_gap,
                                    .measure = litryn_optimizer_body_measure(b),
                                    .paragraphs = b->text.paragraph_count - b->notes_from};
    b->notes = m;
    const litryn_layout_unit top = 0;
    const litryn_note_lane lane = {0};
    TRY(litryn_vector_init(&m->tops, a, sizeof(top), _Alignof(litryn_layout_unit)));
    TRY(litryn_vector_init(&m->lanes, a, sizeof(lane), _Alignof(litryn_note_lane)));
    TRY(litryn_vector_init(&m->first, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&m->joins, a, 1, 1));
    TRY(litryn_vector_append(&m->tops, &top, 1));
    TRY(f->split_count ? litryn_vector_append(&m->lanes, &lane, 1) : LITRYN_OK);
    return litryn_text_notes_share(&m->notes, f->notes);
}

/* The last generation's measurement, held in place of the builder's own. */
static litryn_result lend(litryn_optimizer_builder *b)
{
    litryn_note_measurements *last = store_generation(b->request)->notes;
    if (last->references == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_note_measurements_drop(b->notes);
    b->notes = last;
    ++last->references;
    return LITRYN_OK;
}

/* Whether the last generation's measurement has as many notes, each of as many paragraphs, below
 * as high a gap. */
static bool grouped_alike(const litryn_optimizer_builder *b)
{
    const litryn_note_measurements *last = store_generation(b->request)->notes;
    const litryn_paragraph_flow *f = b->request->flow;
    return last->gap == f->note_gap &&
           last->paragraphs == b->text.paragraph_count - b->notes_from &&
           notes_alike(last, f->notes);
}

litryn_result litryn_note_measurements_begin(litryn_optimizer_builder *b, bool *lent)
{
    const litryn_note_measurements *last =
        litryn_optimizer_edits_hold(b) ? store_generation(b->request)->notes : NULL;
    b->notes_known = last && last->measure == litryn_optimizer_body_measure(b);
    *lent = b->notes_known && grouped_alike(b) &&
            !litryn_edit_index_meets(&b->edits, b->notes_from, b->text.paragraph_count);
    return *lent ? lend(b) : create(b);
}

litryn_result litryn_note_measurements_add(litryn_optimizer_builder *b, size_t pi, size_t lines,
                                           litryn_note_line_fn line, void *user)
{
    litryn_note_measurements *m = b->notes;
    const size_t note = litryn_text_notes_of(b->request->flow->notes, pi, &b->body_near);
    if (!note || note < m->first.length || note > m->first.length + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t begins = litryn_note_line_count(m);
    TRY(note > m->first.length ? litryn_vector_append(&m->first, &begins, 1) : LITRYN_OK);
    for (size_t n = 0; n < lines; ++n)
    {
        litryn_note_line l = {0};
        TRY(line(user, n, &l));
        litryn_layout_unit top = ((const litryn_layout_unit *)m->tops.data)[m->tops.length - 1];
        if (l.height > INT64_MAX - top)
        {
            return LITRYN_ERROR_LIMIT;
        }
        top += l.height;
        if (m->lanes.length)
        {
            litryn_note_lane *own = (litryn_note_lane *)m->lanes.data + m->lanes.length - 1;
            if (l.stacked > INT64_MAX - own->stacked)
            {
                return LITRYN_ERROR_LIMIT;
            }
            own->lane = l.lane;
            own->used = l.used;
            const litryn_note_lane next = {.stacked = own->stacked + l.stacked};
            TRY(litryn_vector_append(&m->lanes, &next, 1));
        }
        const unsigned char join = (unsigned char)l.join;
        TRY(litryn_vector_append(&m->tops, &top, 1));
        TRY(litryn_vector_append(&m->joins, &join, 1));
    }
    return LITRYN_OK;
}

/* A measurement's lines from its line `first` on. */
typedef struct known_lines
{
    const litryn_note_measurements *of;
    size_t first;
} known_lines;

static litryn_result known_line(void *user, size_t n, litryn_note_line *out)
{
    const known_lines *l = user;
    const litryn_note_measurements *m = l->of;
    const size_t at = l->first + n;
    if (at >= litryn_note_line_count(m))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_note_lane *lane =
        m->lanes.length ? (const litryn_note_lane *)m->lanes.data + at : NULL;
    out->height = litryn_note_height(m, at);
    out->join = litryn_note_joined(m, at);
    out->lane = lane ? lane->lane : 0;
    out->used = lane ? lane->used : 0;
    out->stacked = lane ? lane[1].stacked - lane->stacked : out->height;
    return LITRYN_OK;
}

/* The last generation's paragraphs from `was` on, the bodies' first there at `text`, are those from
 * `pi` up to `past`, with the lines measured there. */
static litryn_result measured_again(litryn_optimizer_builder *b, size_t pi, size_t past, size_t was,
                                    size_t text)
{
    const litryn_plan_generation *last = store_generation(b->request);
    size_t before[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(last->plans, text, before);
    litryn_driver_cursor c;
    TRY(litryn_driver_cursor_begin(last->plans, was, &c));
    for (; pi < past; ++pi)
    {
        litryn_driver_chunk plan;
        if (!litryn_driver_cursor_chunk(&c, &plan))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        known_lines lines = {.of = last->notes,
                             .first = plan.base[LITRYN_PLAN_LINES] - before[LITRYN_PLAN_LINES]};
        TRY(litryn_note_measurements_add(b, pi, plan.count[LITRYN_PLAN_LINES], known_line, &lines));
        litryn_driver_cursor_next(&c);
    }
    return LITRYN_OK;
}

litryn_result litryn_note_measurements_keep(litryn_optimizer_builder *b, size_t pi, size_t *past,
                                            bool *kept)
{
    const size_t end = b->text.paragraph_count;
    *past = end;
    *kept = false;
    if (!b->notes_known)
    {
        return LITRYN_OK;
    }
    const litryn_text_notes *notes = b->request->flow->notes;
    const size_t note = litryn_text_notes_of(notes, pi, &b->body_near);
    size_t edit = 0;
    const size_t was = litryn_edit_index_last(&b->edits, pi, &edit);
    size_t to = pi + 1;
    if (was == SIZE_MAX)
    {
        const litryn_edit_range *made = &b->edits.range[edit];
        to = made->start + b->edits.moved[edit] + made->length;
    }
    else
    {
        const litryn_plan_generation *last = store_generation(b->request);
        const litryn_text_notes *had = &last->notes->notes;
        const size_t text = last_count(last) - last->notes->paragraphs;
        if (was < text)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* No body: a paragraph of the text. */
        }
        const litryn_edit_gap gap = litryn_edit_index_gap(
            &b->edits, litryn_edit_index_begun(&b->edits, was), last_count(last));
        /* A lent measurement is an older text's, whose bodies may have begun at another paragraph.
         * From one that began a note: as far as both are parted alike, whole notes. */
        const size_t there = litryn_text_notes_body(had, 0).paragraph + (was - text);
        litryn_blocks_place near = {0};
        size_t whole = pi;
        if (litryn_text_notes_begins(had, there, &near))
        {
            whole += litryn_text_notes_alike(had, litryn_text_notes_of(had, there, &near) - 1,
                                             notes, note - 1, gap.to + gap.count - pi);
            whole = whole < end ? litryn_text_notes_body(
                                      notes, litryn_text_notes_of(notes, whole, &b->body_near) - 1)
                                      .paragraph
                                : end;
        }
        *kept = whole > pi;
        if (*kept)
        {
            *past = whole;
            return measured_again(b, pi, whole, was, text);
        }
    }
    /* And on to the next note. */
    const size_t in = litryn_text_notes_of(notes, to - 1, &b->body_near);
    *past = in < litryn_text_notes_count(notes) ? litryn_text_notes_body(notes, in).paragraph : end;
    return LITRYN_OK;
}

litryn_result litryn_note_measurements_end(litryn_optimizer_builder *b)
{
    litryn_note_measurements *m = b->notes;
    const size_t notes = b->request->flow->note_count;
    const size_t end = litryn_note_line_count(m);
    if (m->first.length != notes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(&m->first, &end, 1));
    const size_t *first = m->first.data;
    for (size_t k = 0; k < notes; ++k)
    {
        if (first[k + 1] <= first[k])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Each note has a line: its marker's. */
        }
    }
    return b->notes_known && grouped_alike(b) &&
                   litryn_note_measurements_equal(m, store_generation(b->request)->notes)
               ? lend(b)
               : LITRYN_OK;
}
