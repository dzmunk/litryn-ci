#include "frame_fit.h"
#include <string.h>

typedef struct search
{
    const litryn_frame_fit_request *q;
    litryn_frame_fit_plan *plan;
    litryn_vector proposal;
    const char *story; /* The thread's story id, its graph's (q->graph), whole. */
} search;

/* Exact bytes of the current source with ascending nonoverlapping edits applied. */
static litryn_result propose(search *m, const litryn_source_edit *edits, size_t count)
{
    litryn_vector *out = &m->proposal;
    out->length = 0;
    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_result r = litryn_vector_append(out, m->q->bytes + at, edits[i].start - at);
        if (r == LITRYN_OK && edits[i].insert_length)
        {
            r = litryn_vector_append(out, edits[i].insert, edits[i].insert_length);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        at = edits[i].start + edits[i].delete_length;
    }
    return litryn_vector_append(out, m->q->bytes + at, m->q->length - at);
}

/* One composition of the current proposal. A proposal that does not compose ends
 * the search with an outcome; only allocation-class failures are returned. */
static litryn_result measure(search *m, litryn_live_measurement *out, bool *stop)
{
    if (m->plan->probes == LITRYN_FRAME_FIT_PROBES)
    {
        m->plan->outcome = LITRYN_FRAME_FIT_WORK;
        *stop = true;
        return LITRYN_OK;
    }
    ++m->plan->probes;
    const litryn_result r =
        litryn_live_measure(m->q->live, m->proposal.data, m->proposal.length, m->story, out);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_ERROR_OVERFLOW)
    {
        return r;
    }
    if (r != LITRYN_OK || !out->found)
    {
        m->plan->outcome = LITRYN_FRAME_FIT_COMPOSITION;
        *stop = true;
    }
    return LITRYN_OK;
}

static litryn_quantity_length hundredths(litryn_u64 value)
{
    /* Reduced, so the planner writes a terminating decimal such as 2.35in. */
    litryn_u64 numerator = value;
    litryn_u64 denominator = LITRYN_FRAME_FIT_GRID;
    for (litryn_u64 factor = 2; factor <= 5; factor += 3)
    {
        while (numerator % factor == 0 && denominator % factor == 0)
        {
            numerator /= factor;
            denominator /= factor;
        }
    }
    return (litryn_quantity_length){.absolute = {numerator, denominator, false},
                                    .em = {0, 1, false}};
}

static bool to_grid(litryn_quantity_rational value, bool up, litryn_u64 *out)
{
    if (value.negative || !value.denominator ||
        value.numerator > UINT64_MAX / LITRYN_FRAME_FIT_GRID)
    {
        return false;
    }
    const litryn_u64 scaled = value.numerator * LITRYN_FRAME_FIT_GRID;
    *out = scaled / value.denominator + (up && scaled % value.denominator != 0);
    return true;
}

typedef struct height_edit
{
    litryn_publishing_geometry_plan plan;
    char bytes[128];
} height_edit;

static litryn_result height_plan(search *m, const litryn_publishing_view *view,
                                 const litryn_publishing_frame *tail, litryn_u64 height,
                                 height_edit *out)
{
    litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS];
    memcpy(values, tail->lengths, sizeof(values));
    values[LITRYN_PUBLISHING_HEIGHT] = hundredths(height);
    return litryn_publishing_frame_geometry(
        m->q->graph, litryn_live_source(m->q->live), view->source_id, m->q->revision, tail->own_id,
        1u << LITRYN_PUBLISHING_HEIGHT, values, out->bytes, sizeof(out->bytes), &out->plan);
}

static litryn_result probe_height(search *m, const litryn_publishing_view *view,
                                  const litryn_publishing_frame *tail, litryn_u64 height,
                                  bool *overset, bool *stop)
{
    height_edit edit;
    litryn_result r = height_plan(m, view, tail, height, &edit);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        m->plan->outcome = LITRYN_FRAME_FIT_SOURCE;
        *stop = true;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        r = propose(m, edit.plan.edits, edit.plan.count);
    }
    litryn_live_measurement measured = {0};
    if (r == LITRYN_OK)
    {
        r = measure(m, &measured, stop);
    }
    *overset = measured.overset;
    return r;
}

static litryn_result copy_edits(litryn_frame_fit_plan *plan, const litryn_source_edit *edits,
                                size_t count)
{
    size_t total = 0;
    for (size_t i = 0; i < count; ++i)
    {
        total += edits[i].insert_length;
    }
    litryn_result r = litryn_vector_reserve(&plan->bytes, total);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit = edits[i];
        if (edit.insert_length)
        {
            const size_t at = plan->bytes.length;
            r = litryn_vector_append(&plan->bytes, edit.insert, edit.insert_length);
            edit.insert = (const char *)plan->bytes.data + at;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&plan->edits, &edit, 1);
        }
    }
    return r;
}

/* Smallest grid height on which the text fits, or a refusal. The answer is always a
 * height that was actually composed, also if a keep rule made overset non-monotonic. */
static litryn_result fit_height(search *m, const litryn_publishing_view *view,
                                const litryn_publishing_frame *tail)
{
    if (tail->grow)
    {
        /* An auto-size frame already fits its text (`grow`): nothing to write. */
        m->plan->outcome = LITRYN_FRAME_FIT_UNCHANGED;
        return LITRYN_OK;
    }
    const litryn_publishing_page *page =
        litryn_publishing_page_definition_at(view->order, tail->own_page);
    litryn_u64 paper = 0;
    litryn_u64 top = 0;
    litryn_u64 above = 0; /* How far its top stands above its page. */
    litryn_u64 inset = 0;
    litryn_frame_fit_plan *plan = m->plan;
    litryn_quantity_rational y = tail->lengths[LITRYN_PUBLISHING_Y].absolute;
    const bool raised = y.negative;
    y.negative = false;
    if (!to_grid(page->paper->height.absolute, false, &paper) ||
        !to_grid(y, !raised, raised ? &above : &top) ||
        !to_grid(tail->lengths[LITRYN_PUBLISHING_INSET].absolute, true, &inset) ||
        inset > UINT64_MAX / 2 - 1 || top >= paper || above > UINT64_MAX - paper ||
        2 * inset + 1 > paper - top + above)
    {
        plan->outcome = LITRYN_FRAME_FIT_NO_ROOM;
        return LITRYN_OK;
    }
    const litryn_u64 lowest = 2 * inset + 1;
    const litryn_u64 highest = paper - top + above;
    bool stop = false;
    bool overset = false;
    litryn_result r = probe_height(m, view, tail, highest, &overset, &stop);
    if (r != LITRYN_OK || stop)
    {
        return r;
    }
    if (overset)
    {
        plan->outcome = LITRYN_FRAME_FIT_NO_ROOM;
        return LITRYN_OK;
    }
    r = probe_height(m, view, tail, lowest, &overset, &stop);
    if (r != LITRYN_OK || stop)
    {
        return r;
    }
    if (!overset)
    {
        plan->outcome = LITRYN_FRAME_FIT_NO_TEXT;
        return LITRYN_OK;
    }
    litryn_u64 fits = highest;
    litryn_u64 fails = lowest;
    while (fits - fails > 1)
    {
        const litryn_u64 middle = fails + (fits - fails) / 2;
        r = probe_height(m, view, tail, middle, &overset, &stop);
        if (r != LITRYN_OK || stop)
        {
            return r;
        }
        if (overset)
        {
            fails = middle;
        }
        else
        {
            fits = middle;
        }
    }
    height_edit edit;
    r = height_plan(m, view, tail, fits, &edit);
    if (r != LITRYN_OK)
    {
        return r;
    }
    plan->height_hundredths = fits;
    plan->outcome = edit.plan.count ? LITRYN_FRAME_FIT_READY : LITRYN_FRAME_FIT_UNCHANGED;
    return copy_edits(plan, edit.plan.edits, edit.plan.count);
}

static litryn_result probe_pages(search *m, const litryn_publishing_view *view, const char *tail,
                                 unsigned count, litryn_publishing_extend_plan *held, bool *overset,
                                 bool *stop)
{
    litryn_publishing_extend_plan candidate = {0};
    litryn_result r = litryn_publishing_extend_thread(
        m->q->allocator, m->q->graph, litryn_live_source(m->q->live), view->source_id,
        m->q->revision, tail, count, m->q->compact, &candidate);
    if (r == LITRYN_ERROR_LIMIT)
    {
        m->plan->outcome = LITRYN_FRAME_FIT_PAGE_CEILING;
        *stop = true;
        return LITRYN_OK;
    }
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        m->plan->outcome = LITRYN_FRAME_FIT_SOURCE;
        *stop = true;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        r = propose(m, candidate.edits.data, candidate.edits.length);
    }
    litryn_live_measurement measured = {0};
    if (r == LITRYN_OK)
    {
        r = measure(m, &measured, stop);
    }
    *overset = measured.overset;
    if (r == LITRYN_OK && !*stop && !*overset)
    {
        litryn_publishing_extend_plan_destroy(held);
        *held = candidate;
        return LITRYN_OK;
    }
    litryn_publishing_extend_plan_destroy(&candidate);
    return r;
}

/* Fewest added pages that clear the overset, or the whole action refuses. */
static litryn_result extend_pages(search *m, const litryn_publishing_view *view,
                                  const litryn_publishing_frame *tail)
{
    litryn_frame_fit_plan *plan = m->plan;
    if (litryn_publishing_page_definition_at(view->order, tail->own_page)->sequence != SIZE_MAX)
    {
        plan->outcome = LITRYN_FRAME_FIT_GENERATED;
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_append(&m->proposal, m->q->bytes, m->q->length);
    litryn_live_measurement baseline = {0};
    bool stop = false;
    if (r == LITRYN_OK)
    {
        r = measure(m, &baseline, &stop);
    }
    if (r != LITRYN_OK || stop)
    {
        return r;
    }
    if (!baseline.overset)
    {
        plan->outcome = LITRYN_FRAME_FIT_UNCHANGED;
        return LITRYN_OK;
    }
    if (baseline.pages >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        plan->outcome = LITRYN_FRAME_FIT_PAGE_CEILING;
        return LITRYN_OK;
    }
    const size_t room = LITRYN_PUBLISHING_PAGE_NUMBERS - baseline.pages;
    const unsigned bound =
        room < LITRYN_PUBLISHING_EXTEND_PAGES ? (unsigned)room : LITRYN_PUBLISHING_EXTEND_PAGES;
    litryn_publishing_extend_plan held = {0};
    bool overset = false;
    r = probe_pages(m, view, tail->own_id, bound, &held, &overset, &stop);
    if (r == LITRYN_OK && !stop && overset)
    {
        plan->outcome = bound == LITRYN_PUBLISHING_EXTEND_PAGES ? LITRYN_FRAME_FIT_PAGE_BOUND
                                                                : LITRYN_FRAME_FIT_PAGE_CEILING;
        stop = true;
    }
    unsigned fits = bound;
    unsigned fails = 0;
    while (r == LITRYN_OK && !stop && fits - fails > 1)
    {
        const unsigned middle = fails + (fits - fails) / 2;
        r = probe_pages(m, view, tail->own_id, middle, &held, &overset, &stop);
        if (overset)
        {
            fails = middle;
        }
        else
        {
            fits = middle;
        }
    }
    if (r == LITRYN_OK && !stop)
    {
        plan->added = fits;
        plan->outcome = LITRYN_FRAME_FIT_READY;
        r = copy_edits(plan, held.edits.data, held.edits.length);
    }
    litryn_publishing_extend_plan_destroy(&held);
    return r;
}

litryn_result litryn_frame_fit_measure(const litryn_frame_fit_request *q,
                                       litryn_frame_fit_plan *out)
{
    if (!q || !out || !q->live || !q->graph || !q->frame)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_frame_fit_plan plan = {.binding = {.revision = q->revision,
                                              .resource_count = litryn_live_resource_count(q->live),
                                              .authorized = q->authorized}};
    litryn_result r = litryn_vector_init(&plan.measured, q->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&plan.measured, q->bytes, q->length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&plan.edits, q->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&plan.bytes, q->allocator, 1, 1);
    }
    search m = {.q = q, .plan = &plan};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&m.proposal, q->allocator, 1, 1);
    }
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(q->graph, &view);
    }
    if (r == LITRYN_OK)
    {
        const size_t at = litryn_publishing_thread_tail(&view, q->frame);
        const litryn_publishing_frame *tail =
            at == SIZE_MAX ? NULL : litryn_publishing_frame_at(view.order, at).definition;
        if (!tail || tail->generated)
        {
            plan.outcome = LITRYN_FRAME_FIT_NO_FRAME;
        }
        else if (!q->authorized)
        {
            plan.outcome = LITRYN_FRAME_FIT_UNAUTHORIZED;
        }
        else
        {
            m.story = view.stories[tail->story].id;
            r = q->action == LITRYN_FRAME_FIT_HEIGHT ? fit_height(&m, &view, tail)
                                                     : extend_pages(&m, &view, tail);
        }
    }
    litryn_vector_destroy(&m.proposal);
    if (r != LITRYN_OK)
    {
        litryn_frame_fit_plan_destroy(&plan);
        return r;
    }
    *out = plan;
    return LITRYN_OK;
}

void litryn_frame_fit_plan_destroy(litryn_frame_fit_plan *plan)
{
    if (plan)
    {
        litryn_vector_destroy(&plan->edits);
        litryn_vector_destroy(&plan->bytes);
        litryn_vector_destroy(&plan->measured);
    }
}
