#include "paragraph_optimizer_internal.h"
typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Balanced columns (`column-balance`, LANGUAGE §5). The frame holding the text's last line,
 * with nothing overset, sets its lines in the least extent at which the ordinary flow, with each
 * of its columns cut to that extent, keeps every line in the frame, moves no line before it and
 * splits as few footnotes between its columns as any such extent does (note_cuts).
 * The lines are those the paragraph loop selected: a frame's columns share one measure and a line's
 * height does not depend on where it stands, so balancing places them again and never breaks them
 * again. A trial is the loop's placement with the selected lines: transitions, floors, the spacing
 * rules at region boundaries, what a paragraph shorter than its drop cap takes below it and every
 * keep rule, the keep rules raising floors exactly as the loop does; a split paragraph's lines go
 * into their lanes (litryn_optimizer_place_lanes). It starts at the keep group holding the frame's
 * first line, from the cursor the loop entered that group with, or, where that stands in the frame,
 * below notes carried there, from the region before the frame, so that its columns take them as a
 * column of the trial's extent does.
 *
 * The least extent is found by a threshold scan: a failed trial records the least extent at
 * which any test of a balanced column it made would have gone the other way (see
 * litryn_optimizer_fits, litryn_optimizer_skip_full and litryn_optimizer_flow_spacing), and every
 * extent below that one repeats the trial's course exactly, so the next trial starts there. The
 * first trial is at the tallest line or the lines' total over the column count, whichever is more,
 * a split line counting its height over its lanes: no fewer can hold them. The scan ends at the
 * first extent that fits and splits no footnote, else at the frame's own, where the loop's
 * placement holds. No budget is charged. */

typedef struct balance_frame
{
    size_t first, end; /* The frame's regions. */
    size_t first_line; /* Its first line; every later one is in it. */
    size_t group;      /* The keep group holding that line: trials start at its paragraph. */
    size_t from_line;  /* That group's first line; lines before it stay where they are. */
    litryn_optimizer_cursor from; /* Where a trial starts, in the frame's first region with `enters`
                                   * once it goes on from there. */
    bool enters;
    litryn_paragraph_flow_line *original; /* Lines from from_line on, as the loop placed them. */
    size_t *floors, *causes;              /* Per paragraph from `group`. */
    litryn_paragraph_keep_reason *reasons;
} balance_frame;

/* One line placed as the loop places it, of `count` in its paragraph: with footnotes
 * (litryn_paragraph_flow.note_bodies), with its notes' demand below it and their lines following, a
 * carry first in each region; the last with what a short paragraph's drop cap takes below it. */
static litryn_result place_line(builder *b, size_t paragraph, size_t ordinal, size_t count,
                                litryn_paragraph_optimizer_line *selected)
{
    litryn_paragraph_flow_line *line = &selected->flow;
    const bool last = ordinal + 1 == count;
    litryn_layout_unit rest = 0;
    TRY(last ? litryn_optimizer_cap_rest(b->request->flow, paragraph, count, &rest) : LITRYN_OK);
    const litryn_layout_unit height = line->above + line->below + rest; /* Checked by the loop. */
    const litryn_note_text text = {.start = selected->selected.logical_start,
                                   .end = selected->selected.consumed_boundary,
                                   .paragraph = paragraph,
                                   .before = ordinal,
                                   .lines = ordinal + 1,
                                   .last = last};
    litryn_note_claim claim;
    litryn_optimizer_cut_cursor(b, paragraph, ordinal, &b->cursor);
    for (;;)
    {
        litryn_optimizer_skip_full(b, &b->cursor);
        litryn_layout_unit top;
        const litryn_paragraph_vertical v = {.above = line->above,
                                             .below = line->below,
                                             .ascent = line->ascent,
                                             .leading = line->leading};
        TRY(litryn_optimizer_grid_top(b, paragraph, ordinal, b->cursor.region, b->cursor.used, v,
                                      &top));
        bool fits;
        TRY(litryn_optimizer_note_fits(b, &b->cursor, &text, top, height, !b->cursor.used, &claim,
                                       &fits));
        if (fits)
        {
            b->cursor.used = top;
            break;
        }
        litryn_optimizer_next_region(b, &b->cursor);
        b->limit_cut = false;
    }
    if (b->cursor.used > 0 && height > INT64_MAX - b->cursor.used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    line->region = b->cursor.region;
    line->block_start = b->cursor.used;
    b->cursor.used += height;
    b->limit_cut = false;
    litryn_optimizer_note_place(b, &b->cursor, &text, &claim);
    return LITRYN_OK;
}

/* The paragraph loop's placement, with the selected lines, from t->group on (see build in
 * paragraph_optimizer_internal.c). *fits: every line from the frame's first is in the frame and
 * every line before it where the loop put it. */
static litryn_result trial(builder *b, balance_frame *t, bool *fits)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    /* With footnotes the text's paragraphs and lines: the notes' follow them. */
    const size_t count =
        b->notes_from < b->result->paragraphs.length ? b->notes_from : b->result->paragraphs.length;
    const size_t lines =
        count < b->result->paragraphs.length ? ps[count].first_line : b->result->line_count;
    *fits = false;
    for (size_t pi = t->group; pi < count; ++pi)
    {
        t->floors[pi - t->group] = litryn_paragraph_flow_start_region(b->given, pi);
        t->reasons[pi - t->group] = LITRYN_PARAGRAPH_KEEP_NONE;
        t->causes[pi - t->group] = f->keep_count ? pi : 0;
    }
    b->cursor = t->from;
    b->limit_cut = false; /* A group's cursor follows a line, or a cut the loop entered with. */
    b->note_cuts = 0;
    if (t->enters)
    {
        litryn_optimizer_next_region(b, &b->cursor);
    }
    size_t group = t->group;
    litryn_optimizer_cursor group_cursor = b->cursor;
    bool group_cut = false;
    size_t group_note_cuts = 0;
    for (size_t pi = t->group; pi < count;)
    {
        if (pi == group)
        {
            group_cursor = b->cursor;
            group_cut = b->limit_cut;
            group_note_cuts = b->note_cuts;
        }
        const unsigned kind = litryn_paragraph_flow_break(f, pi);
        if (kind && b->cursor.region < f->region_count &&
            !(b->cursor.used == 0 &&
              (kind == 1 ||
               (f->region_starts &&
                (litryn_paragraph_flow_region_start(f, b->cursor.region) & (1u << (kind - 2)))))))
        {
            litryn_optimizer_next_region(b, &b->cursor);
            b->limit_cut = false;
            while (kind > 1 && b->cursor.region < f->region_count &&
                   (!f->region_starts || !(litryn_paragraph_flow_region_start(f, b->cursor.region) &
                                           (1u << (kind - 2)))))
            {
                litryn_optimizer_next_region(b, &b->cursor);
            }
        }
        const size_t floor = t->floors[pi - t->group];
        while (b->cursor.region < floor)
        {
            litryn_optimizer_next_region(b, &b->cursor);
            b->limit_cut = false;
        }
        if (f->spacing_count)
        {
            TRY(litryn_optimizer_flow_before(b, pi));
        }
        b->notes_give = litryn_optimizer_cut_of(b, pi).notes;
        const litryn_paragraph_optimizer_paragraph *p = &ps[pi];
        const unsigned lanes = litryn_paragraph_flow_lanes(f, pi);
        if (lanes)
        {
            TRY(litryn_optimizer_place_lanes(b, lanes, p->first_line,
                                             p->first_line + p->line_count));
        }
        for (size_t i = p->first_line; !lanes && i < p->first_line + p->line_count; ++i)
        {
            TRY(place_line(b, pi, i - p->first_line, p->line_count, &ls[i]));
        }
        if (f->spacing_count)
        {
            TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_spacing(f, pi).after));
        }
        if (pi + 1 == count || !litryn_optimizer_kept_on(b, pi))
        {
            size_t cause = pi;
            /* The loop's widow cuts stand (place_line); a trial's own broken keep moves its
             * group, as the loop did before it cut. */
            litryn_optimizer_cut cut;
            const litryn_paragraph_keep_reason broken =
                f->keep_count ? litryn_optimizer_keep_violation(b, group, pi, &cause, &cut)
                              : LITRYN_PARAGRAPH_KEEP_NONE;
            if (broken != LITRYN_PARAGRAPH_KEEP_NONE)
            {
                const size_t at = ps[group].first_line;
                /* Moving the group would move a line before the frame, or it is overset. */
                if (at >= lines || at < t->first_line || ls[at].flow.region >= f->region_count)
                {
                    return LITRYN_OK;
                }
                size_t raised = ls[at].flow.region + 1;
                const unsigned transition = litryn_paragraph_flow_break(f, group);
                while (transition > 1 && raised < f->region_count &&
                       (!f->region_starts || !(litryn_paragraph_flow_region_start(f, raised) &
                                               (1u << (transition - 2)))))
                {
                    ++raised;
                }
                t->floors[group - t->group] = raised;
                t->reasons[group - t->group] = broken;
                t->causes[group - t->group] = cause;
                b->cursor = group_cursor;
                b->limit_cut = group_cut;
                b->note_cuts = group_note_cuts;
                pi = group;
                continue;
            }
            group = pi + 1;
            /* Settled lines past the frame stay past it. */
            const size_t placed = p->first_line + p->line_count;
            if (placed && ls[placed - 1].flow.region >= t->end)
            {
                return LITRYN_OK;
            }
        }
        ++pi;
    }
    /* A carry goes on in the frame's later columns, and ends in the frame. */
    while (b->cursor.pending < b->cursor.due && b->cursor.region + 1 < t->end)
    {
        litryn_optimizer_next_region(b, &b->cursor);
    }
    if (b->cursor.pending < b->cursor.due)
    {
        return LITRYN_OK;
    }
    for (size_t i = t->from_line; i < lines; ++i)
    {
        const litryn_paragraph_flow_line *was = &t->original[i - t->from_line];
        if (i < t->first_line
                ? ls[i].flow.region != was->region || ls[i].flow.block_start != was->block_start ||
                      ls[i].flow.lane != was->lane
                : ls[i].flow.region < t->first || ls[i].flow.region >= t->end)
        {
            return LITRYN_OK;
        }
    }
    *fits = true;
    return LITRYN_OK;
}

static litryn_result trial_at(builder *b, balance_frame *t, litryn_layout_unit extent, bool *fits)
{
    b->limit_extent = extent;
    b->limit_next = INT64_MAX;
    ++b->report.balance_trials;
    return trial(b, t, fits);
}

static litryn_result scan(builder *b, balance_frame *t, litryn_layout_unit lowest,
                          litryn_layout_unit extent, litryn_layout_unit *out)
{
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines = b->result->line_count;
    b->limited = true;
    b->limit_first = t->first;
    b->limit_end = t->end;
    /* The least extent splitting the fewest footnotes: one splitting none ends the scan. */
    litryn_layout_unit least = extent;
    size_t fewest = SIZE_MAX;
    bool fits;
    for (litryn_layout_unit h = lowest; h < extent && fewest; h = b->limit_next)
    {
        TRY(trial_at(b, t, h, &fits));
        if (fits && b->note_cuts < fewest)
        {
            least = h;
            fewest = b->note_cuts;
        }
    }
    if (fewest && fewest != SIZE_MAX)
    {
        /* Each splits one: the frame's own extent may split fewer, else the least is set again. */
        TRY(trial_at(b, t, extent, &fits));
        if (fits && b->note_cuts < fewest)
        {
            least = extent;
        }
        else
        {
            TRY(trial_at(b, t, least, &fits));
        }
    }
    b->limited = false;
    if (least == extent)
    {
        for (size_t i = t->from_line; i < lines; ++i)
        {
            ls[i].flow = t->original[i - t->from_line];
        }
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    const size_t count =
        b->notes_from < b->result->paragraphs.length ? b->notes_from : b->result->paragraphs.length;
    for (size_t pi = t->group; pi < count; ++pi)
    {
        ps[pi].start_region_floor = t->floors[pi - t->group];
        ps[pi].floor_reason = t->reasons[pi - t->group];
        ps[pi].floor_cause = t->causes[pi - t->group];
    }
    *out = least;
    return LITRYN_OK;
}

/* Balances regions [first, end), the columns of one frame or band holding the last line: *out
 * their extent, or zero when they keep the loop's placement. */
static litryn_result balance_regions(builder *b, size_t first, size_t end, litryn_layout_unit *out);

litryn_result litryn_optimizer_balance(builder *b)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t lines = b->result->line_count;
    if (!f || !f->balance || !lines || !b->entries.length)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    /* The text's last line: with footnotes their lines come after it. */
    const size_t text =
        b->notes_from < b->result->paragraphs.length ? ps[b->notes_from].first_line : lines;
    if (!text)
    {
        return LITRYN_OK;
    }
    const size_t last = ls[text - 1].flow.region;
    if (last >= f->region_count || !(litryn_paragraph_flow_balance(f, last) & 1u))
    {
        return LITRYN_OK; /* Overset, or the last line's frame does not balance. */
    }
    balance_frame t = {.first = last, .end = last + 1};
    while (t.first > 0 && !(litryn_paragraph_flow_balance(f, t.first) & 2u) &&
           (litryn_paragraph_flow_balance(f, t.first - 1) & 1u))
    {
        --t.first;
    }
    while (t.end < f->region_count && litryn_paragraph_flow_balance(f, t.end) == 1u)
    {
        ++t.end;
    }
    litryn_layout_unit extent = 0;
    TRY(balance_regions(b, t.first, t.end, &extent));
    if (extent)
    {
        b->result->balance = (litryn_paragraph_balance){
            .first_region = t.first, .region_count = t.end - t.first, .extent = extent};
        if (text < lines)
        {
            /* The notes' lines placed again, in the balanced columns' feet. */
            b->limited = true;
            b->limit_first = t.first;
            b->limit_end = t.end;
            b->limit_extent = extent;
            const litryn_result placed = litryn_optimizer_notes_finish(b);
            b->limited = false;
            TRY(placed);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_balance_band(builder *b, size_t first, size_t end,
                                            litryn_layout_unit *extent)
{
    *extent = 0;
    return b->result->line_count && b->entries.length ? balance_regions(b, first, end, extent)
                                                      : LITRYN_OK;
}

static litryn_result balance_regions(builder *b, size_t first, size_t end, litryn_layout_unit *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t lines = b->result->line_count;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    balance_frame t = {.first = first, .end = end};
    *out = 0;
    if (t.end - t.first < 2)
    {
        return LITRYN_OK; /* One column is balanced already. */
    }
    const litryn_paragraph_region frame = litryn_paragraph_flow_region(f, t.first);
    for (size_t i = t.first + 1; i < t.end; ++i)
    {
        if (litryn_paragraph_flow_region(f, i).measure != frame.measure ||
            litryn_paragraph_flow_region(f, i).extent != frame.extent)
        {
            return LITRYN_OK;
        }
    }
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    /* With footnotes the text's paragraphs and lines, the notes' after them. */
    const size_t count =
        b->notes_from < b->result->paragraphs.length ? b->notes_from : b->result->paragraphs.length;
    const size_t text = count < b->result->paragraphs.length ? ps[count].first_line : lines;
    t.first_line = text;
    while (t.first_line > 0 && ls[t.first_line - 1].flow.region >= t.first)
    {
        --t.first_line;
    }
    if (count > b->entries.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t holder = count;
    while (holder > 0 && ps[holder - 1].first_line > t.first_line)
    {
        --holder;
    }
    if (!holder)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    t.group = holder - 1;
    while (t.group > 0 && litryn_paragraph_flow_keep(f, t.group - 1).with_next)
    {
        --t.group;
    }
    t.from_line = ps[t.group].first_line;
    /* The band's paragraphs, those composed so far (with spans a band closes mid-flow). */
    for (size_t pi = t.group; pi < f->cell_count && pi < count; ++pi)
    {
        if (litryn_paragraph_flow_cell(f, pi))
        {
            return LITRYN_OK; /* A table's cells stand side by side, which a trial does not. */
        }
    }
    const litryn_optimizer_cursor entry =
        ((const litryn_optimizer_cursor *)b->entries.data)[t.group];
    if (entry.region >= t.first && entry.used)
    {
        return LITRYN_OK; /* Spacing set in the frame before its first line's group. */
    }
    t.from = entry;
    if (f->note_count && entry.region >= t.first)
    {
        litryn_layout_unit none = 0;
        TRY(litryn_optimizer_notes_left(b, t.group, t.first, t.first, &none, &t.from));
        while (t.from.pending < t.from.due && t.from.region + 1 < t.first)
        {
            litryn_optimizer_next_region(b, &t.from);
        }
        t.from = (litryn_optimizer_cursor){
            .region = t.first - 1, .pending = t.from.pending, .due = t.from.due};
        t.enters = true;
    }
    /* No fewer columns' worth than the lines' total, and none shorter than the tallest line. A
     * split paragraph's lines stand side by side: each counts its share of its lanes. */
    litryn_layout_unit total = 0;
    litryn_layout_unit tallest = 0;
    litryn_layout_unit rise = 0;
    for (size_t i = t.first_line; i < text; ++i)
    {
        const litryn_layout_unit height = ls[i].flow.above + ls[i].flow.below;
        const size_t paragraph = ls[i].selected.paragraph;
        const unsigned lanes = litryn_paragraph_flow_lanes(f, paragraph);
        total += lanes ? height / (litryn_layout_unit)lanes : height; /* Each fits: no overflow. */
        tallest = height > tallest ? height : tallest;
        /* A column's first line stands no higher than its body floor puts it (first_floors). */
        const litryn_layout_unit floor = litryn_paragraph_flow_first_floor(f, paragraph);
        if (floor >= 0 && floor < ls[i].flow.above && ls[i].flow.above - floor > rise)
        {
            rise = ls[i].flow.above - floor;
        }
    }
    const litryn_layout_unit columns = (litryn_layout_unit)(t.end - t.first);
    litryn_layout_unit lowest = total / columns + (total % columns != 0);
    lowest = lowest > tallest ? lowest : tallest;
    /* Each column's first line may stand higher than its height, by its floor at most, or by an
     * explicit first baseline anywhere: from the least. */
    lowest = f->first_kinds ? 1 : lowest - rise > 0 ? lowest - rise : 1;
    if (lowest >= frame.extent)
    {
        return LITRYN_OK;
    }
    const litryn_allocator a = b->result->allocator;
    const size_t moved = lines - t.from_line;
    const size_t paragraphs = count - t.group;
    litryn_result status = litryn_allocate(
        a, moved * sizeof(*t.original), _Alignof(litryn_paragraph_flow_line), (void **)&t.original);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, 2 * paragraphs * sizeof(size_t), _Alignof(size_t),
                                 (void **)&t.floors);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, paragraphs * sizeof(*t.reasons),
                                 _Alignof(litryn_paragraph_keep_reason), (void **)&t.reasons);
    }
    if (status == LITRYN_OK)
    {
        t.causes = t.floors + paragraphs;
        for (size_t i = 0; i < moved; ++i)
        {
            t.original[i] = ls[t.from_line + i].flow;
        }
        const litryn_optimizer_cursor cursor = b->cursor;
        status = scan(b, &t, lowest, frame.extent, out);
        b->limited = false;
        b->cursor = cursor;
        if (status != LITRYN_OK)
        {
            litryn_paragraph_optimizer_line *written = b->result->lines.data;
            for (size_t i = 0; i < moved; ++i)
            {
                written[t.from_line + i].flow = t.original[i];
            }
        }
    }
    litryn_deallocate(a, t.reasons, paragraphs * sizeof(*t.reasons),
                      _Alignof(litryn_paragraph_keep_reason));
    litryn_deallocate(a, t.floors, 2 * paragraphs * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, t.original, moved * sizeof(*t.original),
                      _Alignof(litryn_paragraph_flow_line));
    return status;
}
