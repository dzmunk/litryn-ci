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
 * placed after them reaches them: from the keep group it reaches on they are placed.
 * Where paragraphs of another span class follow, the text goes on in regions that follow from where
 * the run of those before ends (paragraph_bands.c), and where the text ends its last frame may
 * balance: that stands as it stood with the paragraphs it follows from, or is made from those, all
 * of them placed (run_ends). */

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
    const litryn_plan_generation *was = store_generation(b->request);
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
static litryn_paragraph_splice splice_refusal(const litryn_optimizer_builder *b)
{
    const litryn_plan_generation *was = last_generation(b->request);
    if (!b->stated || last_count(was) != b->reuse_was || !b->reuse_staging ||
        b->reuse_staging->saturated || !signatures_stand(b))
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    /* Without a flow no paragraph places another. With footnotes a paragraph whose own have other
     * lines is placed (stops_notes), the cursor holds those owed, and their places are made again
     * after the text (litryn_optimizer_notes_finish); every area opens below the same gap. A
     * cell's lines have the narrowest region's measure. */
    const litryn_paragraph_flow *f = b->request->flow;
    if (b->request->line_measure_count || was->indexed != (b->fast != NULL) ||
        (f && f->cell_count && was->regions.narrowest != b->narrowest) ||
        (f && f->note_count && was->notes && was->notes->gap != f->note_gap) ||
        (f && !floors_stand(b)))
    {
        return LITRYN_PARAGRAPH_SPLICE_FLOW;
    }
    return was->complete ? LITRYN_PARAGRAPH_SPLICE_TAKEN : LITRYN_PARAGRAPH_SPLICE_STORE;
}

bool litryn_optimizer_edits_hold(const litryn_optimizer_builder *b)
{
    return b->request->local_edit && last_generation(b->request) &&
           splice_refusal(b) == LITRYN_PARAGRAPH_SPLICE_TAKEN;
}

/* Paragraphs held together: `count` from `paragraph` on, whole keep groups, their lines the
 * result's from `line` on, `selected` lines the fast search's before them and the last line before
 * them in `region` where that is held. They stand as they stood, the note lines from theirs on
 * numbered `notes` further on (modular), or moved together in their region: where the text before
 * them ends now and ended, and where they end. */
typedef struct kept_run
{
    size_t paragraph, count, line, selected, region;
    bool stands;
    size_t notes;                          /* Of those that stand. */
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
    const litryn_plan_generation *was = store_generation(w->b->request);
    return litryn_paragraph_start_read(&w->starts, was->begins, was->plans, paragraph);
}

static const reuse_plan *plan_was(walker *w, size_t paragraph)
{
    return litryn_driver_record_at(store_generation(w->b->request)->plans, &w->plans, paragraph);
}

/* Whether a note's body starts at paragraph i: each is set from the virtual suffix's top. */
static bool body_starts(const litryn_optimizer_builder *b, size_t i)
{
    return i >= b->notes_from && i < b->breaks.paragraph_count &&
           (i == b->notes_from ||
            b->request->flow->note_bodies[i] != b->request->flow->note_bodies[i - 1]);
}

/* The last generation's run that its paragraph `at` was of. */
static const litryn_optimizer_run *run_was(const walker *w, size_t at)
{
    return litryn_optimizer_run_at(store_generation(w->b->request)->bands, at, false);
}

/* Where the text before the last generation's paragraph `was` ended. */
static litryn_optimizer_cursor ended(walker *w, size_t was)
{
    if (!was)
    {
        return (litryn_optimizer_cursor){0};
    }
    const litryn_optimizer_cursor before = *stood(w, was - 1);
    return plan_end(plan_was(w, was - 1), &before);
}

/* What a keep group from paragraph `now` on, the last generation's `was`, was placed from there:
 * where the run it began opened, or where the text before it ended. A table's row starts below that
 * where its header rows stand again above it or its table has a space. */
static litryn_optimizer_cursor entered(walker *w, size_t now, size_t was)
{
    if (body_starts(w->b, now))
    {
        return *stood(w, was);
    }
    const litryn_optimizer_run *run = run_was(w, was);
    return run->paragraph == was ? run->at : ended(w, was);
}

/* Where one of the last generation's cursors among the run's paragraphs is now. */
static litryn_optimizer_cursor kept_at(const kept_run *run, const litryn_optimizer_cursor *was)
{
    if (run->stands)
    {
        return litryn_optimizer_cursor_renumbered(was, run->notes);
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
    const litryn_driver_sequence *plans = store_generation(w->b->request)->plans;
    litryn_driver_chunk chunk = {0};
    const size_t i = litryn_driver_sequence_find(plans, LITRYN_PLAN_LINES, line);
    (void)litryn_driver_sequence_chunk(plans, i, &chunk);
    return litryn_optimizer_plan_position(chunk.record, line - chunk.base[LITRYN_PLAN_LINES],
                                          stood(w, i));
}

/* A region as placement reads it while the run that it is of goes on (paragraph_bands.c): a band's
 * in its frame, down to that one's foot; without spans, the flow's own. */
typedef struct region_room
{
    size_t given; /* The flow's region it begins in, SIZE_MAX past them all, */
    size_t frame; /* and the first of its frame, where a run that ends there may balance. */
    bool more;    /* Another one follows; not of the columns a run ended in, all placed again. */
    litryn_layout_unit top, measure, extent;
    litryn_u64 first; /* Its first line's baseline (litryn_optimizer_region_sample). */
    litryn_layout_unit first_length;
} region_room;

/* Region `region` of `count`, its measure and extent aside. The virtual suffix has no end. */
static region_room room_at(const litryn_optimizer_bands *s, size_t count, size_t region)
{
    if (region >= count)
    {
        return (region_room){.given = SIZE_MAX, .frame = SIZE_MAX, .extent = INT64_MAX};
    }
    region_room r = {.given = region, .frame = region, .more = region + 1 < count};
    const litryn_paragraph_band *band = litryn_optimizer_band_at(s, region);
    if (band)
    {
        const litryn_optimizer_frame *f =
            (const litryn_optimizer_frame *)s->frames.data + band->frame;
        r.given = f->first + band->first_column;
        r.frame = f->first;
        r.top = band->top;
    }
    return r;
}

static region_room room_now(const litryn_optimizer_builder *b, size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    region_room r = room_at(b->result->bands, f->region_count, region);
    r.measure = litryn_optimizer_measure_at(b, region);
    if (region < f->region_count)
    {
        const size_t slot = litryn_paragraph_region_slot(f->region_map, region);
        r.extent = f->regions[slot].extent;
        r.first = f->first_kinds ? f->first_kinds[slot] : 0;
        r.first_length = f->first_kinds ? f->first_lengths[slot] : 0;
    }
    return r;
}

/* The last generation's, also of a run that ended, whose band closed at less than its height. */
static region_room room_was(const litryn_plan_generation *was, size_t region)
{
    const litryn_optimizer_bands *s = was->bands;
    const size_t given = was->regions.count;
    const bool spans = s->frames.length != 0;
    const size_t count = spans ? s->bands.length : given;
    region_room r = room_at(s, count, region);
    if (given)
    {
        const litryn_optimizer_region_sample *x =
            litryn_optimizer_region_at(&was->regions, region < count ? r.given : given - 1);
        r.measure = x->measure;
        if (region < count)
        {
            r.measure = spans ? ((const litryn_paragraph_region *)s->regions.data)[region].measure
                              : x->measure;
            r.extent = x->extent - r.top;
            r.first = x->first;
            r.first_length = x->first_length;
        }
    }
    return r;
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
    return litryn_driver_sequence_find_previous_flagged(store_generation(b->request)->plans, was,
                                                        LITRYN_PLAN_OPENS_TABLE);
}

/* Whether the table that paragraph `first` opens has the footer rows of the last generation's from
 * `was` on, which held back `reserve` for them: no edit opened or closed one after it, nor touched
 * them, or what stands above them, which one taken out there leaves. */
static bool footers_stand(const litryn_optimizer_builder *b, size_t first, size_t was,
                          litryn_layout_unit reserve)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (!reserve && !LITRYN_FLOW_HAS(f, row_roles, LITRYN_FLOW_HAS_ROW_ROLES))
    {
        return true;
    }
    const litryn_driver_sequence *plans = store_generation(b->request)->plans;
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
    if (litryn_paragraph_flow_row_role(f, now) != LITRYN_FLOW_ROW_FOOTER ||
        litryn_paragraph_flow_row_role(f, first) == LITRYN_FLOW_ROW_FOOTER)
    {
        return !reserve; /* It has none below others. */
    }
    size_t above = now;
    while (litryn_paragraph_flow_row_role(f, above) == LITRYN_FLOW_ROW_FOOTER)
    {
        --above;
    }
    return reserve && !litryn_edit_index_meets(&b->edits, above, now + 1);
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

/* What the last generation's row that its paragraph `was` closes held back. */
static litryn_layout_unit row_was(walker *w, size_t was)
{
    const reuse_plan *e = plan_was(w, was);
    const litryn_optimizer_row *row = e ? litryn_optimizer_plan_row(e) : NULL;
    return row ? row->reserved : 0;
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
    const litryn_optimizer_foot above = {
        .paragraph = now - 1, .region = b->result->held_region, .reserved = row_was(w, at - 1)};
    litryn_optimizer_table *last =
        b->tables.length ? (litryn_optimizer_table *)b->tables.data + b->tables.length - 1 : NULL;
    if (was < walk_was(b, run->paragraph) || (last && last->first == first))
    {
        if (!last)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last->above = above; /* It is. */
        return LITRYN_OK;
    }
    const litryn_optimizer_table table = {.first = first,
                                          .region =
                                              run->stands ? stood(w, was)->region : run->at.region,
                                          .header = row->header,
                                          .reserve = row->reserve,
                                          .above = above,
                                          .held = true,
                                          .settled = footers_stand(b, first, was, row->reserve)};
    return litryn_vector_append(&b->tables, &table, 1);
}

/* Whether the rows from w->now on, where that is inside a table, read of it what they read: what is
 * held back in every region and by the row above them, whether any region follows its first, and,
 * with `header`, how far down a later part begins. */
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
           row_was(w, w->was - 1) == litryn_optimizer_row_held(b, w->now) &&
           room_was(store_generation(b->request), stood(w, was)->region).more ==
               room_now(b, t->region).more;
}

/* Whether the last generation kept the paragraph w->now on with the one before it: in one run. */
static bool kept_before(walker *w)
{
    return w->now != w->b->notes_from && run_was(w, w->was)->paragraph != w->was &&
           plan_was(w, w->was - 1)->next;
}

/* The paragraphs up to `to` stand as they stood, and the runs they begin. */
static litryn_result stand(walker *w, size_t to, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_driver_sequence *plans = store_generation(b->request)->plans;
    kept_run run = run_begin(w);
    run.count = to - w->now;
    run.stands = true;
    run.notes = b->cursor.due - entered(w, w->now, w->was).due; /* Modular. */
    size_t from[LITRYN_DRIVER_SPACES];
    size_t past[LITRYN_DRIVER_SPACES];
    const size_t bytes = litryn_driver_sequence_bases(plans, w->was, from);
    const size_t end = litryn_driver_sequence_bases(plans, w->was + run.count, past);
    const size_t lines = past[LITRYN_PLAN_LINES] - from[LITRYN_PLAN_LINES];
    const litryn_optimizer_bands *were = store_generation(b->request)->bands;
    const litryn_optimizer_run *runs = were->runs.data;
    const litryn_optimizer_shift by = {.paragraphs = w->now - w->was,
                                       .lines = run.line - from[LITRYN_PLAN_LINES],
                                       .notes = run.notes};
    TRY(litryn_optimizer_runs_as(b, were, (size_t)(run_was(w, w->was) - runs) + 1,
                                 (size_t)(run_was(w, w->was + run.count - 1) - runs) + 1, &by));
    TRY(litryn_objects_walk_hold(&w->objects, b, w->now, to));
    TRY(litryn_vector_append(&w->kept, &run, 1));
    TRY(hold(w, run.count, lines, end - bytes, held));
    if (*held && lines)
    {
        b->result->held_region = line_stood(w, past[LITRYN_PLAN_LINES] - 1).region;
    }
    if (!*held)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_cursor at = ended(w, w->was);
    b->cursor = kept_at(&run, &at);
    return table_entered(w, w->now);
}

litryn_optimizer_cut litryn_optimizer_held_cut(const litryn_optimizer_builder *b, size_t paragraph)
{
    /* What a walk holds is the last generation's; once it is over, the result's own. */
    litryn_driver_reader plans = {0};
    return *litryn_optimizer_plan_cut(
        b->walker ? plan_was(b->walker, walk_was(b, paragraph))
                  : litryn_driver_record_at(b->result->plans, &plans, paragraph));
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
    (void)litryn_driver_sequence_bases(store_generation(b->request)->plans,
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
    const litryn_plan_generation *was = store_generation(b->request);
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
    const litryn_plan_generation *was = store_generation(b->request);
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
    const litryn_driver_sequence *plans = store_generation(b->request)->plans;
    size_t from[LITRYN_DRIVER_SPACES];
    size_t past[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(plans, walk_was(b, run->paragraph), from);
    (void)litryn_driver_sequence_bases(plans, walk_was(b, first), past);
    const size_t lines = past[LITRYN_PLAN_LINES] - from[LITRYN_PLAN_LINES];
    const litryn_optimizer_cursor was =
        run->stands ? entered(w, first, walk_was(b, first)) : run->from;
    *group = (litryn_optimizer_group){
        .paragraph = first,
        .line = run->line + lines,
        .automatic = litryn_hyphenation_first_candidate(&b->hyphens, first),
        .selected = run->selected,
        .cursor = run->stands ? kept_at(run, &was) : run->at,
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

/* Whether a paragraph from `at` in region `now` and one from `from` in the last generation's `was`
 * take every step of placing alike while each ends inside its region: each decision compares a used
 * extent with the region's end (spacing cut there, a full region skipped, a line that does not fit
 * moved on, a note's lines that do not fit carried), and a region's top drops the before-space,
 * except the first region's in a flow that opens a page and that of a band across columns below
 * another, and sets its first line by its own measures, but in a band below another. So the regions
 * are as wide, both starts are region tops, of regions that open alike, or neither, both note areas
 * are empty or neither, which adds the gap, and no note line is owed. */
static bool alike(const litryn_paragraph_flow *f, const litryn_optimizer_cursor *at,
                  const region_room *now, const litryn_optimizer_cursor *from,
                  const region_room *was)
{
    const bool top = at->used == 0;
    return now->measure && now->measure == was->measure &&
           (now->given == SIZE_MAX) == (was->given == SIZE_MAX) && at->used >= 0 &&
           from->used >= 0 && top == (from->used == 0) && (at->area == 0) == (from->area == 0) &&
           at->pending == at->due && from->pending == from->due &&
           (!top || (now->first == was->first && now->first_length == was->first_length &&
                     (now->top == 0) == (was->top == 0) &&
                     (!f->opens_page || (at->region == 0) == (from->region == 0))));
}

/* A run of paragraphs that move: each region's end, which they must stand above, and that of the
 * room above a wrap. */
typedef struct moved_ends
{
    litryn_layout_unit was, now, free_to;
} moved_ends;

/* Whether the last generation's cursor and where it is in the run now both leave more than `below`
 * above the end of their region. */
static bool inside(const kept_run *run, const litryn_optimizer_cursor *was, const moved_ends *ends,
                   litryn_layout_unit below)
{
    const litryn_optimizer_cursor now = kept_at(run, was);
    return was->used < ends->was - was->area - below && now.used < ends->now - now.area - below &&
           now.used <= ends->free_to;
}

/* Whether a paragraph that the last generation placed as plan `e`, from `was`, may move with the
 * run: set free there, without a break, a cut, a hyphen barred or a floor above, in one region. */
static bool may_move(const litryn_optimizer_builder *b, const kept_run *run, size_t pi,
                     const reuse_plan *e, const litryn_optimizer_cursor *was)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor *step = plan_step(e);
    return was->region == run->from.region && e->ready && e->free && e->body->length &&
           !e->body->barred && litryn_optimizer_uncut(&e->cut) && !e->step.region &&
           e->step.used >= 0 && !step->region && step->pending == step->due &&
           !litryn_paragraph_flow_break(f, pi) &&
           e->floor == litryn_paragraph_flow_start_region(f, pi) && e->floor <= run->at.region &&
           e->floor <= run->from.region;
}

/* As many of the paragraphs up to `to` as move with the cursor inside its region: whole keep groups
 * of its run that the last generation set free without a break, a cut or a floor above, from a
 * start alike, none with an object the text goes around, and that end before the region does from
 * both and here before a wrap's block they could meet, a table's body rows with room for its footer
 * rows below them, in a region as high. A row's cells stand by each other, so a row that was the
 * end of a longer one does not, nor one of the header or footer rows without the others, whose
 * extent is told by them all. On the baseline grid a paragraph moves by whole increments only, both
 * starts past the grid's start by the tolerance, where litryn_layout_grid_place repeats with the
 * grid. */
static litryn_result moved(walker *w, size_t to, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_flow *f = b->request->flow;
    kept_run run = run_begin(w);
    run.at = b->cursor;
    run.from = entered(w, w->now, w->was);
    const region_room now = room_now(b, run.at.region);
    const region_room was = room_was(store_generation(b->request), run.from.region);
    size_t lines = 0;
    size_t bytes = 0;
    *held = true;
    if (!alike(f, &run.at, &now, &run.from, &was) || !table_alike(w, false) ||
        (inside_table(b, w->now) &&
         (kept_before(w) || !litryn_optimizer_row_parts(f, w->now, false))))
    {
        return LITRYN_OK;
    }
    const bool suffix = now.given == SIZE_MAX;
    /* A region's first line may stand above its top (litryn_optimizer_grid_top). */
    const moved_ends ends = {.was = was.extent,
                             .now = now.extent,
                             .free_to = litryn_optimizer_free_to(
                                 b, run.at.region, run.at.used ? run.at.used : INT64_MIN)};
    /* The grid is the frame's. */
    const litryn_layout_unit distance = run.at.used + now.top - (run.from.used + was.top);
    const size_t object = f->objects ? f->objects->next(f->objects->user, w->now) : SIZE_MAX;
    const size_t stop = object < to ? object : to;
    for (size_t k = 0, more = 0, taken = 0; w->now + k < stop; ++k)
    {
        const size_t pi = w->now + k;
        const litryn_optimizer_cursor from = *stood(w, w->was + k);
        const reuse_plan *e = plan_was(w, w->was + k);
        const litryn_optimizer_row *row = e ? litryn_optimizer_plan_row(e) : NULL;
        ++b->report.counted.walked;
        /* A table holds back what it did there: both in the last region, or neither. */
        if (!e || !may_move(b, &run, pi, e, &from) || (row && was.extent != now.extent) ||
            (row && row->opens && was.more != now.more) ||
            (!suffix && f->grid_increment && litryn_paragraph_flow_grid(f, pi) &&
             (distance % f->grid_increment ||
              from.used + was.top + distance <= f->grid_start + f->grid_tolerance ||
              from.used + was.top <= f->grid_start + f->grid_tolerance)))
        {
            break;
        }
        /* Its own lines end above its region's end, and so does the row it closes. */
        const litryn_optimizer_cursor own = litryn_optimizer_cursor_after(&from, &e->step);
        const litryn_optimizer_cursor end = plan_end(e, &from);
        if (!inside(&run, &own, &ends, 0) || !inside(&run, &end, &ends, row ? row->reserved : 0))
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

/* Paragraphs placed from the cursor until a keep group starts at or past `stop`, or one before it
 * that opens a run. *held false where the build ends there. */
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
    if ((reached < stop && litryn_optimizer_run_takes(b, reached)) ||
        automatic != litryn_hyphenation_first_candidate(&b->hyphens, reached))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->was = walk_was(b, reached);
    w->now = reached;
    return LITRYN_OK;
}

/* Where paragraph pi, one of those reached, starts now. */
static litryn_optimizer_cursor starts(walker *w, size_t pi)
{
    const kept_run *run = run_of(w, pi);
    litryn_optimizer_cursor at = {0};
    if (run)
    {
        return kept_at(run, stood(w, walk_was(w->b, pi)));
    }
    (void)fresh_plan(w->b->reuse_staging, pi, &at);
    return at;
}

/* The paragraphs of the run, among those whose starts are found again. */
static litryn_result starts_kept(walker *w, const kept_run *run)
{
    const size_t to = run->paragraph + run->count;
    const size_t shift = run->paragraph - walk_was(w->b, run->paragraph); /* Modular. */
    for (size_t from = run->paragraph; from < to;)
    {
        const litryn_optimizer_cursor first = *stood(w, from - shift);
        const litryn_paragraph_move move = w->starts.move;
        const size_t end = w->starts.end + shift < to ? w->starts.end + shift : to;
        const litryn_optimizer_cursor last = *stood(w, end - 1 - shift);
        const litryn_optimizer_cursor past = plan_end(plan_was(w, end - 1 - shift), &last);
        const litryn_optimizer_cursor at = kept_at(run, &first);
        const litryn_optimizer_cursor met = kept_at(run, &past);
        TRY(litryn_paragraph_start_note(&w->begins, from, &at, &met, move));
        from = end;
    }
    return LITRYN_OK;
}

/* The run of the last generation's starts that holds its paragraph `at`, and that run's first
 * paragraph. */
static size_t start_run(const walker *w, size_t at, litryn_driver_chunk *run)
{
    const litryn_driver_sequence *begins = store_generation(w->b->request)->begins;
    const size_t i = litryn_driver_sequence_find(begins, LITRYN_STARTS_PARAGRAPHS, at);
    *run = (litryn_driver_chunk){0};
    (void)litryn_driver_sequence_chunk(begins, i, run);
    return i;
}

/* The part of the starts found last ends where the paragraphs stand again (w->met): the run that
 * one is in goes on as it did, from there or from where the part's own last run reaches it, all of
 * it standing. */
static litryn_result part_end(walker *w)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = store_generation(b->request);
    litryn_paragraph_start_splice *part =
        (litryn_paragraph_start_splice *)w->parts.data + w->parts.length - 1;
    part->end = litryn_driver_sequence_count(was->begins);
    part->past = b->breaks.paragraph_count;
    if (w->met < part->past)
    {
        const kept_run *kept = run_of(w, w->met);
        const size_t at = walk_was(b, w->met);
        litryn_driver_chunk run;
        const size_t i = start_run(w, at, &run);
        const size_t first = run.base[LITRYN_STARTS_PARAGRAPHS];
        const litryn_optimizer_cursor start = kept_at(kept, stood(w, at));
        const litryn_paragraph_move move = w->starts.move;
        const size_t past = first + run.count[LITRYN_STARTS_PARAGRAPHS];
        const litryn_optimizer_cursor end = kept_at(kept, stood(w, past));
        TRY(litryn_paragraph_start_note(&w->begins, w->met, &start, &end, move));
        const litryn_paragraph_start *found = w->begins.runs.data;
        const bool own = first == at && found[w->begins.runs.length - 1].paragraph == w->met;
        w->begins.runs.length -= own; /* It starts where its run did, a run now too. */
        part->end = own ? i : i + 1;
        part->past = own ? w->met : w->met + (past - at);
        part->due = own ? start.due : end.due;
    }
    part->count = w->begins.runs.length - part->from;
    return LITRYN_OK;
}

/* From paragraph `pi` on, whose last one stood, the starts are found again: from the run on that
 * holds it, or, where it starts elsewhere than it did, as what opens a run of bands may, from the
 * one that hands on its start. What stands between two parts that would meet in a run or stand
 * side by side is of one with them. */
static litryn_result part_begin(walker *w, size_t pi)
{
    const size_t at = walk_was(w->b, pi);
    const kept_run *kept = at ? run_of(w, pi - 1) : NULL;
    litryn_optimizer_cursor before = {0};
    size_t from = at;
    if (kept)
    {
        const litryn_optimizer_cursor last = kept_at(kept, stood(w, at - 1));
        before = plan_end(plan_was(w, at - 1), &last);
        const litryn_optimizer_cursor now = starts(w, pi);
        /* A keep that opened a run can go away while its cursor stays
         * put. Include the run before it so the two can join again. */
        const litryn_optimizer_cursor stands = kept_at(kept, stood(w, at));
        from -= !litryn_optimizer_same_cursor(&now, &stands) || w->starts.move.reason;
    }
    litryn_driver_chunk run;
    if (w->parts.length)
    {
        const size_t met = start_run(w, walk_was(w->b, w->met), &run);
        if (kept && start_run(w, from, &run) <= met + 1)
        {
            kept_run between = *kept;
            between.paragraph = w->met;
            between.count = pi - w->met;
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
    if (!kept || first == at)
    {
        return LITRYN_OK;
    }
    /* The run of the paragraphs before goes on where it starts inside one. */
    const litryn_optimizer_cursor top = kept_at(kept, stood(w, first));
    return litryn_paragraph_start_note(&w->begins, pi - (at - first), &top, &before,
                                       w->starts.move);
}

/* Paragraph pi, placed: where it starts, and which of the last generation's have other plans than
 * they had, an edit's all of them. *held false where it has no plan to keep. */
static litryn_result gather_placed(walker *w, size_t pi, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    litryn_optimizer_cursor at;
    reuse_plan *e = fresh_plan(b->reuse_staging, pi, &at);
    *held = e && e->ready;
    if (!*held)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_cursor end = plan_end(e, &at);
    TRY(litryn_paragraph_start_note(&w->begins, pi, &at, &end, litryn_optimizer_move(b, pi)));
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

/* The first paragraph to place where paragraph `start` is placed: its keep group's, also those that
 * its span class alone keeps apart from it now or did, and none before it was set again around an
 * object whose own text is placed. */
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

/* The columns that the last generation's run of its paragraph `at` ended in, balanced from their
 * paragraphs [*first, *past), where `at` is none after those; false for none. */
static bool closing(const walker *w, size_t at, size_t *first, size_t *past)
{
    const litryn_optimizer_run *run = run_was(w, at);
    *first = run->balanced_paragraph;
    *past = run->balanced ? *first + run->balanced->paragraphs : 0;
    return at < *past;
}

/* The last generation's paragraphs from `from` on are placed at `stop`. So are those before it that
 * columns are balanced from with it, or were where a run ended that goes on now; those after it
 * are placed as the walk reaches them. */
static litryn_result stop_add(walker *w, litryn_walk_stop stop, size_t from)
{
    const litryn_optimizer_builder *b = w->b;
    size_t first;
    size_t end;
    const bool on = from && run_was(w, from)->paragraph == from && stop.first &&
                    litryn_optimizer_same_band(b, stop.first - 1);
    if (closing(w, on ? from - 1 : from, &first, &end) && first < from)
    {
        first = litryn_edit_index_place(&b->edits, first);
        stop.first = first < stop.first ? first : stop.first;
    }
    return litryn_vector_append(&w->stops, &stop, 1);
}

/* The first region of the last generation's that a keep group which read the flow's region `given`
 * could have ended in: it may have read a few past that one, of a run without its later bands, each
 * of the same frame or the next. */
static size_t region_reading(const litryn_plan_generation *was, size_t given)
{
    const litryn_optimizer_bands *s = was->bands;
    const litryn_optimizer_frame *frames = s->frames.data;
    const litryn_paragraph_band *bands = s->bands.data;
    const size_t on = was->reads_on;
    if (!s->frames.length)
    {
        given = given > on ? given - on : 0;
        return given < was->regions.count ? given : was->regions.count;
    }
    size_t frame = given < was->regions.count ? 0 : s->frames.length;
    while (frame + 1 < s->frames.length && frames[frame + 1].first <= given)
    {
        ++frame;
    }
    frame = frame > on ? frame - on : 0;
    size_t low = 0;
    size_t high = s->bands.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (bands[middle].frame < frame)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The notes marked before the last generation's paragraph `at`. */
static size_t notes_before(const walker *w, size_t at)
{
    size_t base[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(last_generation(w->b->request)->plans, at, base);
    return base[LITRYN_PLAN_NOTES];
}

/* The text's paragraphs outside the edits whose notes have other lines than they had. */
static litryn_result stops_notes(walker *w)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f || b->notes == was->notes)
    {
        return LITRYN_OK;
    }
    const size_t text = b->reuse_was - (was->notes ? was->notes->groups.length : 0);
    for (size_t k = 0; k <= b->edits.count; ++k)
    {
        const litryn_edit_gap gap = litryn_edit_index_gap(&b->edits, k, b->reuse_was);
        const size_t end = gap.from + gap.count < text ? gap.from + gap.count : text;
        if (gap.from >= end)
        {
            continue;
        }
        const size_t past = gap.to + (end - gap.from);
        const size_t note = litryn_optimizer_note_lower_bound(
            f, litryn_linebreak_paragraph_at(&b->breaks, gap.to).logical_start);
        const size_t notes =
            (past < b->notes_from
                 ? litryn_optimizer_note_lower_bound(
                       f, litryn_linebreak_paragraph_at(&b->breaks, past).logical_start)
                 : f->note_count) -
            note;
        const size_t before = notes_before(w, gap.from);
        if (notes_before(w, end) - before != notes)
        {
            TRY(stop_add(w, (litryn_walk_stop){gap.to, past}, gap.from));
            continue;
        }
        b->report.counted.walked += notes;
        for (size_t i = 0; i < notes; ++i)
        {
            if (!litryn_note_alike(b->notes, note + i, was->notes, before + i))
            {
                const size_t from =
                    litryn_driver_sequence_find(was->plans, LITRYN_PLAN_NOTES, before + i);
                const size_t first = gap.to + (from - gap.from);
                TRY(stop_add(w, (litryn_walk_stop){first, first + 1}, from));
            }
        }
    }
    return LITRYN_OK;
}

/* What must be placed: the edits' paragraphs, those whose notes are other, the first that may read
 * a region that is other now, and the text of the objects that go elsewhere or may. */
static litryn_result stops_find(walker *w)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_plan_generation *was = last_generation(b->request);
    for (size_t i = 0; i < b->edits.count; ++i)
    {
        const litryn_edit_range *edit = &b->edits.range[i];
        const size_t first = edit->start + b->edits.moved[i];
        TRY(stop_add(w, (litryn_walk_stop){first, first + edit->length}, edit->start));
    }
    TRY(stops_notes(w));
    const size_t other = b->reuse_rooms.first;
    w->rooms = SIZE_MAX;
    if (b->request->flow && other != SIZE_MAX)
    {
        const size_t reaches = litryn_paragraph_start_reaching(
            was->begins, region_reading(was, other), &b->report.counted.walked);
        const size_t first = litryn_edit_index_place(&b->edits, reaches);
        TRY(stop_add(w, (litryn_walk_stop){first, first + 1}, reaches));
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

/* Whether the text goes on from the cursor, where it went on in the last generation too, in the
 * regions that it did. */
static bool rooms_stand(const walker *w)
{
    const litryn_optimizer_builder *b = w->b;
    if (!b->request->flow)
    {
        return true;
    }
    const region_room now = room_now(b, b->cursor.region);
    const region_room was = room_was(last_generation(b->request), b->cursor.region);
    const litryn_optimizer_regions_change *c = &b->reuse_rooms;
    return now.given == was.given && now.top == was.top &&
           (w->now < w->rooms || c->first == SIZE_MAX ||
            (now.given == SIZE_MAX ? now.measure == was.measure : now.frame >= c->end));
}

/* Whether the paragraphs from the one reached up to `to` stand as they stood. One that the last
 * generation kept with the one before it may have stood split only for that one's sake. Before a
 * region that is other than the last generation's, a cursor equal to its own proves nothing of
 * them, but each region is compared as paragraphs move in it. */
static bool stands(walker *w, size_t to)
{
    const litryn_optimizer_builder *b = w->b;
    const litryn_optimizer_cursor from = entered(w, w->now, w->was);
    return litryn_optimizer_same_place(&b->cursor, &from) &&
           litryn_note_owed_alike(b->notes, &b->cursor, last_generation(b->request)->notes,
                                  &from) &&
           table_alike(w, true) && !kept_before(w) && rooms_stand(w) &&
           litryn_objects_walk_stand(&w->objects, b, w->now, to);
}

/* The paragraphs of the run placed last that are held from `from` on are placed again, whole keep
 * groups, with those placed after them. */
static litryn_result again_from(walker *w, size_t from, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const kept_run *kept = w->kept.data;
    size_t first = SIZE_MAX;
    for (size_t i = w->kept.length; i > 0 && kept[i - 1].paragraph + kept[i - 1].count > from; --i)
    {
        first = kept[i - 1].paragraph > from ? kept[i - 1].paragraph : from;
    }
    if (first == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t reached = w->now;
    litryn_optimizer_group group;
    litryn_optimizer_held_group(b, litryn_optimizer_group_first(b, first), &group);
    TRY(litryn_optimizer_rewind(b, &group));
    w->now = group.paragraph;
    return placed(w, reached, held);
}

/* The run placed last ends before the paragraph reached, which opens the next one, or with the
 * text. The columns it ends in may balance (paragraph_balance.c), which its paragraphs' plans do
 * not say. They do as they did where all that they were balanced from stand as they stood; else
 * from their own paragraphs, all of them placed again, and so are any that they balanced, whose
 * lines stand elsewhere than that set them. */
static litryn_result run_ends(walker *w, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_optimizer_bands *were = last_generation(b->request)->bands;
    const bool text = w->now == b->notes_from;
    size_t first;
    size_t end;
    const bool balances = text ? litryn_optimizer_balances(b, &first, &end)
                               : litryn_optimizer_run_ends_in(b, &first, &end);
    size_t from = w->now;
    const kept_run *kept = w->now ? run_of(w, w->now - 1) : NULL;
    if (kept && kept->stands)
    {
        const size_t at = walk_was(b, w->now - 1) + 1;
        const litryn_optimizer_run *run = run_was(w, at - 1);
        size_t last;
        size_t past;
        if (closing(w, at - 1, &last, &past) && past == at)
        {
            const litryn_paragraph_balance *was = &run->balanced->balance;
            if (balances && first == was->first_region && end - first == was->region_count)
            {
                const litryn_optimizer_shift by = {.paragraphs = w->now - at,
                                                   .lines =
                                                       b->result->line_count - lines_before(w, at),
                                                   .notes = kept->notes};
                return litryn_optimizer_run_ends_as(
                    b, were, (size_t)(run - (const litryn_optimizer_run *)were->runs.data), &by);
            }
            from = was->extent ? w->now - (at - last) : from;
        }
    }
    if (balances)
    {
        const size_t opens = litryn_optimizer_last_run(b->result->bands)->paragraph;
        size_t reaches = w->now;
        while (reaches > opens && starts(w, reaches - 1).region >= first)
        {
            --reaches;
        }
        reaches -= reaches > opens; /* The one before may go on into them. */
        from = reaches < from ? reaches : from;
    }
    TRY(again_from(w, from, held));
    litryn_layout_unit extent;
    return *held && text && balances ? litryn_optimizer_balance(b, first, end, &extent) : LITRYN_OK;
}

/* The paragraphs from the one reached up to `end`, where the text ends or its notes' bodies do.
 * *held false where the store holds not every plan. */
static litryn_result walk_to(walker *w, size_t end, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    const litryn_walk_stop *stops = w->stops.data;
    size_t next = 0;
    while (*held && w->now < end)
    {
        if (!litryn_optimizer_run_takes(b, w->now))
        {
            TRY(run_ends(w, held));
            TRY(*held ? litryn_optimizer_run_next(b, w->now) : LITRYN_OK);
            continue;
        }
        while (next < w->stops.length && stops[next].end <= w->now)
        {
            ++next;
        }
        const litryn_walk_stop stop =
            next < w->stops.length ? stops[next] : (litryn_walk_stop){end, end};
        if (stop.first <= w->now)
        {
            TRY(placed(w, stop.end < end ? stop.end : end, held));
            continue;
        }
        const size_t to = stop.first < end ? stop.first : end;
        if (body_starts(b, w->now))
        {
            b->cursor = litryn_optimizer_body_top(b);
        }
        /* Columns balance as they did only from every paragraph that they were balanced from. */
        size_t first;
        size_t past;
        if (!(closing(w, w->was, &first, &past) && w->was > first) && stands(w, to))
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
    return LITRYN_OK;
}

/* Every paragraph, from the text's start. *held false where the store holds not every plan. */
static litryn_result walk(walker *w, bool *held)
{
    litryn_optimizer_builder *b = w->b;
    b->cursor = (litryn_optimizer_cursor){0};
    *held = true;
    TRY(walk_to(w, b->notes_from, held));
    TRY(*held ? run_ends(w, held) : LITRYN_OK);
    TRY(walk_to(w, b->breaks.paragraph_count, held));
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
static litryn_result walk_clear(litryn_optimizer_builder *b)
{
    litryn_optimizer_reuse_clear(b);
    litryn_optimizer_result_clear(b->result);
    litryn_optimizer_objects_clear(b);
    litryn_optimizer_tables_rewind(b, 0);
    litryn_vector_clear(&b->learnt);
    litryn_optimizer_fast_rewind(b, 0);
    b->result->held_region = 0;
    b->cursor = (litryn_optimizer_cursor){0};
    return litryn_optimizer_bands_reset(b);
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
    b->splice = splice_refusal(b);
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
        s = walk_clear(b); /* Every paragraph is placed from the first. */
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
    }
    b->walker = NULL;
    if (s == LITRYN_OK && held && q->reuse_verify)
    {
        s = build_whole(b, cold, user, &whole);
        s = s == LITRYN_OK &&
                    ((b->request->flow && b->request->flow->note_count &&
                      !litryn_note_measurements_equal(b->notes, whole->last.plans->notes)) ||
                     !litryn_objects_walk_equal(b, whole->last.plans) ||
                     !litryn_optimizer_bands_equal(b->result->bands, whole->last.plans->bands))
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
