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
 * splits as few footnotes between its columns as any such extent does (note_cuts); so does a band
 * of columns that a paragraph across them closes (paragraph_bands.c). They are balanced once the
 * run's paragraphs are placed, from their own alone, so that columns that stand as they stood are
 * balanced as they were (litryn_balanced_frame).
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
    litryn_vector original; /* litryn_paragraph_flow_line: from_line on, as the loop placed them. */
    litryn_vector floors;   /* litryn_balanced_floor: per paragraph from `group`, the trial's. */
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
        litryn_optimizer_line_skip(b, paragraph, ordinal, &b->cursor);
        litryn_layout_unit top;
        const litryn_paragraph_vertical v = {.above = line->above,
                                             .below = line->below,
                                             .ascent = line->ascent,
                                             .leading = line->leading};
        TRY(litryn_optimizer_grid_top(b, paragraph, ordinal, b->cursor.region, b->cursor.used, v,
                                      &top));
        bool fits;
        const bool opens =
            b->cursor.used <= litryn_optimizer_line_top(b, paragraph, ordinal, b->cursor.region);
        TRY(litryn_optimizer_note_fits(b, &b->cursor, &text, top, height, opens ? top + height : -1,
                                       &claim, &fits));
        if (fits)
        {
            b->cursor.used = top;
            break;
        }
        litryn_optimizer_line_on(b, paragraph, ordinal, &b->cursor);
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

static litryn_paragraph_optimizer_line *line_at(const builder *b, size_t line)
{
    return (litryn_paragraph_optimizer_line *)b->result->lines.data +
           litryn_optimizer_active_index(b->result, line);
}

static const litryn_paragraph_flow_line *original_line(const balance_frame *t, size_t line)
{
    return (const litryn_paragraph_flow_line *)t->original.data + (line - t->from_line);
}

/* The paragraph loop's placement, with the selected lines, from t->group on (see build in
 * paragraph_optimizer_internal.c). *fits: every line from the frame's first is in the frame and
 * every line before it where the loop put it. */
static litryn_result trial(builder *b, balance_frame *t, bool *fits)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t count = litryn_optimizer_paragraph_count(b->result);
    const size_t lines = b->result->line_count;
    litryn_balanced_floor *floors = t->floors.data;
    *fits = false;
    for (size_t pi = t->group; pi < count; ++pi)
    {
        floors[pi - t->group] =
            (litryn_balanced_floor){.region = litryn_paragraph_flow_start_region(b->given, pi)};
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
        const size_t floor = floors[pi - t->group].region;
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
        const litryn_paragraph_optimizer_paragraph *p =
            litryn_optimizer_active_paragraph(b->result, pi);
        const unsigned lanes = litryn_paragraph_flow_lanes(f, pi);
        if (lanes)
        {
            TRY(litryn_optimizer_place_lanes(b, lanes, p->first_line,
                                             p->first_line + p->line_count));
        }
        for (size_t i = p->first_line; !lanes && i < p->first_line + p->line_count; ++i)
        {
            TRY(place_line(b, pi, i - p->first_line, p->line_count, line_at(b, i)));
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
                const size_t at = litryn_optimizer_active_paragraph(b->result, group)->first_line;
                /* Moving the group would move a line before the frame, or it is overset. */
                if (at >= lines || at < t->first_line ||
                    line_at(b, at)->flow.region >= f->region_count)
                {
                    return LITRYN_OK;
                }
                size_t raised = line_at(b, at)->flow.region + 1;
                const unsigned transition = litryn_paragraph_flow_break(f, group);
                while (transition > 1 && raised < f->region_count &&
                       (!f->region_starts || !(litryn_paragraph_flow_region_start(f, raised) &
                                               (1u << (transition - 2)))))
                {
                    ++raised;
                }
                floors[group - t->group] = (litryn_balanced_floor){
                    .region = raised, .cause = cause - t->group, .reason = broken};
                b->cursor = group_cursor;
                b->limit_cut = group_cut;
                b->note_cuts = group_note_cuts;
                pi = group;
                continue;
            }
            group = pi + 1;
            /* Settled lines past the frame stay past it. */
            const size_t placed = p->first_line + p->line_count;
            if (p->line_count && line_at(b, placed - 1)->flow.region >= t->end)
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
        const litryn_paragraph_flow_line *was = original_line(t, i);
        const litryn_paragraph_flow_line *now = &line_at(b, i)->flow;
        if (i < t->first_line ? now->region != was->region ||
                                    now->block_start != was->block_start || now->lane != was->lane
                              : now->region < t->first || now->region >= t->end)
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

/* The least of the extents from `lowest` up to the columns' own, `extent`, that a trial fits in
 * with the fewest footnotes split, its lines set; or zero, and they stand as the loop placed them.
 */
static litryn_result scan(builder *b, balance_frame *t, litryn_layout_unit lowest,
                          litryn_layout_unit extent, litryn_layout_unit *out)
{
    b->limited = true;
    b->limit_first = t->first;
    b->limit_end = t->end;
    /* One splitting no footnote ends the scan. */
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
    *out = least == extent ? 0 : least;
    for (size_t i = t->from_line; !*out && i < b->result->line_count; ++i)
    {
        line_at(b, i)->flow = *original_line(t, i);
    }
    return LITRYN_OK;
}

/* The frame's first line, which every later one follows, and the keep group that holds it. */
static litryn_result frame_opens(const builder *b, balance_frame *t)
{
    t->first_line = b->result->line_count;
    while (t->first_line > 0 &&
           litryn_optimizer_line_region(b->result, t->first_line - 1) >= t->first)
    {
        --t->first_line;
    }
    size_t holder = litryn_optimizer_paragraph_count(b->result);
    while (holder > b->result->held_paragraphs.held &&
           litryn_optimizer_active_paragraph(b->result, holder - 1)->first_line > t->first_line)
    {
        --holder;
    }
    if (holder == b->result->held_paragraphs.held)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    t->group = litryn_optimizer_group_first(b, holder - 1);
    t->from_line = litryn_optimizer_active_paragraph(b->result, t->group)->first_line;
    return LITRYN_OK;
}

/* The least extent a trial starts at: no fewer columns' worth than the lines' total, and none
 * shorter than the tallest line. A split paragraph's lines stand side by side: each counts its
 * share of its lanes. */
static litryn_layout_unit least_extent(const builder *b, const balance_frame *t)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_layout_unit total = 0;
    litryn_layout_unit tallest = 0;
    litryn_layout_unit rise = 0;
    for (size_t i = t->first_line; i < b->result->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line *l = line_at(b, i);
        const litryn_layout_unit height = l->flow.above + l->flow.below;
        const size_t paragraph = l->selected.paragraph;
        const unsigned lanes = litryn_paragraph_flow_lanes(f, paragraph);
        total += lanes ? height / (litryn_layout_unit)lanes : height; /* Each fits: no overflow. */
        tallest = height > tallest ? height : tallest;
        /* A column's first line stands no higher than its body floor puts it (first_floors). */
        const litryn_layout_unit floor = litryn_paragraph_flow_first_floor(f, paragraph);
        if (floor >= 0 && floor < l->flow.above && l->flow.above - floor > rise)
        {
            rise = l->flow.above - floor;
        }
    }
    const litryn_layout_unit columns = (litryn_layout_unit)(t->end - t->first);
    litryn_layout_unit lowest = total / columns + (total % columns != 0);
    lowest = lowest > tallest ? lowest : tallest;
    /* Each column's first line may stand higher than its height, by its floor at most, or by an
     * explicit first baseline anywhere: from the least. */
    return f->first_kinds ? 1 : lowest - rise > 0 ? lowest - rise : 1;
}

/* Whether trials may set the frame's columns, of one measure and extent, again: *t is where they
 * start. */
static bool may_balance(const builder *b, balance_frame *t)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_region frame = litryn_paragraph_flow_region(f, t->first);
    for (size_t i = t->first + 1; i < t->end; ++i)
    {
        if (litryn_paragraph_flow_region(f, i).measure != frame.measure ||
            litryn_paragraph_flow_region(f, i).extent != frame.extent)
        {
            return false;
        }
    }
    /* The band's paragraphs, those composed so far (with spans a band closes mid-flow). */
    const size_t count = litryn_optimizer_paragraph_count(b->result);
    for (size_t pi = t->group; pi < f->cell_count && pi < count; ++pi)
    {
        if (litryn_paragraph_flow_cell(f, pi))
        {
            return false; /* A table's cells stand side by side, which a trial does not. */
        }
    }
    t->from = *litryn_optimizer_entered(b, t->group);
    t->enters = f->note_count && t->from.region >= t->first;
    if (t->enters)
    {
        t->from = litryn_optimizer_notes_before(b, &t->from);
    }
    return true;
}

/* Balances the columns `t` that the last line placed is in: *out their extent, the paragraphs'
 * floors then in t->floors, or zero when the lines stay where the loop placed them. */
static litryn_result balance_lines(builder *b, balance_frame *t, litryn_layout_unit *out)
{
    *out = 0;
    TRY(frame_opens(b, t));
    if (!may_balance(b, t))
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit extent =
        litryn_paragraph_flow_region(b->request->flow, t->first).extent;
    const litryn_layout_unit lowest = least_extent(b, t);
    if (lowest >= extent)
    {
        return LITRYN_OK;
    }
    const size_t lines = b->result->line_count;
    const size_t paragraphs = litryn_optimizer_paragraph_count(b->result) - t->group;
    TRY(litryn_vector_reserve_exact(&t->original, lines - t->from_line));
    TRY(litryn_vector_reserve_exact(&t->floors, paragraphs));
    for (size_t i = t->from_line; i < lines; ++i)
    {
        TRY(litryn_vector_append(&t->original, &line_at(b, i)->flow, 1));
    }
    t->floors.length = paragraphs;
    const litryn_optimizer_cursor cursor = b->cursor;
    TRY(scan(b, t, lowest, extent, out));
    b->cursor = cursor;
    return LITRYN_OK;
}

static litryn_result frame_init(balance_frame *t, litryn_allocator a, size_t first, size_t end)
{
    *t = (balance_frame){.first = first, .end = end};
    TRY(litryn_vector_init(&t->original, a, sizeof(litryn_paragraph_flow_line),
                           _Alignof(litryn_paragraph_flow_line)));
    return litryn_vector_init(&t->floors, a, sizeof(litryn_balanced_floor),
                              _Alignof(litryn_balanced_floor));
}

static void frame_destroy(balance_frame *t)
{
    litryn_vector_destroy(&t->original);
    litryn_vector_destroy(&t->floors);
}

bool litryn_optimizer_balances(const builder *b, size_t *first, size_t *end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t lines = b->result->line_count;
    if (!f || !f->balance || !lines)
    {
        return false;
    }
    const size_t last = litryn_optimizer_line_region(b->result, lines - 1);
    if (last >= f->region_count || !(litryn_paragraph_flow_balance(f, last) & 1u))
    {
        return false; /* Overset, or the last line's frame does not balance. */
    }
    *first = last;
    while (*first > 0 && !(litryn_paragraph_flow_balance(f, *first) & 2u) &&
           (litryn_paragraph_flow_balance(f, *first - 1) & 1u))
    {
        --*first;
    }
    *end = last + 1;
    while (*end < f->region_count && litryn_paragraph_flow_balance(f, *end) == 1u)
    {
        ++*end;
    }
    return *end - *first > 1;
}

/* The columns as they balanced to `extent`, or zero, in one reference. */
static litryn_result balanced_make(const builder *b, const balance_frame *t,
                                   litryn_layout_unit extent, litryn_balanced_frame **out)
{
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    TRY(litryn_allocate(a, sizeof(**out), _Alignof(litryn_balanced_frame), (void **)out));
    litryn_balanced_frame *x = *out;
    *x = (litryn_balanced_frame){
        .allocator = a,
        .references = 1,
        .balance = {.first_region = t->first, .region_count = t->end - t->first, .extent = extent},
        .paragraphs = litryn_optimizer_paragraph_count(b->result) - t->group};
    litryn_result s = litryn_vector_init(&x->floors, a, sizeof(litryn_balanced_floor),
                                         _Alignof(litryn_balanced_floor));
    s = s == LITRYN_OK ? litryn_vector_init(&x->places, a, sizeof(litryn_paragraph_flow_line),
                                            _Alignof(litryn_paragraph_flow_line))
                       : s;
    if (s == LITRYN_OK && extent)
    {
        s = litryn_vector_append(&x->floors, t->floors.data, t->floors.length);
        for (size_t i = t->first_line; s == LITRYN_OK && i < b->result->line_count; ++i)
        {
            s = litryn_vector_append(&x->places, &line_at(b, i)->flow, 1);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_balanced_frame_drop(x);
        *out = NULL;
    }
    return s;
}

/* The run placed last ends as `x` says, one reference to it. */
static void balanced_as(litryn_paragraph_optimizer_result *r, litryn_balanced_frame *x)
{
    litryn_optimizer_run *run = litryn_optimizer_last_run(r->bands);
    litryn_balanced_frame_drop(run->balanced);
    run->balanced = x;
    run->balanced_paragraph = litryn_optimizer_paragraph_count(r) - x->paragraphs;
    run->balanced_line = r->line_count - x->places.length;
}

litryn_result litryn_optimizer_balance(builder *b, size_t first, size_t end,
                                       litryn_layout_unit *extent)
{
    *extent = 0;
    if (!b->result->line_count || end - first < 2)
    {
        return LITRYN_OK; /* One column is balanced already. */
    }
    balance_frame t;
    TRY(frame_init(&t, b->result->allocator, first, end));
    litryn_balanced_frame *x = NULL;
    litryn_result s = balance_lines(b, &t, extent);
    s = s == LITRYN_OK ? balanced_make(b, &t, *extent, &x) : s;
    frame_destroy(&t);
    if (s == LITRYN_OK)
    {
        balanced_as(b->result, x);
    }
    return s;
}

litryn_balanced_frame *litryn_balanced_frame_held(litryn_balanced_frame *x)
{
    if (x)
    {
        ++x->references;
    }
    return x;
}

void litryn_balanced_frame_drop(litryn_balanced_frame *x)
{
    if (x && !--x->references)
    {
        litryn_vector_destroy(&x->floors);
        litryn_vector_destroy(&x->places);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_balanced_frame));
    }
}

bool litryn_balanced_frame_equal(const litryn_balanced_frame *x, const litryn_balanced_frame *y)
{
    if (!x || !y)
    {
        return x == y;
    }
    bool same = x->balance.first_region == y->balance.first_region &&
                x->balance.region_count == y->balance.region_count &&
                x->balance.extent == y->balance.extent && x->paragraphs == y->paragraphs &&
                x->places.length == y->places.length;
    const litryn_balanced_floor *xf = x->floors.data;
    const litryn_balanced_floor *yf = y->floors.data;
    for (size_t i = 0; same && i < x->floors.length; ++i)
    {
        same = xf[i].region == yf[i].region && xf[i].reason == yf[i].reason &&
               xf[i].cause == yf[i].cause;
    }
    const litryn_paragraph_flow_line *xs = x->places.data;
    const litryn_paragraph_flow_line *ys = y->places.data;
    for (size_t i = 0; same && i < x->places.length; ++i)
    {
        same = xs[i].region == ys[i].region && xs[i].block_start == ys[i].block_start &&
               xs[i].lane == ys[i].lane && xs[i].above == ys[i].above && xs[i].below == ys[i].below;
    }
    return same;
}
