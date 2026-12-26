#include "paragraph_objects_internal.h"
#include <stdlib.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The paragraph-local fast path's composition (PUBLISHING "The paragraph-local edit"): the caller
 * proved which runs of paragraphs changed since the store's last generation (request.local_edit)
 * and the shaping kept every other one from it. Placement is a function of the cursor, the
 * paragraphs' own inputs and the regions they reach, so from the text's start on every paragraph
 * is one of three:
 * - it stands as it stood, with every later one before the next that must be placed, once a keep
 *   group starts from the cursor the last generation started it from, before every region that is
 *   other now or past them all, and the objects the text goes around stand too
 *   (paragraph_objects_walk.c);
 * - it moves inside its region with the paragraphs around it, which one comparison of the region's
 *   ends and its wraps settles for them all (moved);
 * - it is placed: where it must be (litryn_walk_stop), at a region's end, where a break or a note's
 *   lines go on, before the grid, or beside a wrap.
 * The first two keep their plans, whatever their number, and are held by range, until an object
 * placed after them reaches them: from the keep group it reaches on they are placed. */

/* The caller's runs as the walk reads them: ascending and apart, each with a paragraph of the last
 * text and one of this, so that where paragraphs only went or came the one beside them is placed
 * again. b->stated where they account for both texts. */
litryn_result litryn_optimizer_edits_begin(litryn_optimizer_builder *b)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const size_t now = b->breaks.paragraph_count;
    b->stated = false;
    if (!q->local_edit || !last_generation(q) || !b->reuse_keep || !now)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&b->edit_runs, b->result->allocator, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range)));
    TRY(litryn_vector_init(&b->edit_offsets, b->result->allocator, sizeof(size_t),
                           _Alignof(size_t)));
    TRY(litryn_vector_reserve_exact(&b->edit_runs, q->edit_count));
    litryn_edit_range *runs = b->edit_runs.data;
    size_t count = 0;
    for (size_t i = 0; i < q->edit_count; ++i)
    {
        litryn_edit_range r = q->edits[i];
        const size_t from = count ? runs[count - 1].end : 0;
        if (r.start < from || r.end < r.start)
        {
            return LITRYN_OK;
        }
        if (r.start == r.end && !r.length)
        {
            continue;
        }
        if ((r.start == r.end || !r.length) && r.start > from)
        {
            --r.start;
            ++r.length;
        }
        if (count && r.start == from)
        {
            runs[count - 1].end = r.end;
            runs[count - 1].length += r.length;
            continue;
        }
        runs[count++] = r;
    }
    if (count && (runs[0].start == runs[0].end || !runs[0].length))
    {
        /* At the text's start there is only the one after it. */
        ++runs[0].end;
        ++runs[0].length;
        if (count > 1 && runs[1].start == runs[0].end)
        {
            runs[0].end = runs[1].end;
            runs[0].length += runs[1].length;
            --count;
            memmove(&runs[1], &runs[2], (count - 1) * sizeof(*runs));
        }
    }
    b->edit_runs.length = count;
    TRY(litryn_vector_reserve_exact(&b->edit_offsets, count));
    size_t kept;
    b->stated = litryn_edit_index_build(runs, count, b->reuse_was, now, b->edit_offsets.data,
                                        &b->edits, &kept) == LITRYN_OK;
    return LITRYN_OK;
}

/* Whether the flow gives every paragraph outside the edits the region to start in at the least
 * that it gave. */
static bool floors_stand(const litryn_optimizer_builder *b)
{
    const litryn_plan_generation *was = last_generation(b->request);
    const reuse_floor *were = was->floors.data;
    const size_t count = was->floors.length;
    size_t k = 0;
    if (!b->given->start_region_count)
    {
        size_t at;
        while (k < count &&
               litryn_edit_index_side(&b->edits, were[k].paragraph, &at) == LITRYN_EDIT_INSIDE)
        {
            ++k;
        }
        return k == count;
    }
    litryn_edit_walk edits = litryn_edit_walk_of(b->edits.range, b->edits.count);
    for (size_t i = 0; i < b->breaks.paragraph_count; ++i)
    {
        const size_t paragraph = litryn_edit_walk_from(&edits, i);
        if (paragraph == SIZE_MAX)
        {
            continue;
        }
        while (k < count && were[k].paragraph < paragraph)
        {
            ++k; /* One an edit replaced. */
        }
        const bool had = k < count && were[k].paragraph == paragraph;
        if (b->given->start_regions[i] != (had ? were[k].region : 0))
        {
            return false;
        }
    }
    return true;
}

/* Whether every paragraph outside the edits kept its signature: each run the shaping made again
 * lies within one, and with it accounts for its paragraphs. An edit without one changed a
 * paragraph's settings, or its bytes and not its plan inputs (a space beside a space). */
static bool signatures_stand(const litryn_optimizer_builder *b)
{
    const litryn_edit_range *made = b->reuse_changes.range;
    size_t k = 0;
    for (size_t i = 0; i < b->edits.count; ++i)
    {
        const litryn_edit_range e = b->edits.range[i];
        size_t length = e.end - e.start;
        for (; k < b->reuse_changes.count && made[k].start <= e.end; ++k)
        {
            if (made[k].start == e.end && made[k].end > e.end)
            {
                break;
            }
            if (made[k].start < e.start || made[k].end > e.end)
            {
                return false;
            }
            length += made[k].length - (made[k].end - made[k].start);
        }
        if (length != e.length)
        {
            return false;
        }
    }
    return k == b->reuse_changes.count;
}

/* Why the edits' generation cannot be taken from the last one, or that it can. */
static litryn_paragraph_splice splice_refusal(const litryn_optimizer_builder *b,
                                              const litryn_note_measurements *notes)
{
    const litryn_plan_generation *was = last_generation(b->request);
    if (!b->stated || last_count(was) != b->reuse_was || !b->reuse_staging ||
        b->reuse_staging->saturated || !signatures_stand(b))
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    /* Without a flow no paragraph places another. With footnotes their bodies set the lines they
     * did: the cursor holds the notes owed, the placement of a later paragraph reads its own
     * notes' lines, and their places are made again after the text
     * (litryn_optimizer_notes_finish). A cell's lines have the narrowest region's measure. */
    if (!litryn_optimizer_simple_flow(b) || was->indexed != (b->fast != NULL) ||
        (b->request->flow && b->request->flow->cell_count &&
         was->regions.narrowest != b->narrowest) ||
        (b->notes_from != b->breaks.paragraph_count &&
         !litryn_note_measurements_equal(notes, was->notes)) ||
        (b->request->flow && !floors_stand(b)))
    {
        return LITRYN_PARAGRAPH_SPLICE_FLOW;
    }
    return was->complete ? LITRYN_PARAGRAPH_SPLICE_TAKEN : LITRYN_PARAGRAPH_SPLICE_STORE;
}

/* The bodies form the final range. Its measurement starts at the top
 * of the virtual suffix independent of text placement. Use exactly
 * the placement walk's change and dependency checks before taking it.
 * The virtual cursor and the plans it measures still name the end
 * of the regions. As many of them must be there, whatever they are. */
litryn_result litryn_optimizer_measure_bodies(litryn_optimizer_builder *b, bool fresh, bool *lent)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_plan_generation *was = last_generation(q);
    litryn_note_measurements_drop(b->notes);
    b->notes = NULL;
    *lent = !fresh && q->local_edit && was && was->plans &&
            was->regions.count == q->flow->region_count &&
            litryn_note_measurements_match(b, was->notes) &&
            splice_refusal(b, was->notes) == LITRYN_PARAGRAPH_SPLICE_TAKEN;
    if (!*lent)
    {
        return litryn_note_measurements_create(b, was ? was->allocator : b->result->allocator);
    }
    if (was->notes->references == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    b->notes = was->notes;
    ++b->notes->references;
    return LITRYN_OK;
}

/* Paragraphs held together: `count` from `paragraph` on, whole keep groups, their lines the
 * result's from `line` on, `selected` lines the fast search's before them and the last line before
 * them in `region` where that is held. They stand as they stood, or moved together in their region:
 * where the text before them ends now and ended, and where they end. */
typedef struct kept_run
{
    size_t paragraph, count, line, selected, region;
    bool stands;
    litryn_optimizer_cursor at, from, end; /* Of those that moved. */
} kept_run;

typedef struct litryn_optimizer_walker
{
    litryn_optimizer_builder *b;
    litryn_optimizer_place_fn place;
    void *user;
    /* The paragraph the build reached, and the last generation's it stands for. */
    size_t now, was;
    size_t rooms;          /* The first paragraph that may read a region that is other now. */
    litryn_vector stops;   /* litryn_walk_stop, ascending and apart. */
    litryn_vector kept;    /* kept_run */
    litryn_vector parts;   /* litryn_paragraph_start_splice */
    litryn_vector changed; /* The last generation's paragraphs whose plans are other now. */
    /* Where the paragraphs that do not stand as they stood begin, being gathered, and the growth
     * of the lines of those before (modular); where the last of them end. */
    size_t begun, grown, met;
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

/* Where the last generation's paragraph started. */
static const litryn_optimizer_cursor *stood(walker *w, size_t paragraph)
{
    const litryn_plan_generation *was = last_generation(w->b->request);
    return litryn_paragraph_start_read(&w->starts, was->begins, was->plans, paragraph);
}

static const reuse_plan *plan_was(walker *w, size_t paragraph)
{
    return litryn_driver_record_at(last_generation(w->b->request)->plans, &w->plans, paragraph);
}

/* Whether a note's body starts at paragraph i: each is set from the virtual suffix's top. */
static bool body_starts(const litryn_optimizer_builder *b, size_t i)
{
    return i >= b->notes_from && i < b->breaks.paragraph_count &&
           (i == b->notes_from ||
            b->request->flow->note_bodies[i] != b->request->flow->note_bodies[i - 1]);
}

/* Where the text before paragraph `now`, the last generation's `was`, ended in that: what a keep
 * group from it on was placed from. A table's row starts below that where its header rows stand
 * again above it or its table has a space. */
static litryn_optimizer_cursor entered(walker *w, size_t now, size_t was)
{
    if (!was || body_starts(w->b, now))
    {
        return *stood(w, was);
    }
    const litryn_optimizer_cursor before = *stood(w, was - 1);
    return plan_end(plan_was(w, was - 1), &before);
}

/* Where one of the last generation's cursors among the run's paragraphs is now. */
static litryn_optimizer_cursor kept_at(const kept_run *run, const litryn_optimizer_cursor *was)
{
    if (run->stands)
    {
        return *was;
    }
    const litryn_optimizer_cursor step = litryn_optimizer_cursor_step(&run->from, was);
    return litryn_optimizer_cursor_after(&run->at, &step);
}

/* The run that holds paragraph `pi`; NULL for none. */
static const kept_run *run_of(const walker *w, size_t pi)
{
    const kept_run *kept = w->kept.data;
    size_t low = 0;
    size_t high = w->kept.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (kept[middle].paragraph <= pi)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low && pi - kept[low - 1].paragraph < kept[low - 1].count ? &kept[low - 1] : NULL;
}

/* What paragraphs w->now on would be placed from, nothing held of them. */
static kept_run run_begin(const walker *w)
{
    const litryn_optimizer_builder *b = w->b;
    return (kept_run){.paragraph = w->now,
                      .line = b->result->line_count,
                      .selected = litryn_optimizer_fast_selected(b),
                      .region = b->result->held_region};
}

/* Where the last generation's line `line` stood. */
static litryn_paragraph_flow_line line_stood(walker *w, size_t line)
{
    const litryn_driver_sequence *plans = last_generation(w->b->request)->plans;
    litryn_driver_chunk chunk = {0};
    const size_t i = litryn_driver_sequence_find(plans, LITRYN_PLAN_LINES, line);
    (void)litryn_driver_sequence_chunk(plans, i, &chunk);
    return litryn_optimizer_plan_position(chunk.record, line - chunk.base[LITRYN_PLAN_LINES],
                                          stood(w, i));
}

/* A table in the middle of which a row's paragraph stands. */
static bool inside_table(const litryn_optimizer_builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell =
        f && pi < b->breaks.paragraph_count ? litryn_paragraph_flow_cell(f, pi) : 0;
    return cell && !(cell & LITRYN_FLOW_TABLE_OPENS);
}

/* The last generation's paragraph that opened the table its paragraph `was` was inside. */
static size_t table_opening(const litryn_optimizer_builder *b, size_t was)
{
    return litryn_driver_sequence_find_previous_flagged(last_generation(b->request)->plans, was,
                                                        LITRYN_PLAN_OPENS_TABLE);
}

/* Whether the table that paragraph `first` opens has the footer rows of the last generation's from
 * `was` on, which held back `reserve` for them: no edit opened or closed one after it, nor touched
 * the keep group that ends it. */
static bool footers_stand(const litryn_optimizer_builder *b, size_t first, size_t was,
                          litryn_layout_unit reserve)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (!reserve && !LITRYN_FLOW_HAS(f, row_roles, LITRYN_FLOW_HAS_ROW_ROLES))
    {
        return true;
    }
    const litryn_driver_sequence *plans = last_generation(b->request)->plans;
    const size_t closes = litryn_driver_sequence_find_flagged(plans, was, LITRYN_PLAN_ENDS_TABLE);
    size_t now;
    if (closes >= litryn_driver_sequence_count(plans) ||
        litryn_edit_index_side(&b->edits, closes, &now) == LITRYN_EDIT_INSIDE)
    {
        return false;
    }
    size_t k = litryn_edit_index_begun(&b->edits, was);
    for (k -= k > 0; k < b->edits.count && b->edits.range[k].start < closes; ++k)
    {
        const size_t begin = b->edits.range[k].start + b->edits.moved[k];
        for (size_t i = begin > first ? begin : first + 1; i < begin + b->edits.range[k].length;
             ++i)
        {
            if (litryn_paragraph_flow_cell(f, i) &
                (LITRYN_FLOW_TABLE_OPENS | LITRYN_FLOW_TABLE_CLOSES))
            {
                return false;
            }
        }
    }
    size_t group = now;
    while (group && litryn_optimizer_kept_on(b, group - 1))
    {
        --group;
    }
    return !litryn_edit_index_meets(&b->edits, group, now + 1);
}

bool litryn_optimizer_table_was(const litryn_optimizer_builder *b, litryn_optimizer_table *t)
{
    walker *w = b->walker;
    if (!w)
    {
        return false;
    }
    size_t edit = 0;
    size_t was = litryn_edit_index_last(&b->edits, t->first, &edit);
    if (was == SIZE_MAX)
    {
        /* An edit's: the table whose rows go on after it. */
        const litryn_edit_range *run = &b->edits.range[edit];
        was = inside_table(b, run->start + b->edits.moved[edit] + run->length)
                  ? table_opening(b, run->end)
                  : SIZE_MAX;
    }
    const litryn_optimizer_row *row =
        was == SIZE_MAX ? NULL : litryn_optimizer_plan_row(plan_was(w, was));
    if (!row || !row->opens)
    {
        return false;
    }
    t->reserve = row->reserve;
    t->settled = footers_stand(b, t->first, was, row->reserve);
    return true;
}

/* The text before paragraph `now` is held, or it is placed there: the table it ends inside is the
 * builder's last. */
static litryn_result table_entered(walker *w, size_t now)
{
    litryn_optimizer_builder *b = w->b;
    const kept_run *run = now && inside_table(b, now) ? run_of(w, now - 1) : NULL;
    if (!run)
    {
        return LITRYN_OK;
    }
    const size_t at = walk_was(b, now - 1) + 1;
    const size_t was = table_opening(b, at);
    const litryn_optimizer_row *row =
        was == SIZE_MAX ? NULL : litryn_optimizer_plan_row(plan_was(w, was));
    if (!row)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t first = now - (at - was);
    const litryn_optimizer_table *tables = b->tables.data;
    if (was < walk_was(b, run->paragraph) ||
        (b->tables.length && tables[b->tables.length - 1].first == first))
    {
        return LITRYN_OK; /* It is. */
    }
    const litryn_optimizer_table table = {.first = first,
                                          .region =
                                              run->stands ? stood(w, was)->region : run->at.region,
                                          .header = row->header,
                                          .reserve = row->reserve,
                                          .held = true,
                                          .settled = footers_stand(b, first, was, row->reserve)};
    return litryn_vector_append(&b->tables, &table, 1);
}

/* Whether the rows from w->now on, where that is inside a table, read of it what they read: what is
 * held back in every region, whether any region follows its first, and, with `header`, how far down
 * a later part begins. */
static bool table_alike(walker *w, bool header)
{
    const litryn_optimizer_builder *b = w->b;
    if (!inside_table(b, w->now))
    {
        return true;
    }
    const litryn_optimizer_table *t =
        (const litryn_optimizer_table *)b->tables.data + b->tables.length - 1;
    const size_t was = table_opening(b, w->was);
    const litryn_optimizer_row *row =
        was == SIZE_MAX ? NULL : litryn_optimizer_plan_row(plan_was(w, was));
    return row && row->reserve == t->reserve && (!header || row->header == t->header) &&
           (stood(w, was)->region + 1 < last_generation(b->request)->regions.count) ==
               (t->region + 1 < b->request->flow->region_count);
}

/* Whether the last generation kept the paragraph w->now on with the one before it. */
static bool kept_before(walker *w)
{
    const reuse_plan *before =
        w->was && w->now != w->b->notes_from ? plan_was(w, w->was - 1) : NULL;
    return before && before->next;
}

/* The paragraphs up to `to` stand as they stood. */
static litryn_result stand(walker *w, size_t to, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_driver_sequence *plans = last_generation(b->request)->plans;
    kept_run run = run_begin(w);
    run.count = to - w->now;
    run.stands = true;
    size_t from[LITRYN_DRIVER_SPACES];
    size_t past[LITRYN_DRIVER_SPACES];
    const size_t bytes = litryn_driver_sequence_bases(plans, w->was, from);
    const size_t end = litryn_driver_sequence_bases(plans, w->was + run.count, past);
    const size_t lines = past[LITRYN_PLAN_LINES] - from[LITRYN_PLAN_LINES];
    TRY(litryn_objects_walk_hold(&w->objects, b, w->now, to));
    TRY(litryn_vector_append(&w->kept, &run, 1));
    TRY(hold(w, run.count, lines, end - bytes, held));
    if (*held && lines)
    {
        b->result->held_region = line_stood(w, past[LITRYN_PLAN_LINES] - 1).region;
    }
    b->cursor = *held ? entered(w, w->now, w->was) : b->cursor;
    return *held ? table_entered(w, w->now) : LITRYN_OK;
}

litryn_paragraph_flow_line litryn_optimizer_held_line(const litryn_optimizer_builder *b,
                                                      size_t line)
{
    walker *w = b->walker;
    const kept_run *kept = w->kept.data;
    size_t low = 0;
    size_t high = w->kept.length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (kept[middle].line <= line)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    const kept_run *by = &kept[low];
    size_t before[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(last_generation(b->request)->plans,
                                       walk_was(b, by->paragraph), before);
    litryn_paragraph_flow_line l = line_stood(w, before[LITRYN_PLAN_LINES] + (line - by->line));
    if (!by->stands)
    {
        l.region = by->at.region;
        l.block_start += by->at.used - by->from.used;
    }
    return l;
}

/* The keep group from paragraph `first` on, of those up to `end` that stand as they stood: at the
 * most how far it asked the regions, in any of its tries. The paragraph after it. */
static size_t group_asked(walker *w, size_t first, size_t end, litryn_paragraph_depth *asked)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t shift = first - walk_was(b, first); /* Modular. */
    bool moved_on = false; /* It was placed elsewhere first, or with another cut. */
    size_t i = first;
    *asked = (litryn_paragraph_depth){.end = INT64_MIN};
    for (bool more = true; more; ++i)
    {
        const litryn_optimizer_cursor at = *stood(w, i - shift);
        const reuse_plan *e = litryn_driver_record_at(was->plans, &w->plans, i - shift);
        const size_t count = plan_lines(e);
        litryn_paragraph_flow_line last;
        if (count)
        {
            last = litryn_optimizer_line_position(plan_line(e, count - 1)->value.flow, &at);
        }
        *asked = litryn_optimizer_deeper(
            *asked, litryn_optimizer_paragraph_asked(&at, count ? &last : NULL,
                                                     at.region + e->reach, !e->free));
        moved_on |= e->floor != litryn_paragraph_flow_start_region(b->given, i) ||
                    !litryn_optimizer_uncut(&e->cut);
        more = i + 1 < end && i < f->keep_count && litryn_paragraph_flow_keep(f, i).with_next;
    }
    if (moved_on)
    {
        *asked = (litryn_paragraph_depth){stood(w, i - shift)->region + was->reads_on, INT64_MAX};
    }
    return i;
}

/* The first keep group of the paragraphs [begin, end), which stand as they stood, that could have
 * asked for `region`; `end` where none could. */
static size_t group_asking(walker *w, size_t region, size_t begin, size_t end)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_paragraph_flow *f = b->request->flow;
    size_t i = litryn_edit_index_place(
        &b->edits, litryn_paragraph_start_reaching(
                       was->begins, region > was->reads_on ? region - was->reads_on : 0,
                       &w->b->report.counted.walked));
    i = i < begin ? begin : i < end ? i : end;
    while (i > begin && i <= f->keep_count && litryn_paragraph_flow_keep(f, i - 1).with_next)
    {
        --i;
    }
    return i;
}

litryn_paragraph_depth litryn_optimizer_held_asked(const litryn_optimizer_builder *b, size_t begin,
                                                   size_t end)
{
    walker *w = b->walker;
    const litryn_optimizer_cursor at = *stood(w, walk_was(b, begin) + (end - begin));
    litryn_paragraph_depth all = {at.region, at.used};
    for (size_t i = group_asking(w, at.region, begin, end); i < end;)
    {
        litryn_paragraph_depth asked;
        i = group_asked(w, i, end, &asked);
        all = litryn_optimizer_deeper(all, asked);
    }
    return all;
}

size_t litryn_optimizer_held_reached(const litryn_optimizer_builder *b, size_t begin, size_t end,
                                     const litryn_paragraph_wrap *block)
{
    walker *w = b->walker;
    for (size_t i = group_asking(w, block->region, begin, end); i < end;)
    {
        litryn_paragraph_depth asked;
        const size_t group = i;
        i = group_asked(w, group, end, &asked);
        if (litryn_optimizer_asked(asked, block->region, block->top))
        {
            return group;
        }
    }
    return end;
}

void litryn_optimizer_held_group(const litryn_optimizer_builder *b, size_t first,
                                 litryn_optimizer_group *group)
{
    walker *w = b->walker;
    const kept_run *run = run_of(w, first);
    first = run->stands ? first : run->paragraph;
    const litryn_driver_sequence *plans = last_generation(b->request)->plans;
    size_t from[LITRYN_DRIVER_SPACES];
    size_t past[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(plans, walk_was(b, run->paragraph), from);
    (void)litryn_driver_sequence_bases(plans, walk_was(b, first), past);
    const size_t lines = past[LITRYN_PLAN_LINES] - from[LITRYN_PLAN_LINES];
    *group = (litryn_optimizer_group){
        .paragraph = first,
        .line = run->line + lines,
        .automatic = litryn_hyphenation_first_candidate(&b->hyphens, first),
        .selected = run->selected,
        .cursor = run->stands ? entered(w, first, walk_was(b, first)) : run->at,
        .held_region = lines ? line_stood(w, past[LITRYN_PLAN_LINES] - 1).region : run->region};
}

litryn_result litryn_optimizer_walk_back(litryn_optimizer_builder *b, size_t first)
{
    walker *w = b->walker;
    while (w && w->kept.length)
    {
        kept_run *last = (kept_run *)w->kept.data + w->kept.length - 1;
        if (last->paragraph < first)
        {
            if (last->count > first - last->paragraph)
            {
                last->count = first - last->paragraph;
                TRY(last->stands ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT); /* They go whole. */
            }
            break;
        }
        --w->kept.length;
    }
    return w ? table_entered(w, first) : LITRYN_OK;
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

/* Whether the last generation's cursor and where it is in the run now both leave more than `below`
 * of the region above its end, of which `extent` is where that is, and above a wrap from `free_to`.
 */
static bool inside(const kept_run *run, const litryn_optimizer_cursor *was,
                   litryn_layout_unit extent, litryn_layout_unit below, litryn_layout_unit free_to)
{
    const litryn_optimizer_cursor now = kept_at(run, was);
    return !(was->used >= extent - was->area - below || now.used >= extent - now.area - below ||
             now.used > free_to);
}

/* Whether a paragraph that the last generation placed as plan `e`, from `was`, may move with the
 * run: set free there, without a break, a cut or a floor above, in one region. */
static bool may_move(const litryn_optimizer_builder *b, const kept_run *run, size_t pi,
                     const reuse_plan *e, const litryn_optimizer_cursor *was)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor *step = plan_step(e);
    return was->region == run->from.region && e->ready && e->free && e->body->length &&
           litryn_optimizer_uncut(&e->cut) && !e->step.region && e->step.used >= 0 &&
           !step->region && step->pending == step->due && !litryn_paragraph_flow_break(f, pi) &&
           e->floor == litryn_paragraph_flow_start_region(f, pi) && e->floor <= run->at.region &&
           e->floor <= run->from.region;
}

/* As many of the paragraphs up to `to` as move with the cursor inside its region: whole keep groups
 * that the last generation set free without a break, a cut or a floor above, from a start alike,
 * none with an object the text goes around, and that end before the region does from both and here
 * before a wrap's block they could meet, a table's body rows with room for its footer rows below
 * them. A row's cells stand by each other, so a row that was the end of a longer one does not. On
 * the baseline grid a paragraph moves by whole increments only, both starts past the grid's start
 * by the tolerance, where litryn_layout_grid_place repeats with the grid. */
static litryn_result moved(walker *w, size_t to, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_flow *f = b->request->flow;
    kept_run run = run_begin(w);
    run.at = b->cursor;
    run.from = entered(w, w->now, w->was);
    litryn_layout_unit extent;
    size_t lines = 0;
    size_t bytes = 0;
    *held = true;
    if (!alike(b, &run.at, &run.from, &extent) || !table_alike(w, false) ||
        (inside_table(b, w->now) && kept_before(w)))
    {
        return LITRYN_OK;
    }
    const bool suffix = run.at.region >= f->region_count;
    const litryn_layout_unit distance = run.at.used - run.from.used;
    /* A region's first line may stand above its top (litryn_optimizer_grid_top). */
    const litryn_layout_unit free_to =
        litryn_optimizer_free_to(b, run.at.region, run.at.used ? run.at.used : INT64_MIN);
    litryn_layout_unit reserve =
        inside_table(b, w->now)
            ? ((const litryn_optimizer_table *)b->tables.data)[b->tables.length - 1].reserve
            : 0;
    const size_t object = f->objects ? f->objects->next(f->objects->user, w->now) : SIZE_MAX;
    const size_t stop = object < to ? object : to;
    /* A table that opens here holds back what it did there: both in the last region, or neither. */
    const bool opens = (run.from.region + 1 < last_generation(b->request)->regions.count) ==
                       (run.at.region + 1 < f->region_count);
    for (size_t k = 0, more = 0, taken = 0; w->now + k < stop; ++k)
    {
        const size_t pi = w->now + k;
        const litryn_optimizer_cursor from = *stood(w, w->was + k);
        const reuse_plan *e = plan_was(w, w->was + k);
        const litryn_optimizer_row *row = e ? litryn_optimizer_plan_row(e) : NULL;
        ++b->report.counted.walked;
        if ((k && body_starts(b, pi)) || !e || !may_move(b, &run, pi, e, &from) ||
            (row && row->opens && !opens) ||
            (!suffix && f->grid_increment && litryn_paragraph_flow_grid(f, pi) &&
             (distance % f->grid_increment ||
              from.used + distance <= f->grid_start + f->grid_tolerance ||
              from.used <= f->grid_start + f->grid_tolerance)))
        {
            break;
        }
        /* Its own lines end above its region's end, and so does the row it closes. */
        const litryn_optimizer_cursor own = litryn_optimizer_cursor_after(&from, &e->step);
        const litryn_optimizer_cursor end = plan_end(e, &from);
        reserve = row && row->opens ? row->reserve : reserve;
        const bool body = row && litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_BODY;
        if (!inside(&run, &own, extent, 0, free_to) ||
            !inside(&run, &end, extent, body ? reserve : 0, free_to))
        {
            break;
        }
        more += plan_lines(e);
        taken += plan_bytes(e);
        if (!litryn_optimizer_kept_on(b, pi))
        {
            run.count = k + 1;
            run.end = kept_at(&run, &end);
            lines = more;
            bytes = taken;
        }
    }
    if (!run.count)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_group group = {
        .paragraph = run.paragraph,
        .line = run.line,
        .automatic = litryn_hyphenation_first_candidate(&b->hyphens, run.paragraph),
        .selected = run.selected,
        .cursor = run.at,
        .held_region = run.region};
    TRY(litryn_vector_append(&w->kept, &run, 1));
    TRY(litryn_objects_walk_moved(b, &group, &run.end));
    TRY(hold(w, run.count, lines, bytes, held));
    b->result->held_region = lines ? run.end.region : b->result->held_region;
    b->cursor = run.end;
    return *held ? table_entered(w, w->now) : LITRYN_OK;
}

/* Paragraphs placed from the cursor until a keep group starts at or past `stop`. *held false where
 * the build ends there. */
static litryn_result placed(walker *w, size_t stop, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    size_t reached = 0;
    size_t automatic = 0;
    TRY(w->place(w->user, w->now, litryn_hyphenation_first_candidate(&b->hyphens, w->now), stop,
                 &reached, &automatic));
    *held = b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (!*held)
    {
        return LITRYN_OK;
    }
    if (reached < stop || automatic != litryn_hyphenation_first_candidate(&b->hyphens, reached))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->was = walk_was(b, reached);
    w->now = reached;
    return LITRYN_OK;
}

/* The paragraphs of the run, among those whose starts are found again. */
static litryn_result starts_kept(walker *w, const kept_run *run)
{
    const size_t to = run->paragraph + run->count;
    const size_t shift = run->paragraph - walk_was(w->b, run->paragraph); /* Modular. */
    for (size_t from = run->paragraph; from < to;)
    {
        const litryn_optimizer_cursor first = *stood(w, from - shift);
        const size_t end = w->starts.end + shift < to ? w->starts.end + shift : to;
        const litryn_optimizer_cursor last = *stood(w, end - 1 - shift);
        const litryn_optimizer_cursor past = plan_end(plan_was(w, end - 1 - shift), &last);
        const litryn_optimizer_cursor at = kept_at(run, &first);
        const litryn_optimizer_cursor met = kept_at(run, &past);
        TRY(litryn_paragraph_start_note(&w->begins, from, &at, &met));
        from = end;
    }
    return LITRYN_OK;
}

/* The run of the last generation's starts that holds its paragraph `at`, and that run's first
 * paragraph. */
static size_t start_run(const walker *w, size_t at, litryn_driver_chunk *run)
{
    const litryn_driver_sequence *begins = last_generation(w->b->request)->begins;
    const size_t i = litryn_driver_sequence_find(begins, LITRYN_STARTS_PARAGRAPHS, at);
    *run = (litryn_driver_chunk){0};
    (void)litryn_driver_sequence_chunk(begins, i, run);
    return i;
}

/* The part of the starts found last ends where the paragraphs stand again (w->met): the run that
 * one is in goes on as it did, from there or from where the part's own last run reaches it. */
static litryn_result part_end(walker *w)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    litryn_paragraph_start_splice *part =
        (litryn_paragraph_start_splice *)w->parts.data + w->parts.length - 1;
    part->end = litryn_driver_sequence_count(was->begins);
    part->past = b->breaks.paragraph_count;
    if (w->met < part->past)
    {
        const size_t at = walk_was(b, w->met);
        litryn_driver_chunk run;
        const size_t i = start_run(w, at, &run);
        const size_t first = run.base[LITRYN_STARTS_PARAGRAPHS];
        const litryn_optimizer_cursor start = *stood(w, at);
        const litryn_optimizer_cursor end = *stood(w, last_count(was));
        TRY(litryn_paragraph_start_note(&w->begins, w->met, &start, &end));
        const litryn_paragraph_start *found = w->begins.runs.data;
        const bool own = first == at && found[w->begins.runs.length - 1].paragraph == w->met;
        w->begins.runs.length -= own; /* It starts where its run did, a run now too. */
        part->end = own ? i : i + 1;
        part->past = own ? w->met : w->met + (first + run.count[LITRYN_STARTS_PARAGRAPHS] - at);
    }
    part->count = w->begins.runs.length - part->from;
    return LITRYN_OK;
}

/* From paragraph `pi` on, whose last one stood, the starts are found again: from the run on that
 * holds it, or, where it or its last one starts elsewhere than the text before it ends, as a
 * table's row may, from the one that hands on its start. What stands between two parts that would
 * meet in a run or stand side by side is of one with them. */
static litryn_result part_begin(walker *w, size_t pi)
{
    const litryn_paragraph_flow *f = w->b->request->flow;
    const size_t at = walk_was(w->b, pi);
    litryn_optimizer_cursor before = {0};
    size_t from = at;
    if (at)
    {
        const litryn_optimizer_cursor last = *stood(w, at - 1);
        before = plan_end(plan_was(w, at - 1), &last);
        from -= (f && litryn_paragraph_flow_cell(f, pi)) ||
                !litryn_optimizer_same_cursor(&before, stood(w, at));
    }
    litryn_driver_chunk run;
    if (w->parts.length)
    {
        const size_t met = start_run(w, walk_was(w->b, w->met), &run);
        if (start_run(w, from, &run) <= met + 1)
        {
            const kept_run between = {.paragraph = w->met, .count = pi - w->met, .stands = true};
            return starts_kept(w, &between);
        }
        TRY(part_end(w));
    }
    const size_t i = start_run(w, from, &run);
    const size_t first = run.base[LITRYN_STARTS_PARAGRAPHS];
    /* The first paragraph's follows the text's own start. */
    const litryn_paragraph_start_splice part = {.first = first ? i : 0,
                                                .from = w->begins.runs.length};
    TRY(litryn_vector_append(&w->parts, &part, 1));
    w->begins.end.region = SIZE_MAX; /* Its first run goes on with no earlier part's. */
    if (first == at)
    {
        return LITRYN_OK;
    }
    /* The run of the paragraphs before goes on where it starts inside one. */
    const litryn_optimizer_cursor top = *stood(w, first);
    return litryn_paragraph_start_note(&w->begins, pi - (at - first), &top, &before);
}

static litryn_layout_unit plan_height(void *user, size_t line)
{
    const litryn_paragraph_flow_line *l = &plan_line(user, line)->value.flow;
    return l->above + l->below;
}

/* Whether the notes' bodies' paragraph pi, placed as plan `e`, has the lines the last generation's
 * measurement gives it: those of the one that stood as far from the text's end. Any has those of a
 * measurement of this build. */
static litryn_result body_stood(walker *w, size_t pi, reuse_plan *e, bool *same)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    *same = b->notes != was->notes;
    if (*same)
    {
        return LITRYN_OK;
    }
    const size_t gone = last_count(was) - b->breaks.paragraph_count; /* Modular. */
    size_t first[LITRYN_DRIVER_SPACES];
    size_t from[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(was->plans, b->notes_from + gone, first);
    (void)litryn_driver_sequence_bases(was->plans, pi + gone, from);
    const reuse_plan *last = litryn_driver_record_at(was->plans, &w->plans, pi + gone);
    if (plan_lines(e) != plan_lines(last))
    {
        return LITRYN_OK;
    }
    return litryn_optimizer_body_measured(b, pi, plan_lines(e),
                                          from[LITRYN_PLAN_LINES] - first[LITRYN_PLAN_LINES],
                                          plan_height, e, same);
}

/* Paragraph pi, placed: where it starts, and which of the last generation's have other plans than
 * they had, an edit's all of them. *held false where it has no plan to keep, or is of a note whose
 * lines are others than the text was placed by. */
static litryn_result gather_placed(walker *w, size_t pi, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    litryn_optimizer_cursor at;
    reuse_plan *e = fresh_plan(b->reuse_staging, pi, &at);
    *held = e && e->ready;
    if (*held && pi >= b->notes_from)
    {
        TRY(body_stood(w, pi, e, held));
    }
    if (!*held)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_cursor end = plan_end(e, &at);
    TRY(litryn_paragraph_start_note(&w->begins, pi, &at, &end));
    size_t edit = 0;
    const size_t was = litryn_edit_index_last(&b->edits, pi, &edit);
    if (was != SIZE_MAX)
    {
        const bool same =
            litryn_driver_record_at(last_generation(b->request)->plans, &w->plans, was) == e;
        return same ? LITRYN_OK : litryn_vector_append(&w->changed, &was, 1);
    }
    const litryn_edit_range *run = &b->edits.range[edit];
    for (size_t i = run->start; pi == run->start + b->edits.moved[edit] && i < run->end; ++i)
    {
        TRY(litryn_vector_append(&w->changed, &i, 1));
    }
    return LITRYN_OK;
}

/* The last generation's lines before its paragraph `at`. */
static size_t lines_before(const walker *w, size_t at)
{
    size_t base[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(last_generation(w->b->request)->plans, at, base);
    return base[LITRYN_PLAN_LINES];
}

/* The paragraphs from w->begun on do not stand as they stood, up to `pi`, whose first line is
 * `line`. */
static litryn_result stretch_end(walker *w, size_t pi, size_t line)
{
    const litryn_edit_range paragraphs = {
        .start = walk_was(w->b, w->begun), .end = walk_was(w->b, pi), .length = pi - w->begun};
    litryn_edit_range lines = {.start = lines_before(w, paragraphs.start),
                               .end = lines_before(w, paragraphs.end)};
    lines.length = line - (lines.start + w->grown);
    w->grown += lines.length - (lines.end - lines.start);
    w->met = pi;
    return litryn_stretch_list_add(&w->b->result->stretch_list, paragraphs, lines);
}

/* The stretches of paragraphs that do not stand as they stood; where each of these starts now, in
 * parts, and which have other plans. *held false where one placed has no plan to keep. */
static litryn_result gather(walker *w, bool *held)
{
    const size_t now = w->b->breaks.paragraph_count;
    const kept_run *kept = w->kept.data;
    size_t k = 0;
    bool open = false;
    for (size_t pi = 0; *held && pi < now;)
    {
        const kept_run *run = k < w->kept.length && kept[k].paragraph == pi ? &kept[k++] : NULL;
        if (run && run->stands)
        {
            TRY(open ? stretch_end(w, pi, run->line) : LITRYN_OK);
            open = false;
            pi += run->count;
            continue;
        }
        if (!open)
        {
            w->begun = pi;
            TRY(part_begin(w, pi));
        }
        open = true;
        if (run)
        {
            TRY(starts_kept(w, run));
            pi += run->count;
            continue;
        }
        TRY(gather_placed(w, pi++, held));
    }
    if (!*held)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_result *r = w->b->result;
    const size_t were[2] = {w->b->reuse_was, lines_before(w, w->b->reuse_was)};
    const size_t are[2] = {now, r->line_count};
    TRY(open ? stretch_end(w, now, r->line_count) : LITRYN_OK);
    TRY(litryn_stretch_list_settle(&r->stretch_list, were, are, &r->stretches));
    return w->parts.length ? part_end(w) : LITRYN_OK;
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
    (void)prefix;
    (void)bases;
    *made = why == LITRYN_DRIVER_NAMED;
    if (!*made)
    {
        return LITRYN_OK;
    }
    const size_t past = litryn_edit_index_place(&c->b->edits, *end);
    for (size_t i = litryn_edit_index_place(&c->b->edits, at); i < past; ++i)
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
 * for the parts found again. */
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
    litryn_driver_sequence *begins = NULL;
    const litryn_result s =
        litryn_paragraph_starts_splice(r->allocator, was->begins, w->parts.data, w->parts.length,
                                       &w->begins, cold ? cold->begins : NULL, &begins);
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(plans);
        return s;
    }
    r->plans = plans;
    r->begins = begins;
    return LITRYN_OK;
}

/* The first paragraph to place where paragraph `start` is placed: its keep group's, and none before
 * it was set again around an object whose own text is placed. */
static size_t stop_first(const walker *w, size_t start)
{
    const litryn_paragraph_flow *f = w->b->request->flow;
    for (;;)
    {
        size_t first = start;
        while (f && first && first != w->b->notes_from && first <= f->keep_count &&
               litryn_paragraph_flow_keep(f, first - 1).with_next)
        {
            --first;
        }
        first = litryn_objects_walk_start(&w->objects, first);
        if (first == start)
        {
            return start;
        }
        start = first;
    }
}

static int stop_order(const void *x, const void *y)
{
    const size_t a = ((const litryn_walk_stop *)x)->first;
    const size_t b = ((const litryn_walk_stop *)y)->first;
    return (a > b) - (a < b);
}

/* What must be placed: the edits' paragraphs, the first that may read a region that is other now,
 * and the text of the objects that go elsewhere or may. */
static litryn_result stops_find(walker *w)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    for (size_t i = 0; i < b->edits.count; ++i)
    {
        const size_t first = b->edits.range[i].start + b->edits.moved[i];
        const litryn_walk_stop stop = {first, first + b->edits.range[i].length};
        TRY(litryn_vector_append(&w->stops, &stop, 1));
    }
    const size_t other = b->reuse_rooms.first;
    w->rooms = SIZE_MAX;
    if (b->request->flow && other != SIZE_MAX)
    {
        /* A keep group may have read a few regions past the one it ends in. */
        const size_t region = other > was->reads_on ? other - was->reads_on : 0;
        const size_t reaches = litryn_paragraph_start_reaching(
            was->begins, region < was->regions.count ? region : was->regions.count,
            &b->report.counted.walked);
        const size_t first = litryn_edit_index_place(&b->edits, reaches);
        const litryn_walk_stop stop = {first, first + 1};
        TRY(litryn_vector_append(&w->stops, &stop, 1));
        w->rooms = stop_first(w, first);
    }
    TRY(litryn_objects_walk_stops(&w->objects, b, w->rooms, &w->stops));
    litryn_walk_stop *stops = w->stops.data;
    for (size_t i = 0; i < w->stops.length; ++i)
    {
        stops[i].first = stop_first(w, stops[i].first);
    }
    if (w->stops.length > 1)
    {
        qsort(stops, w->stops.length, sizeof(*stops), stop_order);
    }
    size_t count = 0;
    for (size_t i = 0; i < w->stops.length; ++i)
    {
        if (!count || stops[i].first > stops[count - 1].end)
        {
            stops[count++] = stops[i];
        }
        else if (stops[i].end > stops[count - 1].end)
        {
            stops[count - 1].end = stops[i].end;
        }
    }
    w->stops.length = count;
    litryn_objects_walk_fold(&w->objects, stops, count);
    return LITRYN_OK;
}

/* Whether the paragraphs from the one reached up to `to` stand as they stood. One that the last
 * generation kept with the one before it may have stood split only for that one's sake. Before a
 * region that is other than the last generation's, a cursor equal to its own proves nothing of
 * them, but each region is compared as paragraphs move in it. */
static bool stands(walker *w, size_t to)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_optimizer_cursor from = entered(w, w->now, w->was);
    if (!litryn_optimizer_same_cursor(&b->cursor, &from) || !table_alike(w, true))
    {
        return false;
    }
    return !kept_before(w) &&
           (!b->request->flow || w->now < w->rooms ||
            litryn_optimizer_regions_stand(&was->regions, b->request->flow, &b->reuse_rooms,
                                           b->cursor.region)) &&
           litryn_objects_walk_stand(&w->objects, b, w->now, to);
}

/* Every paragraph, from the text's start. *held false where the store holds not every plan. */
static litryn_result walk(walker *w, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const size_t now = b->breaks.paragraph_count;
    const litryn_walk_stop *stops = w->stops.data;
    size_t next = 0;
    *held = true;
    b->cursor = (litryn_optimizer_cursor){0};
    while (*held && w->now < now)
    {
        while (next < w->stops.length && stops[next].end <= w->now)
        {
            ++next;
        }
        if (next < w->stops.length && stops[next].first <= w->now)
        {
            TRY(placed(w, stops[next].end, held));
            continue;
        }
        const size_t to = next < w->stops.length ? stops[next].first : now;
        if (body_starts(b, w->now))
        {
            b->cursor = (litryn_optimizer_cursor){.region = b->request->flow->region_count};
        }
        if (stands(w, to))
        {
            TRY(stand(w, to, held));
            continue;
        }
        const size_t from = w->now;
        TRY(moved(w, to, held));
        if (*held && w->now == from)
        {
            TRY(placed(w, from + 1, held));
        }
    }
    return *held ? gather(w, held) : LITRYN_OK;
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
static void walk_clear(litryn_optimizer_builder *b)
{
    litryn_optimizer_reuse_clear(b);
    litryn_optimizer_result_clear(b->result);
    litryn_optimizer_objects_clear(b);
    litryn_optimizer_tables_rewind(b, 0);
    litryn_vector_clear(&b->learnt);
    litryn_optimizer_fast_rewind(b, 0);
    b->result->held_region = 0;
    b->cursor = (litryn_optimizer_cursor){0};
}

static litryn_result walker_init(walker *w)
{
    const litryn_allocator a = w->b->result->allocator;
    TRY(litryn_stretch_list_init(&w->b->result->stretch_list, a));
    TRY(litryn_vector_init(&w->stops, a, sizeof(litryn_walk_stop), _Alignof(litryn_walk_stop)));
    TRY(litryn_vector_init(&w->kept, a, sizeof(kept_run), _Alignof(kept_run)));
    TRY(litryn_vector_init(&w->parts, a, sizeof(litryn_paragraph_start_splice),
                           _Alignof(litryn_paragraph_start_splice)));
    TRY(litryn_vector_init(&w->changed, a, sizeof(size_t), _Alignof(size_t)));
    return litryn_paragraph_start_runs_init(&w->begins, a);
}

static void walker_destroy(walker *w)
{
    litryn_objects_walk_end(&w->objects);
    litryn_vector_destroy(&w->stops);
    litryn_vector_destroy(&w->kept);
    litryn_vector_destroy(&w->parts);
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
    b->splice = splice_refusal(b, b->notes);
    if (b->splice != LITRYN_PARAGRAPH_SPLICE_TAKEN)
    {
        return LITRYN_OK;
    }
    walker w = {.b = b, .place = place, .user = user};
    litryn_paragraph_reuse *whole = NULL;
    bool alike = true;
    bool held = false;
    litryn_result s = walker_init(&w);
    s = s == LITRYN_OK ? litryn_objects_walk_begin(&w.objects, b, &alike) : s;
    b->walker = &w;
    s = s == LITRYN_OK && alike ? stops_find(&w) : s;
    s = s == LITRYN_OK && alike ? walk(&w, &held) : s;
    if (s == LITRYN_OK && !held)
    {
        /* Every paragraph is placed from the first. What the walk refused may stand there: it read
         * the last heights of the notes' bodies, which it places after the text. */
        walk_clear(b);
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
    }
    b->walker = NULL;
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
    if (s != LITRYN_OK || !held)
    {
        b->splice = alike ? LITRYN_PARAGRAPH_SPLICE_PLACEMENT : LITRYN_PARAGRAPH_SPLICE_FLOW;
        return s;
    }
    const size_t now = b->breaks.paragraph_count;
    litryn_paragraph_optimizer_result *out = b->result;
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
