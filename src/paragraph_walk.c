#include "paragraph_objects_internal.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The paragraph-local fast path's composition (PUBLISHING "The paragraph-local edit"): the caller
 * proved one range of paragraphs changed since the store's last generation (request.local_edit) and
 * the shaping kept every other one from it. Placement is a function of the cursor, the
 * paragraphs' own inputs and the regions they reach, so from the edited range on every paragraph is
 * one of three:
 * - it stands as it stood, with every later one, once a keep group starts from the cursor the last
 *   generation started it from, past every region that is other now, and the objects the text goes
 *   around stand too (paragraph_objects_walk.c);
 * - it moves inside its region with the paragraphs around it, which one comparison of the region's
 *   ends and its wraps settles for them all (moved);
 * - it is placed: at a region's end, where a break or a note's lines go on, before the grid, or
 *   beside a wrap.
 * The first two keep their plans, whatever their number, and are held by range. The text before the
 * edited range is held too, up to where it was set around an object of the text placed again: from
 * there on it is placed. */

/* How often the walk starts again further up, for an object that reaches the text it held, before
 * every paragraph is placed instead. */
#define WALK_STARTS 4

/* Whether the flow gives every paragraph outside the edited range the region to start in at the
 * least that it gave. */
static bool floors_stand(const litryn_optimizer_builder *b)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const reuse_floor *were = last_generation(q)->floors.data;
    const size_t count = last_generation(q)->floors.length;
    size_t k = 0;
    if (!b->given->start_region_count)
    {
        while (k < count && were[k].paragraph >= q->local_paragraph &&
               were[k].paragraph - q->local_paragraph < q->local_was)
        {
            ++k;
        }
        return k == count;
    }
    for (size_t i = 0; i < b->breaks.paragraph_count; ++i)
    {
        if (i == q->local_paragraph)
        {
            i += q->local_count;
            while (k < count && were[k].paragraph - q->local_paragraph < q->local_was)
            {
                ++k;
            }
            if (i == b->breaks.paragraph_count)
            {
                break;
            }
        }
        const bool had = k < count && were[k].paragraph == walk_was(b, i);
        if (b->given->start_regions[i] != (had ? were[k].region : 0))
        {
            return false;
        }
        k += had;
    }
    return k == count;
}

/* Why the edit's generation cannot be taken from the last one, or that it can, from *paragraph. */
static litryn_paragraph_splice splice_refusal(const litryn_optimizer_builder *b,
                                              const litryn_note_measurements *notes,
                                              size_t *paragraph)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_plan_generation *was = last_generation(q);
    const size_t now = b->breaks.paragraph_count;
    const size_t p = q->local_paragraph;
    const size_t n = q->local_count;
    const size_t m = q->local_was;
    if (p >= now || !n || n > now - p || !m || b->reuse_was < m || p > b->reuse_was - m ||
        b->reuse_was - m != now - n || last_count(was) != b->reuse_was)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    /* Every paragraph but the range's kept its signature: every run made again lies within it,
     * or there is none when their bytes changed and their plan inputs did not (a space beside a
     * space). */
    bool kept = m == n || b->reuse_changes.count != 0;
    size_t moved = 0;
    for (size_t k = 0; kept && k < b->reuse_changes.count; ++k)
    {
        const litryn_edit_range *run = &b->reuse_changes.range[k];
        const size_t first = run->start + moved;
        kept = first >= p && first + run->length <= p + n;
        moved += run->length - (run->end - run->start);
    }
    if (!b->reuse_staging || b->reuse_staging->saturated || !b->reuse_keep || !kept)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    const litryn_paragraph_flow *f = q->flow;
    /* Start at a group boundary. Placement already runs to the end of
     * the last group it touches, including a keep across the right edge. */
    const bool keeps =
        f && p && p <= f->keep_count && litryn_paragraph_flow_keep(f, p - 1).with_next;
    /* The paragraphs before the range stand as they stood where what they read of the regions is
     * as it was: they end where the range starts, and a keep group may have read a few past its
     * end. */
    litryn_paragraph_start_reader reader = {0};
    const size_t other = b->reuse_rooms.first;
    const bool regions =
        f && (!p || other == SIZE_MAX ||
              (was->reads_on < other &&
               litryn_paragraph_start_read(&reader, was->begins, was->plans, p)->region <
                   other - was->reads_on));
    /* Without a flow no paragraph places another. With footnotes, a range of the text whose
     * bodies set the lines they did: the cursor holds the notes owed, the placement of a later
     * paragraph reads its own notes' lines, and their places are made again after the text
     * (litryn_optimizer_notes_finish). */
    if (!litryn_optimizer_simple_flow(b) || was->indexed != (b->fast != NULL) ||
        (b->notes_from != now &&
         (p + n > b->notes_from || !litryn_note_measurements_equal(notes, was->notes))) ||
        (f && (!regions || keeps || !floors_stand(b))))
    {
        return LITRYN_PARAGRAPH_SPLICE_FLOW;
    }
    if (!was->complete)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    *paragraph = p;
    return LITRYN_PARAGRAPH_SPLICE_TAKEN;
}

/* The bodies form the final range. Its measurement starts at the top
 * of the virtual suffix independent of text placement. Use exactly
 * the placement walk's change and dependency checks before taking it.
 * The virtual cursor and the plans it measures still name the end
 * of the regions. As many of them must be there, whatever they are. */
litryn_result litryn_optimizer_measure_bodies(litryn_optimizer_builder *b, bool *held)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_plan_generation *was = last_generation(q);
    *held = false;
    if (q->local_edit && was && was->plans && was->regions.count == q->flow->region_count &&
        litryn_note_measurements_match(b, was->notes))
    {
        size_t first;
        if (splice_refusal(b, was->notes, &first) == LITRYN_PARAGRAPH_SPLICE_TAKEN)
        {
            if (was->notes->references == SIZE_MAX)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            b->notes = was->notes;
            ++b->notes->references;
            *held = true;
            return LITRYN_OK;
        }
    }
    return litryn_note_measurements_create(b, was ? was->allocator : b->result->allocator);
}

/* Keep groups that moved together in their region: the first's paragraph, how many paragraphs they
 * are and the result's line they begin at; where they start now and started, and where they end. */
typedef struct moved_run
{
    size_t paragraph, count, line;
    litryn_optimizer_cursor at, from, end;
} moved_run;

typedef struct litryn_optimizer_walker
{
    litryn_optimizer_builder *b;
    /* The paragraph the build reached, and the last generation's it stands for; and where they
     * were once every later one stands as it stood (their counts where none does). */
    size_t now, was, met, met_was;
    /* The paragraph an object placed now has the walk start again from at the latest, one before
     * its splice_start; SIZE_MAX: none has. */
    size_t again;
    litryn_vector moves;   /* moved_run */
    litryn_vector changed; /* The last generation's paragraphs whose plans are other now. */
    litryn_paragraph_start_runs begins;
    litryn_paragraph_start_reader starts;
    litryn_driver_reader plans;
    litryn_objects_walk objects;
} walker;

/* The next `count` paragraphs keep the last generation's plans, which hold `lines` lines and take
 * `bytes` of the store's key bound. *held false where its bounds hold no more. */
static litryn_result hold(walker *w, size_t count, size_t lines, size_t bytes, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    litryn_plan_generation *r = b->reuse_staging;
    litryn_paragraph_optimizer_result *out = b->result;
    *held = lines <= r->entry_cap - r->line_total && bytes <= key_room(r);
    if (!*held || !count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_plan_ranges_take(&r->ranges, w->now, count));
    TRY(litryn_plan_ranges_take(&out->held_paragraphs, w->now, count));
    if (lines)
    {
        TRY(litryn_plan_ranges_take(&out->held_lines, out->line_count, lines));
    }
    r->key_bytes += bytes;
    r->line_total += lines;
    out->line_count += lines;
    b->report.work.paragraphs += count;
    b->report.reuse_hits += count;
    b->report.reuse_kept += count;
    w->now += count;
    w->was += count;
    return LITRYN_OK;
}

static const litryn_optimizer_cursor *stood(walker *w, size_t paragraph)
{
    const litryn_plan_generation *was = last_generation(w->b->request);
    return litryn_paragraph_start_read(&w->starts, was->begins, was->plans, paragraph);
}

/* The next `count` paragraphs stand as they stood. */
static litryn_result stand(walker *w, size_t count, bool *held)
{
    const litryn_driver_sequence *plans = last_generation(w->b->request)->plans;
    size_t from[LITRYN_DRIVER_SPACES];
    size_t to[LITRYN_DRIVER_SPACES];
    const size_t bytes = litryn_driver_sequence_bases(plans, w->was, from);
    const size_t end = litryn_driver_sequence_bases(plans, w->was + count, to);
    return hold(w, count, to[LITRYN_PLAN_LINES] - from[LITRYN_PLAN_LINES], end - bytes, held);
}

/* Where the last generation's line `line` stood. */
static litryn_paragraph_flow_line line_stood(walker *w, size_t line)
{
    const litryn_driver_sequence *plans = last_generation(w->b->request)->plans;
    litryn_driver_chunk chunk = {0};
    const size_t i = litryn_driver_sequence_find(plans, LITRYN_PLAN_LINES, line);
    (void)litryn_driver_sequence_chunk(plans, i, &chunk);
    const reuse_plan *e = chunk.record;
    return litryn_optimizer_line_position(
        plan_line(e, line - chunk.base[LITRYN_PLAN_LINES])->value.flow, stood(w, i));
}

litryn_paragraph_flow_line litryn_optimizer_held_line(const litryn_optimizer_builder *b,
                                                      size_t line)
{
    walker *w = b->walker;
    const moved_run *moves = w->moves.data;
    size_t k = w->moves.length;
    while (k && moves[k - 1].line > line)
    {
        --k;
    }
    if (!k)
    {
        return line_stood(w, line);
    }
    const moved_run *by = &moves[k - 1];
    size_t before[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(last_generation(b->request)->plans,
                                       walk_was(b, by->paragraph), before);
    litryn_paragraph_flow_line l = line_stood(w, before[LITRYN_PLAN_LINES] + (line - by->line));
    l.region = by->at.region;
    l.block_start += by->at.used - by->from.used;
    return l;
}

/* The keep group from the last generation's paragraph `first` on, before the walk's start: at the
 * most how far it asked the regions, in any of its tries. The paragraph after it. */
static size_t group_asked(walker *w, size_t first, litryn_paragraph_depth *asked)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_paragraph_flow *f = b->request->flow;
    bool moved_on = false; /* It was placed elsewhere first, or with another cut. */
    size_t i = first;
    *asked = (litryn_paragraph_depth){.end = INT64_MIN};
    for (bool more = true; more; ++i)
    {
        const litryn_optimizer_cursor at = *stood(w, i);
        const reuse_plan *e = litryn_driver_record_at(was->plans, &w->plans, i);
        const size_t count = plan_lines(e);
        litryn_paragraph_flow_line last;
        if (count)
        {
            last = litryn_optimizer_line_position(plan_line(e, count - 1)->value.flow, &at);
        }
        *asked = litryn_optimizer_deeper(
            *asked, litryn_optimizer_paragraph_asked(&at, count ? &last : NULL,
                                                     at.region + e->reach, !e->free));
        moved_on |=
            e->floor != litryn_paragraph_flow_start_region(b->given, i) || e->cut.line != SIZE_MAX;
        more = i + 1 < b->splice_start && i < f->keep_count &&
               litryn_paragraph_flow_keep(f, i).with_next;
    }
    if (moved_on)
    {
        *asked = (litryn_paragraph_depth){stood(w, i)->region + was->reads_on, INT64_MAX};
    }
    return i;
}

/* The first keep group before the walk's start that could have asked for `region`. */
static size_t group_asking(walker *w, size_t region)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_paragraph_flow *f = b->request->flow;
    size_t i = litryn_paragraph_start_reaching(was->begins,
                                               region > was->reads_on ? region - was->reads_on : 0,
                                               &w->b->report.counted.walked);
    i = i < b->splice_start ? i : b->splice_start;
    while (i && i <= f->keep_count && litryn_paragraph_flow_keep(f, i - 1).with_next)
    {
        --i;
    }
    return i;
}

litryn_object_mark litryn_optimizer_held_asked(const litryn_optimizer_builder *b)
{
    walker *w = b->walker;
    const litryn_optimizer_cursor at = *stood(w, b->splice_start);
    litryn_object_mark all = {.asked = {at.region, at.used}};
    for (size_t i = group_asking(w, at.region); i < b->splice_start;)
    {
        litryn_paragraph_depth asked;
        i = group_asked(w, i, &asked);
        all.asked = litryn_optimizer_deeper(all.asked, asked);
    }
    return all;
}

size_t litryn_optimizer_held_reached(const litryn_optimizer_builder *b,
                                     const litryn_paragraph_wrap *block)
{
    walker *w = b->walker;
    for (size_t i = group_asking(w, block->region); i < b->splice_start;)
    {
        litryn_paragraph_depth asked;
        const size_t group = i;
        i = group_asked(w, group, &asked);
        if (litryn_optimizer_asked(asked, block->region, block->top))
        {
            return group;
        }
    }
    return b->splice_start;
}

/* Whether a paragraph from `at` and one from `from` in the last generation take every step of
 * placing alike while both end inside their region: each decision compares a used extent with the
 * region's end (spacing cut there, a full region skipped, a line that does not fit moved on, a
 * note's lines that do not fit carried), and a region's top drops the before-space, except the
 * first region's in a flow that opens a page, and sets its first line by its own measures. So the
 * regions are alike, both starts are region tops or neither, both note areas are empty or neither,
 * which adds the gap, and no note line is owed. *extent is where both must end before (the virtual
 * suffix has no end). */
static bool alike(const litryn_optimizer_builder *b, const litryn_optimizer_cursor *at,
                  const litryn_optimizer_cursor *from, litryn_layout_unit *extent)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_region_store *regions = &last_generation(b->request)->regions;
    const bool suffix = at->region >= f->region_count;
    if (!f->region_count || !regions->count || suffix != (from->region >= regions->count) ||
        (at->used == 0) != (from->used == 0) || (at->area == 0) != (from->area == 0) ||
        (f->opens_page && at->used == 0 && (at->region == 0) != (from->region == 0)) ||
        at->used < 0 || from->used < 0 || at->pending != at->due || from->pending != from->due ||
        at->due != from->due)
    {
        return false;
    }
    /* The suffix is measured as the last region. */
    const litryn_optimizer_region_sample *was =
        litryn_optimizer_region_at(regions, suffix ? regions->count - 1 : from->region);
    const size_t slot =
        litryn_paragraph_region_slot(f->region_map, suffix ? f->region_count - 1 : at->region);
    if (was->measure != f->regions[slot].measure ||
        (!suffix && was->extent != f->regions[slot].extent) ||
        (at->used == 0 && (was->first != (f->first_kinds ? f->first_kinds[slot] : 0) ||
                           was->first_length != (f->first_kinds ? f->first_lengths[slot] : 0))))
    {
        return false;
    }
    *extent = suffix ? INT64_MAX : was->extent;
    return true;
}

/* Whether a note's body starts at paragraph i: each is set from the virtual suffix's top. */
static bool body_starts(const litryn_optimizer_builder *b, size_t i)
{
    return i >= b->notes_from && i < b->breaks.paragraph_count &&
           (i == b->notes_from ||
            b->request->flow->note_bodies[i] != b->request->flow->note_bodies[i - 1]);
}

/* As many of the next paragraphs as move with the cursor inside its region: whole keep groups that
 * the last generation set free without a break, a cut or a floor above, from a start alike, none
 * with an object the text goes around, and that end before the region does from both and here
 * before a wrap's block they could meet. On the baseline grid a paragraph moves by whole increments
 * only, both starts past the grid's start by the tolerance, where litryn_layout_grid_place repeats
 * with the grid. */
static litryn_result moved(walker *w, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_driver_sequence *plans = last_generation(b->request)->plans;
    const size_t now = b->breaks.paragraph_count;
    litryn_optimizer_cursor at = b->cursor;
    litryn_optimizer_cursor from = *stood(w, w->was);
    litryn_layout_unit extent;
    size_t count = 0;
    size_t lines = 0;
    size_t bytes = 0;
    litryn_optimizer_cursor end = at;
    *held = true;
    if (!alike(b, &at, &from, &extent))
    {
        return LITRYN_OK;
    }
    const bool suffix = at.region >= f->region_count;
    const litryn_layout_unit distance = at.used - from.used;
    /* A region's first line may stand above its top (litryn_optimizer_grid_top). */
    const litryn_layout_unit free_to =
        litryn_optimizer_free_to(b, at.region, at.used ? at.used : INT64_MIN);
    const size_t object = f->objects ? f->objects->next(f->objects->user, w->now) : SIZE_MAX;
    for (size_t k = 0, more = 0, taken = 0; w->now + k < now && w->now + k < object; ++k)
    {
        const size_t pi = w->now + k;
        const reuse_plan *e = litryn_driver_record_at(plans, &w->plans, w->was + k);
        ++b->report.counted.walked;
        if ((k && body_starts(b, pi)) || !e || !e->ready || !e->free || !e->body->length ||
            e->cut.line != SIZE_MAX || e->step.region || e->step.used < 0 ||
            e->step.pending != e->step.due || litryn_paragraph_flow_break(f, pi) ||
            e->floor != litryn_paragraph_flow_start_region(f, pi) || e->floor > at.region ||
            e->floor > from.region ||
            (!suffix && f->grid_increment && litryn_paragraph_flow_grid(f, pi) &&
             (distance % f->grid_increment || at.used <= f->grid_start + f->grid_tolerance ||
              from.used <= f->grid_start + f->grid_tolerance)))
        {
            break;
        }
        at = litryn_optimizer_cursor_after(&at, &e->step);
        from = litryn_optimizer_cursor_after(&from, &e->step);
        if (at.used >= extent - at.area || from.used >= extent - from.area || at.used > free_to)
        {
            break;
        }
        more += plan_lines(e);
        taken += plan_bytes(e);
        if (!f->keep_count || !litryn_paragraph_flow_keep(f, pi).with_next || pi + 1 == now ||
            pi + 1 == b->notes_from)
        {
            count = k + 1;
            lines = more;
            bytes = taken;
            end = at;
        }
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_group group = {
        .paragraph = w->now,
        .line = b->result->line_count,
        .automatic = litryn_hyphenation_first_candidate(&b->hyphens, w->now),
        .selected = litryn_optimizer_fast_selected(b),
        .cursor = b->cursor};
    const moved_run run = {.paragraph = w->now,
                           .count = count,
                           .line = b->result->line_count,
                           .at = b->cursor,
                           .from = *stood(w, w->was),
                           .end = end};
    TRY(litryn_vector_append(&w->moves, &run, 1));
    TRY(litryn_objects_walk_moved(b, &group, &end));
    TRY(hold(w, count, lines, bytes, held));
    b->result->held_region = lines ? end.region : b->result->held_region;
    b->cursor = end;
    return LITRYN_OK;
}

/* Paragraphs placed from the cursor until a keep group starts at or past `stop`. *held false where
 * the build ends there, or the walk is to start again (w->again). */
static litryn_result placed(walker *w, litryn_optimizer_place_fn place, void *user, size_t stop,
                            bool *held)
{
    litryn_optimizer_builder *b = w->b;
    size_t reached = 0;
    size_t automatic = 0;
    TRY(place(user, w->now, litryn_hyphenation_first_candidate(&b->hyphens, w->now), stop, &reached,
              &automatic));
    *held = b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && reached >= stop;
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    if (reached < b->splice_start)
    {
        w->again = reached;
        return LITRYN_OK;
    }
    if (automatic != litryn_hyphenation_first_candidate(&b->hyphens, reached))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* An object may have had some that moved placed too. */
    const moved_run *moves = w->moves.data;
    size_t slot;
    while (w->moves.length && !litryn_plan_ranges_held(&b->reuse_staging->ranges,
                                                       moves[w->moves.length - 1].paragraph, &slot))
    {
        --w->moves.length;
    }
    w->was = walk_was(b, reached);
    w->now = reached;
    return LITRYN_OK;
}

/* Where each paragraph from the walk's start to where it met starts now, and which of them have
 * other plans than they had, the edited range's all of them. *held false where one placed has no
 * plan to keep. */
static litryn_result gather(walker *w, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_driver_sequence *begins = last_generation(q)->begins;
    const size_t start = b->splice_start;
    const size_t p = q->local_paragraph;
    /* The run of the paragraphs before goes on where it starts inside one. */
    litryn_driver_chunk run = {0};
    TRY(litryn_driver_sequence_chunk(
        begins, litryn_driver_sequence_find(begins, LITRYN_STARTS_PARAGRAPHS, start), &run));
    if (run.base[LITRYN_STARTS_PARAGRAPHS] < start)
    {
        const litryn_optimizer_cursor top = *stood(w, run.base[LITRYN_STARTS_PARAGRAPHS]);
        TRY(litryn_paragraph_start_note(&w->begins, run.base[LITRYN_STARTS_PARAGRAPHS], &top,
                                        stood(w, start)));
    }
    const moved_run *moves = w->moves.data;
    size_t moved_on = 0;
    for (size_t pi = start; pi < w->met;)
    {
        if (moved_on < w->moves.length && moves[moved_on].paragraph == pi)
        {
            TRY(litryn_paragraph_start_note(&w->begins, pi, &moves[moved_on].at,
                                            &moves[moved_on].end));
            pi += moves[moved_on++].count;
            continue;
        }
        litryn_optimizer_cursor at;
        const reuse_plan *e = fresh_plan(b->reuse_staging, pi, &at);
        *held = e && e->ready;
        if (!*held)
        {
            return LITRYN_OK;
        }
        const litryn_optimizer_cursor end = plan_end(e, &at);
        TRY(litryn_paragraph_start_note(&w->begins, pi, &at, &end));
        for (size_t k = 0; pi == p && k < q->local_was; ++k)
        {
            const size_t edited = p + k;
            TRY(litryn_vector_append(&w->changed, &edited, 1));
        }
        const size_t was = walk_was(b, pi);
        if ((pi < p || pi - p >= q->local_count) &&
            litryn_driver_record_at(last_generation(q)->plans, &w->plans, was) != e)
        {
            TRY(litryn_vector_append(&w->changed, &was, 1));
        }
        ++pi;
    }
    return LITRYN_OK;
}

static litryn_result plans_read(void *user, litryn_u64 name, const unsigned char **value,
                                size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

/* A plan's key hash, which equal plans share. */
static void plans_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const reuse_plan *e = chunk->record;
    *shape = e ? e->body->hash : 0;
}

typedef struct committer
{
    const litryn_optimizer_builder *b;
    const litryn_plan_generation *cold; /* Under verify, the generation built from nothing. */
    bool comparing;
} committer;

/* A plan made stands for one it replaces only when it is that plan, held again: the lines this
 * build's result shows carry its lines' origins. Compared with the generation built from nothing,
 * whose plans are other makings, one that sets the same lines in the same places. */
static litryn_result plans_equal(void *user, const litryn_driver_chunk *made,
                                 const litryn_driver_chunk *candidate, bool *equal)
{
    const committer *c = user;
    *equal = made->record == candidate->record ||
             (c->comparing && made->record && candidate->record &&
              litryn_optimizer_plans_equal(c->b, made->record, candidate->record));
    return LITRYN_OK;
}

/* The last generation's plans [at, *end) as the paragraphs that stand for them now. */
static litryn_result plans_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const committer *c = user;
    const litryn_paragraph_optimizer_request *q = c->b->request;
    (void)prefix;
    (void)bases;
    *made = why == LITRYN_DRIVER_NAMED;
    if (!*made)
    {
        return LITRYN_OK;
    }
    const size_t p = q->local_paragraph;
    const size_t first = at <= p ? at : at - q->local_was + q->local_count;
    const size_t past = *end <= p ? *end : *end - q->local_was + q->local_count;
    for (size_t i = first; i < past; ++i)
    {
        const reuse_plan *e = fresh_plan(c->b->reuse_staging, i, NULL);
        if (!e)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_optimizer_plan_chunk(build, e));
    }
    return LITRYN_OK;
}

static litryn_result plans_cold(void *user, litryn_allocator allocator,
                                litryn_driver_sequence **cold)
{
    committer *c = user;
    (void)allocator;
    c->comparing = true;
    litryn_driver_sequence_hold(c->cold->plans);
    *cold = c->cold->plans;
    return LITRYN_OK;
}

/* The generation the walk reached: the last one's plans but the changed ones, and its starts but
 * those from the run it started in to where the paragraphs stand as they stood. */
static litryn_result commit(walker *w, const litryn_plan_generation *cold)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    litryn_plan_generation *r = b->reuse_staging;
    committer c = {.b = b, .cold = cold};
    const litryn_driver_change change = {.positions = w->changed.data,
                                         .position_count = w->changed.length};
    const litryn_driver_stage stage = {.user = &c,
                                       .read = plans_read,
                                       .make = plans_make,
                                       .shape = plans_shape,
                                       .equal = plans_equal,
                                       .verify = cold != NULL,
                                       .cold = plans_cold};
    litryn_driver_report report = {0};
    litryn_driver_sequence *plans = NULL;
    TRY(litryn_driver_walk(r->allocator, was->plans, &change, &stage, &report, &plans));
    if (report.outcome != LITRYN_DRIVER_TAKEN)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The runs of the last generation from the walk's first to the one that goes on. */
    const size_t now = b->breaks.paragraph_count;
    const size_t runs = litryn_driver_sequence_count(was->begins);
    const size_t first =
        litryn_driver_sequence_find(was->begins, LITRYN_STARTS_PARAGRAPHS, b->splice_start);
    size_t end = runs;
    size_t past = now;
    if (w->met < now)
    {
        litryn_driver_chunk run = {0};
        end = litryn_driver_sequence_find(was->begins, LITRYN_STARTS_PARAGRAPHS, w->met_was);
        litryn_result s = litryn_driver_sequence_chunk(was->begins, end, &run);
        const litryn_paragraph_start *begun = w->begins.runs.data;
        const size_t from = run.base[LITRYN_STARTS_PARAGRAPHS];
        if (s == LITRYN_OK && from == w->met_was && w->begins.runs.length &&
            begun[w->begins.runs.length - 1].paragraph == w->met)
        {
            /* It starts where its run did, a run now too. */
            --w->begins.runs.length;
            past = w->met;
        }
        else if (s == LITRYN_OK)
        {
            past = w->met + (from + run.count[LITRYN_STARTS_PARAGRAPHS] - w->met_was);
            ++end;
        }
    }
    litryn_driver_sequence *begins = NULL;
    const litryn_result s =
        litryn_paragraph_starts_splice(r->allocator, was->begins, first, end, &w->begins, past,
                                       cold ? cold->begins : NULL, &begins);
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(plans);
        return s;
    }
    r->plans = plans;
    r->begins = begins;
    return LITRYN_OK;
}

/* Every paragraph from the builder's splice_start on, until they stand as they stood or end. *held
 * false where the store holds not every plan, or the walk is to start again (w->again). */
static litryn_result walk(walker *w, litryn_optimizer_place_fn place, void *user, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_paragraph_flow *f = q->flow;
    const size_t now = b->breaks.paragraph_count;
    /* The paragraphs before it. */
    TRY(stand(w, b->splice_start, held));
    if (!*held)
    {
        return LITRYN_OK;
    }
    b->result->held_region =
        b->result->line_count ? line_stood(w, b->result->line_count - 1).region : 0;
    b->cursor = *stood(w, b->splice_start);
    TRY(litryn_objects_walk_hold(&w->objects, b));
    TRY(placed(w, place, user, q->local_paragraph + q->local_count, held));
    while (*held && w->now < now)
    {
        if (body_starts(b, w->now))
        {
            b->cursor = (litryn_optimizer_cursor){.region = f->region_count};
        }
        /* Before a region that is other than the last generation's, a cursor equal to its own
         * proves no later paragraph stands as it stood, but each region is compared as paragraphs
         * move in it. */
        if (litryn_optimizer_same_cursor(&b->cursor, stood(w, w->was)) &&
            (!f || litryn_optimizer_regions_stand(&last_generation(q)->regions, f, &b->reuse_rooms,
                                                  b->cursor.region)) &&
            litryn_objects_walk_stand(&w->objects, b, w->now))
        {
            break;
        }
        const size_t from = w->now;
        TRY(moved(w, held));
        if (*held && w->now == from)
        {
            TRY(placed(w, place, user, from + 1, held));
        }
    }
    if (!*held)
    {
        return LITRYN_OK;
    }
    w->met = w->now;
    w->met_was = w->was;
    b->splice_lines[1] = b->result->line_count;
    TRY(gather(w, held));
    if (!*held)
    {
        return LITRYN_OK;
    }
    TRY(litryn_objects_walk_go_on(&w->objects, b, w->now));
    if (w->now < now)
    {
        const litryn_optimizer_cursor end = *stood(w, last_count(last_generation(q)));
        TRY(litryn_paragraph_start_note(&w->begins, w->now, &b->cursor, &end));
        TRY(stand(w, now - w->now, held));
    }
    return LITRYN_OK;
}

/* Under verify, the oracle of the walk: the request built whole in a store of its own. */
static litryn_result build_whole(const litryn_optimizer_builder *b, litryn_optimizer_cold_fn cold,
                                 void *user, litryn_paragraph_reuse **out)
{
    TRY(litryn_paragraph_reuse_create_bounded(b->result->allocator, b->request->reuse->key_cap,
                                              b->request->reuse->entry_cap, out));
    TRY(cold(user, *out));
    return last_count((*out)->last.plans) == b->breaks.paragraph_count
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Nothing is held or placed. */
static void walk_clear(walker *w)
{
    litryn_optimizer_builder *b = w->b;
    litryn_optimizer_reuse_clear(b);
    litryn_optimizer_result_clear(b->result);
    litryn_optimizer_objects_clear(b);
    litryn_optimizer_fast_rewind(b, 0);
    b->result->held_region = 0;
    b->cursor = (litryn_optimizer_cursor){0};
    b->splice_start = 0;
    w->now = w->was = 0;
    litryn_vector_clear(&w->moves);
    litryn_vector_clear(&w->changed);
    litryn_vector_clear(&w->begins.runs);
}

/* The walk from paragraph `start`, or from further up where an object placed in it reaches the text
 * before. *held false where it cannot go on: nothing is placed then. */
static litryn_result walk_from(walker *w, size_t start, litryn_optimizer_place_fn place, void *user,
                               bool *held)
{
    for (unsigned starts = 0; starts < WALK_STARTS; ++starts)
    {
        w->b->splice_start = start;
        w->again = SIZE_MAX;
        TRY(walk(w, place, user, held));
        if (*held || w->b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        walk_clear(w);
        if (w->again == SIZE_MAX)
        {
            return LITRYN_OK; /* The store's bounds hold not every plan. */
        }
        start = litryn_objects_walk_start(&w->objects, w->again);
    }
    return LITRYN_OK;
}

static litryn_result walker_init(walker *w, litryn_optimizer_builder *b)
{
    const litryn_allocator a = b->result->allocator;
    TRY(litryn_vector_init(&w->moves, a, sizeof(moved_run), _Alignof(moved_run)));
    TRY(litryn_vector_init(&w->changed, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_paragraph_start_runs_init(&w->begins, a));
    return litryn_vector_reserve(&w->changed, b->request->local_was);
}

static void walker_destroy(walker *w)
{
    litryn_objects_walk_end(&w->objects);
    litryn_vector_destroy(&w->moves);
    litryn_vector_destroy(&w->changed);
    litryn_vector_destroy(&w->begins.runs);
}

litryn_result litryn_optimizer_walk(litryn_optimizer_builder *b, litryn_optimizer_place_fn place,
                                    litryn_optimizer_cold_fn cold, void *user, size_t *automatic,
                                    bool *walked)
{
    *walked = false;
    *automatic = 0;
    b->splice = LITRYN_PARAGRAPH_SPLICE_NONE;
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_plan_generation *was = last_generation(q);
    if (!q->local_edit || !was)
    {
        return LITRYN_OK;
    }
    size_t p = SIZE_MAX;
    b->splice = splice_refusal(b, b->notes, &p);
    if (b->splice != LITRYN_PARAGRAPH_SPLICE_TAKEN)
    {
        return LITRYN_OK;
    }
    walker w = {.b = b};
    litryn_paragraph_reuse *whole = NULL;
    bool alike = true;
    bool held = false;
    litryn_result s = walker_init(&w, b);
    s = s == LITRYN_OK ? litryn_objects_walk_begin(&w.objects, b, &p, &alike) : s;
    b->walker = &w;
    s = s == LITRYN_OK && alike ? walk_from(&w, p, place, user, &held) : s;
    b->walker = NULL;
    p = b->splice_start;
    if (s == LITRYN_OK && held && q->reuse_verify)
    {
        s = build_whole(b, cold, user, &whole);
        s = s == LITRYN_OK && !litryn_objects_walk_equal(b, whole->last.plans)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : s;
    }
    if (s == LITRYN_OK && held)
    {
        b->reuse_staging->reads_on =
            was->reads_on > b->reuse_staging->reads_on ? was->reads_on : b->reuse_staging->reads_on;
        s = commit(&w, whole ? whole->last.plans : NULL);
    }
    litryn_paragraph_reuse_destroy(whole);
    walker_destroy(&w);
    if (s != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || !held)
    {
        /* Not held, every paragraph is placed from the first. */
        b->splice = alike ? LITRYN_PARAGRAPH_SPLICE_PLACEMENT : LITRYN_PARAGRAPH_SPLICE_FLOW;
        return s;
    }
    /* The lines before the first paragraph placed, through those placed or moved from it on, and
     * those the last generation's paragraphs they stand for had. */
    const size_t now = b->breaks.paragraph_count;
    litryn_paragraph_optimizer_result *out = b->result;
    size_t before[LITRYN_DRIVER_SPACES];
    size_t replaced[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(was->plans, p, before);
    (void)litryn_driver_sequence_bases(was->plans, w.met_was, replaced);
    b->splice_lines[0] = before[LITRYN_PLAN_LINES];
    b->splice_lines[2] = replaced[LITRYN_PLAN_LINES] - before[LITRYN_PLAN_LINES];
    b->splice_paragraphs[0] = w.met - p;
    b->splice_paragraphs[1] = w.met_was - p;
    *automatic = b->hyphens.candidate_count;
    /* The result reads what it holds from the generation just made. */
    const litryn_plan_generation *made = b->reuse_staging;
    litryn_driver_sequence_hold(made->plans);
    litryn_driver_sequence_hold(made->begins);
    out->plans = made->plans;
    out->starts = made->begins;
    litryn_optimizer_plan_totals(&out->totals, out->plans);
    litryn_paragraph_start_reader reader = {0};
    if (b->notes_from < now)
    {
        /* The cursor the text's last line left, which the bodies' carries go on from. */
        const reuse_plan *last = litryn_driver_record_at(made->plans, &w.plans, b->notes_from - 1);
        b->text_end = plan_end(last, litryn_paragraph_start_read(&reader, made->begins, made->plans,
                                                                 b->notes_from - 1));
    }
    b->cursor = *litryn_paragraph_start_read(&reader, made->begins, made->plans, now);
    *walked = true;
    return LITRYN_OK;
}
