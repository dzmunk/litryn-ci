#include "paragraph_optimizer_internal.h"
#include <string.h>
typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_bands bands;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Spans (`span`, LANGUAGE §4; litryn_paragraph_flow.span_columns). Regions are bands made as
 * composition proceeds. A run of paragraphs of one span class is set in the band it opens and in
 * those of every later frame at its full height: a pure function of (frame, top, class), so that
 * its regions follow from where it opens. The list holds the bands of the runs closed so far, then
 * those of the one being placed to the last frame's. A paragraph of another class closes that run:
 * its last band ends at the height its lines and their footnotes take there (one of columns is
 * balanced, a span band ends below its lines and hands their notes on), and the paragraph's own run
 * opens below it or at the next frame's top. Keep groups end at a class change, so no rewind
 * reaches back across a close. */

bands *litryn_optimizer_bands_held(bands *s)
{
    ++s->references;
    return s;
}

/* Every run, with how its columns balance. */
static void runs_clear(bands *s)
{
    const litryn_optimizer_run *runs = s->runs.data;
    for (size_t i = 0; i < s->runs.length; ++i)
    {
        litryn_balanced_frame_drop(runs[i].balanced);
    }
    s->runs.length = s->owed.length = 0;
}

void litryn_optimizer_bands_drop(bands *s)
{
    if (s && !--s->references)
    {
        runs_clear(s);
        litryn_vector_destroy(&s->runs);
        litryn_vector_destroy(&s->frames);
        litryn_vector_destroy(&s->regions);
        litryn_vector_destroy(&s->bands);
        litryn_vector_destroy(&s->owed);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_optimizer_bands));
    }
}

static bool same_band(const litryn_paragraph_band *x, const litryn_paragraph_band *y)
{
    return x->frame == y->frame && x->first_column == y->first_column && x->columns == y->columns &&
           x->top == y->top;
}

/* Whether two runs say the same of the regions that their plans do not. */
static bool same_leaves(const bands *x, const litryn_optimizer_run *a, const bands *y,
                        const litryn_optimizer_run *b)
{
    return a->leaves == b->leaves && a->owed_count == b->owed_count &&
           (!a->owed_count ||
            !memcmp((const size_t *)x->owed.data + a->owed_at,
                    (const size_t *)y->owed.data + b->owed_at, a->owed_count * sizeof(size_t)));
}

bool litryn_optimizer_bands_equal(const bands *x, const bands *y)
{
    bool same = x->runs.length == y->runs.length && x->bands.length == y->bands.length;
    const litryn_optimizer_run *a = x->runs.data;
    const litryn_optimizer_run *b = y->runs.data;
    for (size_t i = 0; same && i < x->runs.length; ++i)
    {
        same = a[i].paragraph == b[i].paragraph && a[i].line == b[i].line &&
               litryn_optimizer_same_cursor(&a[i].at, &b[i].at) && a[i].columns == b[i].columns &&
               a[i].right == b[i].right && a[i].measure == b[i].measure &&
               a[i].closed == b[i].closed && a[i].end == b[i].end && a[i].pending == b[i].pending &&
               a[i].due == b[i].due && a[i].balanced_paragraph == b[i].balanced_paragraph &&
               a[i].balanced_line == b[i].balanced_line &&
               litryn_balanced_frame_equal(a[i].balanced, b[i].balanced) &&
               same_leaves(x, &a[i], y, &b[i]);
    }
    const litryn_paragraph_region *p = x->regions.data;
    const litryn_paragraph_region *q = y->regions.data;
    for (size_t i = 0; same && i < x->bands.length; ++i)
    {
        same = same_band(litryn_optimizer_band_at(x, i), litryn_optimizer_band_at(y, i)) &&
               p[i].measure == q[i].measure && p[i].extent == q[i].extent;
    }
    return same;
}

/* Paragraph pi's span class: the run it would open. */
static litryn_optimizer_run run_for(const litryn_paragraph_flow *f, size_t pi)
{
    litryn_optimizer_run r = {.paragraph = pi, .leaves = SIZE_MAX};
    const unsigned columns = litryn_paragraph_flow_span(f, pi);
    if (columns > 1)
    {
        r.columns = columns;
        r.right = litryn_paragraph_flow_span_right(f, pi);
        r.measure = litryn_paragraph_flow_span_measure(f, pi);
    }
    return r;
}

/* Whether the paragraphs of both stand in one band. */
static bool same_class(const litryn_optimizer_run *x, const litryn_optimizer_run *y)
{
    return x->columns == y->columns && x->right == y->right;
}

bool litryn_optimizer_same_band(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (!b->band_flow || pi + 1 >= f->span_count)
    {
        return true;
    }
    const litryn_optimizer_run x = run_for(f, pi);
    const litryn_optimizer_run y = run_for(f, pi + 1);
    return same_class(&x, &y);
}

/* The flow's regions are those made so far. */
static void refresh(builder *b)
{
    litryn_paragraph_flow *f = b->band_flow;
    f->region_map = (litryn_paragraph_region_map){0};
    f->regions = b->result->bands->regions.data;
    f->region_count = b->result->bands->regions.length;
    f->region_starts = b->band_starts.data;
    f->balance = f->balance ? b->band_balance.data : NULL;
    f->first_kinds = b->band_kinds.data;
    f->first_lengths = b->band_lengths.data;
}

/* The run opens after those made, its regions, up to `end`, the bands of its class from the foot of
 * the region before them on. */
static litryn_result run_open(builder *b, const litryn_optimizer_run *run, size_t end)
{
    bands *s = b->result->bands;
    TRY(litryn_vector_append(&s->runs, run, 1));
    const size_t made = run->at.region;
    const litryn_paragraph_band *last = made ? litryn_optimizer_band_at(s, made - 1) : NULL;
    const size_t frame = last ? last->frame : 0;
    const litryn_layout_unit top =
        last ? last->top + ((const litryn_paragraph_region *)s->regions.data)[made - 1].extent : 0;
    s->regions.length = s->bands.length = made;
    b->band_starts.length = b->band_balance.length = made;
    if (b->given_kinds)
    {
        b->band_kinds.length = b->band_lengths.length = made;
    }
    const litryn_optimizer_frame *fs = s->frames.data;
    const unsigned span = run->columns;
    if (s->frames.length && span + (run->right ? 1u : 0u) > fs[0].columns)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t at = frame; at < s->frames.length && s->bands.length < end; ++at)
    {
        const litryn_optimizer_frame *fr = &fs[at];
        const litryn_layout_unit from = at == frame ? top : 0;
        if (from >= fr->extent)
        {
            continue;
        }
        const size_t count = span ? 1 : fr->columns;
        for (size_t c = 0; c < count; ++c)
        {
            const litryn_paragraph_band band = {.frame = at,
                                                .first_column = run->right ? fr->columns - span : c,
                                                .columns = span ? span : 1,
                                                .top = from};
            const size_t slot =
                litryn_paragraph_region_slot(b->given_map, fr->first + band.first_column);
            const litryn_paragraph_region region = {
                .measure = span ? run->measure : b->given_regions[slot].measure,
                .extent = fr->extent - from};
            /* A span consumes several columns. Its band belongs to its first
             * physical column, including when aligned to the right. */
            if (b->given_kinds)
            {
                TRY(litryn_vector_append(&b->band_kinds, b->given_kinds + slot, 1));
                TRY(litryn_vector_append(&b->band_lengths, b->given_lengths + slot, 1));
            }
            const unsigned char start = (unsigned char)(c == 0 && from == 0 ? 1u | fr->page : 0u);
            const unsigned char balance =
                (unsigned char)(!span && fr->balanced ? (c == 0 ? 3u : 1u) : 0u);
            TRY(litryn_vector_append(&s->regions, &region, 1));
            TRY(litryn_vector_append(&s->bands, &band, 1));
            TRY(litryn_vector_append(&b->band_starts, &start, 1));
            TRY(litryn_vector_append(&b->band_balance, &balance, 1));
        }
    }
    refresh(b);
    return LITRYN_OK;
}

/* The flow's frames: each begins at a group start, its columns one height, and has as many. */
static litryn_result frames_find(const litryn_paragraph_flow *f, litryn_vector *frames)
{
    for (size_t i = 0; i < f->region_count; ++i)
    {
        if (litryn_paragraph_flow_region_start(f, i) & 1u)
        {
            const litryn_optimizer_frame fr = {
                .first = i,
                .extent = litryn_paragraph_flow_region(f, i).extent,
                .page = (unsigned char)(litryn_paragraph_flow_region_start(f, i) & 14u),
                .balanced = f->balance && (litryn_paragraph_flow_balance(f, i) & 1u)};
            TRY(litryn_vector_append(frames, &fr, 1));
        }
        else if (!frames->length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_optimizer_frame *fr = (litryn_optimizer_frame *)frames->data + frames->length - 1;
        if (litryn_paragraph_flow_region(f, i).extent != fr->extent)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++fr->columns;
    }
    const litryn_optimizer_frame *all = frames->data;
    for (size_t i = 0; i < frames->length; ++i)
    {
        if (all[i].columns < 2 || all[i].columns != all[0].columns)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* The bands of a flow with spans follow from its frames, which are other regions of its own. */
static litryn_result spans_begin(builder *b, litryn_paragraph_flow *f)
{
    /* Floors given by the caller name the given regions, which bands replace. */
    if ((!f->setup_at && (!f->span_columns || !f->span_right || !f->span_measures)) ||
        !f->region_starts || b->given->start_region_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = b->result->allocator;
    TRY(litryn_vector_init(&b->band_starts, a, 1, 1));
    TRY(litryn_vector_init(&b->band_balance, a, 1, 1));
    TRY(frames_find(f, &b->result->bands->frames));
    /* A flow's setup records are checked where they are made (litryn_paragraph_setup_check). */
    for (size_t i = 0; !f->setup_at && i < f->span_count; ++i)
    {
        if ((f->span_columns[i] > 1 && f->span_measures[i] <= 0) ||
            (f->span_columns[i] > 1 && i < f->split_count && f->split_lanes[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (f->first_kinds)
    {
        TRY(litryn_vector_init(&b->band_kinds, a, 1, 1));
        TRY(litryn_vector_init(&b->band_lengths, a, sizeof(litryn_layout_unit),
                               _Alignof(litryn_layout_unit)));
        b->given_kinds = f->first_kinds;
        b->given_lengths = f->first_lengths;
    }
    b->given_regions = f->regions;
    b->given_map = f->region_map;
    b->band_flow = f;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_bands_reset(builder *b)
{
    bands *s = b->result->bands;
    runs_clear(s);
    const litryn_optimizer_run whole = {.leaves = SIZE_MAX};
    return b->band_flow ? run_open(b, &whole, SIZE_MAX) : litryn_vector_append(&s->runs, &whole, 1);
}

litryn_result litryn_optimizer_bands_begin(builder *b)
{
    litryn_paragraph_flow *f = (litryn_paragraph_flow *)b->request->flow;
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    TRY(litryn_allocate(a, sizeof(bands), _Alignof(litryn_optimizer_bands),
                        (void **)&b->result->bands));
    bands *s = b->result->bands;
    *s = (bands){.allocator = a, .references = 1};
    TRY(litryn_vector_init(&s->runs, a, sizeof(litryn_optimizer_run),
                           _Alignof(litryn_optimizer_run)));
    TRY(litryn_vector_init(&s->frames, a, sizeof(litryn_optimizer_frame),
                           _Alignof(litryn_optimizer_frame)));
    TRY(litryn_vector_init(&s->regions, a, sizeof(litryn_paragraph_region),
                           _Alignof(litryn_paragraph_region)));
    TRY(litryn_vector_init(&s->bands, a, sizeof(litryn_paragraph_band),
                           _Alignof(litryn_paragraph_band)));
    TRY(litryn_vector_init(&s->owed, a, sizeof(size_t), _Alignof(size_t)));
    TRY(f && f->span_count ? spans_begin(b, f) : LITRYN_OK);
    return litryn_optimizer_bands_reset(b);
}

litryn_layout_unit litryn_optimizer_region_origin(const builder *b, size_t region)
{
    const litryn_paragraph_band *band = litryn_optimizer_band_at(b->result->bands, region);
    return band ? band->top : 0;
}

bool litryn_optimizer_inner_top(const builder *b, size_t region)
{
    const litryn_paragraph_band *band = litryn_optimizer_band_at(b->result->bands, region);
    return band && band->columns > 1 && band->top > 0;
}

/* The band of regions [*start, *end) that holds region `region`. */
static void band_of(const bands *s, size_t region, size_t *start, size_t *end)
{
    const litryn_paragraph_band *all = s->bands.data;
    const litryn_paragraph_band now = all[region];
    *start = region;
    while (*start > 0 && all[*start - 1].frame == now.frame && all[*start - 1].top == now.top)
    {
        --*start;
    }
    *end = region + 1;
    while (*end < s->bands.length && all[*end].frame == now.frame && all[*end].top == now.top)
    {
        ++*end;
    }
}

/* What the footnotes take of the region last asked for. */
typedef struct column_notes
{
    size_t region;
    litryn_layout_unit height;
} column_notes;

/* *height is no less than what region `region` holds of the run placed last: its text, `foot` high
 * there, and its footnotes. */
static litryn_result column_height(const builder *b, size_t region, litryn_layout_unit foot,
                                   column_notes *at, litryn_layout_unit *height)
{
    if (at->region != region)
    {
        at->region = region;
        TRY(litryn_optimizer_area_height(b, region, &at->height));
    }
    if (foot > INT64_MAX - at->height)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *height = foot + at->height > *height ? foot + at->height : *height;
    return LITRYN_OK;
}

/* The unbalanced height of a band of regions [first, end), which the run placed last ends in: that
 * of its highest column (column_height), whose text ends with its lowest line, short paragraph's
 * drop cap or table's row; or down to the cursor, past the space below the last of them, which the
 * footnotes of its column stand in. */
static litryn_result band_height(builder *b, size_t first, size_t end, litryn_layout_unit *out)
{
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t opens = litryn_optimizer_last_run(b->result->bands)->paragraph;
    const litryn_optimizer_cursor *at = &b->cursor;
    column_notes notes = {.region = SIZE_MAX};
    litryn_layout_unit height = at->region >= first && at->region < end ? at->used : 0;
    /* A column may hold notes alone. */
    for (size_t r = first; r < end && r <= at->region; ++r)
    {
        TRY(column_height(b, r, 0, &notes, &height));
    }
    bool held = true; /* The lines read so far, from the last on, in the band or after it. */
    for (size_t pi = litryn_optimizer_paragraph_count(b->result); held && pi-- > opens;)
    {
        const litryn_paragraph_optimizer_paragraph *p =
            litryn_optimizer_active_paragraph(b->result, pi);
        litryn_layout_unit rest; /* Below its last line. */
        TRY(litryn_optimizer_cap_rest(b->request->flow, pi, p->line_count, &rest));
        for (size_t i = p->line_count; held && i > 0; --i, rest = 0)
        {
            const litryn_paragraph_flow_line *l =
                &ls[litryn_optimizer_active_index(b->result, p->first_line + i - 1)].flow;
            held = l->region >= first;
            TRY(held && l->region < end
                    ? column_height(b, l->region, l->block_start + l->above + l->below + rest,
                                    &notes, &height)
                    : LITRYN_OK);
        }
        /* None before the last one that starts above the band goes on into it. A walk need not have
         * placed those, whose lines are not here (paragraph_walk.c, run_ends). */
        held = held && litryn_optimizer_entered(b, pi)->region >= first;
    }
    const litryn_optimizer_foot *feet = b->result->feet.data;
    litryn_paragraph_line_reader reader = {.result = b->result};
    for (size_t i = b->result->feet.length; i > 0 && feet[i - 1].region >= first; --i)
    {
        const litryn_paragraph_row_foot foot =
            litryn_paragraph_row_read(&reader, b->request->flow, feet[i - 1].paragraph);
        TRY(foot.region < end
                ? column_height(b, foot.region, foot.used + foot.repeated, &notes, &height)
                : LITRYN_OK);
    }
    *out = height;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_run_leaves(builder *b, size_t from,
                                          const litryn_optimizer_cursor *at)
{
    bands *s = b->result->bands;
    litryn_optimizer_run *run = litryn_optimizer_last_run(s);
    run->leaves = from;
    run->owed_at = s->owed.length;
    run->owed_count = 0;
    /* The region the cursor is in too, where that is one of them. */
    const bool owes = b->request->flow->note_count && at->region + 1 > from;
    const size_t count = owes ? at->region + 1 - from : 0;
    TRY(litryn_vector_reserve(&s->owed, s->owed.length + count));
    size_t *owed = (size_t *)s->owed.data + run->owed_at;
    TRY(count ? litryn_optimizer_exits(b, at, from, at->region, owed) : LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        owed[i] = at->due - (i + 1 < count ? owed[i] : at->pending);
        run->owed_count = owed[i] ? i + 1 : run->owed_count;
    }
    s->owed.length += run->owed_count;
    return LITRYN_OK;
}

/* The run placed last ends, the cursor in its band of regions [start, end), its last paragraph in
 * region `leaves`. An empty band is made again by the next run. *left: where it leaves its notes,
 * in the region before the next run's first. */
static litryn_result run_close(builder *b, size_t start, size_t end, size_t leaves,
                               litryn_optimizer_cursor *left)
{
    bands *s = b->result->bands;
    litryn_optimizer_run *run = litryn_optimizer_last_run(s);
    const bool filled = b->cursor.region != start || b->cursor.used;
    litryn_layout_unit height = 0;
    bool balances = false;
    const litryn_paragraph_band *band = filled ? litryn_optimizer_band_at(s, start) : NULL;
    if (band && band->columns > 1)
    {
        height = b->cursor.used;
    }
    else if (filled)
    {
        /* A band of columns closes balanced (litryn_optimizer_balance), holding every note. */
        TRY(litryn_optimizer_balance(b, start, end, &height));
        balances = height != 0;
        TRY(balances ? LITRYN_OK : band_height(b, start, end, &height));
    }
    /* The notes carried to where a band is made again are owed again. */
    *left = filled ? b->cursor : litryn_optimizer_notes_before(b, &b->cursor);
    const size_t next = height ? end : start; /* The next run's first region. */
    litryn_paragraph_region *regions = s->regions.data;
    for (size_t i = start; i < next; ++i)
    {
        /* Where a line or a row runs over its column's foot, the band ends at that. */
        regions[i].extent = height < regions[i].extent ? height : regions[i].extent;
    }
    /* A carry goes on in the columns after the text's last, as high as the band closed, then in the
     * new band (litryn_paragraph_flow.notes). */
    while (left->region + 1 < next)
    {
        litryn_optimizer_next_region(b, left);
    }
    run->closed = true;
    run->end = next;
    run->pending = left->pending;
    run->due = left->due;
    return balances ? LITRYN_OK : litryn_optimizer_run_leaves(b, leaves, left);
}

litryn_optimizer_cursor litryn_optimizer_run_enters(const bands *s, const litryn_optimizer_run *run)
{
    litryn_optimizer_cursor at = {.region = run->at.region - 1}; /* Modular. */
    if (run != s->runs.data)
    {
        at.pending = run[-1].pending;
        at.due = run[-1].due;
    }
    return at;
}

bool litryn_optimizer_run_takes(builder *b, size_t pi)
{
    if (!b->band_flow || (pi >= b->notes_from && b->cursor.pending == b->cursor.due))
    {
        return true; /* A footnote's body is set in its areas, in no band. */
    }
    litryn_optimizer_cursor at = b->cursor;
    litryn_optimizer_skip_full(b, &at);
    const litryn_optimizer_run to = run_for(b->band_flow, pi);
    return at.region >= b->band_flow->region_count || /* The virtual suffix has no bands. */
           same_class(litryn_optimizer_last_run(b->result->bands), &to);
}

litryn_result litryn_optimizer_run_next(builder *b, size_t pi)
{
    const bands *s = b->result->bands;
    litryn_optimizer_cursor left = {0}; /* A run that a walk took says itself what it left. */
    if (!litryn_optimizer_last_run(s)->closed)
    {
        const size_t leaves = b->cursor.region;
        /* The cursor goes on past a full region only as the run changes: the row or paragraph that
         * opens in it goes on from the region it left (litryn_optimizer_table_open). */
        litryn_optimizer_skip_full(b, &b->cursor);
        size_t start;
        size_t end;
        band_of(s, b->cursor.region, &start, &end);
        TRY(run_close(b, start, end, leaves, &left));
    }
    litryn_optimizer_run to = run_for(b->band_flow, pi);
    to.line = b->result->line_count;
    to.at.region = litryn_optimizer_last_run(s)->end;
    TRY(run_open(b, &to, SIZE_MAX));
    b->cursor = litryn_optimizer_run_enters(s, litryn_optimizer_last_run(s));
    b->cursor.exit = left.exit;
    litryn_optimizer_next_region(b, &b->cursor);
    litryn_optimizer_last_run(s)->at = litryn_optimizer_cursor_renumbered(&b->cursor, 0);
    return LITRYN_OK;
}

bool litryn_optimizer_run_ends_in(builder *b, size_t *first, size_t *end)
{
    litryn_optimizer_cursor at = b->cursor;
    litryn_optimizer_skip_full(b, &at);
    const litryn_paragraph_band *now = litryn_optimizer_band_at(b->result->bands, at.region);
    if (!now || now->columns > 1)
    {
        return false;
    }
    band_of(b->result->bands, at.region, first, end);
    return at.region != *first || at.used;
}

litryn_result litryn_optimizer_run_ends_as(builder *b, const bands *was, size_t k,
                                           const litryn_optimizer_shift *by)
{
    bands *s = b->result->bands;
    litryn_optimizer_run *run = litryn_optimizer_last_run(s);
    const litryn_optimizer_run *x = (const litryn_optimizer_run *)was->runs.data + k;
    if (run->closed || run->balanced || x->end > s->regions.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (x->end > x->at.region)
    {
        size_t start;
        size_t end;
        band_of(was, x->end - 1, &start, &end);
        memcpy((litryn_paragraph_region *)s->regions.data + start,
               (const litryn_paragraph_region *)was->regions.data + start,
               (x->end - start) * sizeof(litryn_paragraph_region));
    }
    run->closed = x->closed;
    run->end = x->end;
    run->pending = x->closed ? x->pending + by->notes : 0;
    run->due = x->closed ? x->due + by->notes : 0;
    run->leaves = x->leaves;
    run->owed_at = s->owed.length;
    run->owed_count = x->owed_count;
    TRY(x->owed_count ? litryn_vector_append(&s->owed, (const size_t *)was->owed.data + x->owed_at,
                                             x->owed_count)
                      : LITRYN_OK);
    if (x->balanced)
    {
        run->balanced = litryn_balanced_frame_held(x->balanced);
        run->balanced_paragraph = x->balanced_paragraph + by->paragraphs;
        run->balanced_line = x->balanced_line + by->lines;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_runs_as(builder *b, const bands *was, size_t k, size_t end,
                                       const litryn_optimizer_shift *by)
{
    const litryn_optimizer_run *runs = was->runs.data;
    for (; k < end; ++k)
    {
        TRY(litryn_optimizer_run_ends_as(b, was, k - 1, by));
        const litryn_optimizer_run run = {
            .paragraph = runs[k].paragraph + by->paragraphs,
            .line = runs[k].line + by->lines,
            .at = litryn_optimizer_cursor_renumbered(&runs[k].at, by->notes),
            .columns = runs[k].columns,
            .right = runs[k].right,
            .measure = runs[k].measure,
            .leaves = SIZE_MAX};
        TRY(run_open(b, &run, k + 1 < end ? runs[k].end : SIZE_MAX));
    }
    return LITRYN_OK;
}
