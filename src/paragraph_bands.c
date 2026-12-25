#include "paragraph_optimizer_internal.h"
typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Spans (`span`, LANGUAGE §4; litryn_paragraph_flow.span_columns). Regions are bands made as
 * composition proceeds: the list holds the bands closed so far, then the default continuation for
 * the span class of the band holding the cursor, a pure function of (frame, top, class): that
 * band's regions from its top, then each later frame's at its full height. A paragraph of another
 * class closes the band (a band of columns is balanced, a span band ends below its lines) and the
 * list past it is made again for the new class, below it or from the next frame's top. Keep groups
 * end at a class change, so no rewind reaches back across a close. */

typedef struct band_frame
{
    size_t first, columns; /* Its columns in the given regions. */
    litryn_layout_unit extent;
    /* Its first region's page bits (bit 1 a page, bits 2 and 3 its side); its columns balance
     * (column-balance). */
    unsigned char page;
    bool balanced;
} band_frame;

/* A paragraph's span class: its columns (zero: none) and whether they stand at the right. */
static unsigned span_of(const litryn_paragraph_flow *f, size_t pi, bool *right)
{
    const unsigned columns = litryn_paragraph_flow_span(f, pi);
    *right = columns > 1 && litryn_paragraph_flow_span_right(f, pi);
    return columns > 1 ? columns : 0;
}

static void refresh(builder *b)
{
    litryn_paragraph_flow *f = b->band_flow;
    f->region_map = (litryn_paragraph_region_map){0};
    f->regions = b->result->regions.data;
    f->region_count = b->result->regions.length;
    f->region_starts = b->band_starts.data;
    f->balance = f->balance ? b->band_balance.data : NULL;
    f->first_kinds = b->band_kinds.data;
    f->first_lengths = b->band_lengths.data;
}

/* Keeps the first `keep` regions and makes the continuation for a class from `frame`'s `top`. */
static litryn_result generate(builder *b, size_t keep, size_t frame, litryn_layout_unit top,
                              unsigned span, bool right, litryn_layout_unit measure)
{
    b->result->regions.length = b->result->bands.length = keep;
    b->band_starts.length = b->band_balance.length = keep;
    if (b->given_kinds)
    {
        b->band_kinds.length = b->band_lengths.length = keep;
    }
    const band_frame *fs = b->band_frames.data;
    for (size_t at = frame; at < b->band_frames.length; ++at)
    {
        const band_frame *fr = &fs[at];
        const litryn_layout_unit from = at == frame ? top : 0;
        if (from >= fr->extent)
        {
            continue;
        }
        const unsigned columns = span && span < fr->columns ? span : (unsigned)fr->columns;
        const size_t count = span ? 1 : fr->columns;
        for (size_t c = 0; c < count; ++c)
        {
            const litryn_paragraph_band band = {.frame = at,
                                                .first_column =
                                                    span ? (right ? fr->columns - columns : 0) : c,
                                                .columns = span ? columns : 1,
                                                .top = from};
            const size_t slot =
                litryn_paragraph_region_slot(b->given_map, fr->first + band.first_column);
            const litryn_paragraph_region region = {
                .measure = span ? measure : b->given_regions[slot].measure,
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
            TRY(litryn_vector_append(&b->result->regions, &region, 1));
            TRY(litryn_vector_append(&b->result->bands, &band, 1));
            TRY(litryn_vector_append(&b->band_starts, &start, 1));
            TRY(litryn_vector_append(&b->band_balance, &balance, 1));
        }
    }
    refresh(b);
    return LITRYN_OK;
}

litryn_result litryn_optimizer_bands_begin(builder *b)
{
    litryn_paragraph_flow *f = (litryn_paragraph_flow *)b->request->flow;
    if (!f || !f->span_count)
    {
        return LITRYN_OK;
    }
    /* Floors given by the caller name the given regions, which bands replace. */
    if ((!f->setup_at && (!f->span_columns || !f->span_right || !f->span_measures)) ||
        !f->region_starts || b->given->start_region_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = b->result->allocator;
    TRY(litryn_vector_init(&b->band_frames, a, sizeof(band_frame), _Alignof(band_frame)));
    TRY(litryn_vector_init(&b->band_starts, a, 1, 1));
    TRY(litryn_vector_init(&b->band_balance, a, 1, 1));
    TRY(litryn_vector_init(&b->result->regions, a, sizeof(litryn_paragraph_region),
                           _Alignof(litryn_paragraph_region)));
    TRY(litryn_vector_init(&b->result->bands, a, sizeof(litryn_paragraph_band),
                           _Alignof(litryn_paragraph_band)));
    /* The frames: each begins at a group start, its columns one height. */
    for (size_t i = 0; i < f->region_count; ++i)
    {
        if (litryn_paragraph_flow_region_start(f, i) & 1u)
        {
            const band_frame fr = {
                .first = i,
                .extent = litryn_paragraph_flow_region(f, i).extent,
                .page = (unsigned char)(litryn_paragraph_flow_region_start(f, i) & 14u),
                .balanced = f->balance && (litryn_paragraph_flow_balance(f, i) & 1u)};
            TRY(litryn_vector_append(&b->band_frames, &fr, 1));
        }
        else if (!b->band_frames.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        band_frame *fr = (band_frame *)b->band_frames.data + b->band_frames.length - 1;
        if (litryn_paragraph_flow_region(f, i).extent != fr->extent)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++fr->columns;
    }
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
    return generate(b, 0, 0, 0, 0, false, 0);
}

bool litryn_optimizer_same_band(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (!b->band_flow || pi + 1 >= f->span_count)
    {
        return true;
    }
    bool right, next_right;
    return span_of(f, pi, &right) == span_of(f, pi + 1, &next_right) && right == next_right;
}

litryn_layout_unit litryn_optimizer_region_origin(const builder *b, size_t region)
{
    return b->band_flow && region < b->result->bands.length
               ? ((const litryn_paragraph_band *)b->result->bands.data)[region].top
               : 0;
}

bool litryn_optimizer_inner_top(const builder *b, size_t region)
{
    if (!b->band_flow || region >= b->result->bands.length)
    {
        return false;
    }
    const litryn_paragraph_band *band =
        (const litryn_paragraph_band *)b->result->bands.data + region;
    return band->columns > 1 && band->top > 0;
}

/* The unbalanced height of a band of regions [first, end): its lowest line's or table row's end, or
 * the cursor's use when it stands there. */
static litryn_layout_unit band_height(builder *b, size_t first, size_t end)
{
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    litryn_layout_unit height = 0;
    for (size_t i = b->result->line_count; i > 0 && ls[i - 1].flow.region >= first; --i)
    {
        const litryn_paragraph_flow_line *l = &ls[i - 1].flow;
        if (l->region < end && l->block_start + l->above + l->below > height)
        {
            height = l->block_start + l->above + l->below;
        }
    }
    const litryn_optimizer_foot *feet = b->result->feet.data;
    litryn_paragraph_line_reader reader = {.result = b->result};
    for (size_t i = b->result->feet.length; i > 0 && feet[i - 1].region >= first; --i)
    {
        const litryn_paragraph_row_foot foot =
            litryn_paragraph_row_read(&reader, b->request->flow, feet[i - 1].paragraph);
        if (foot.region < end && foot.used + foot.repeated > height)
        {
            height = foot.used + foot.repeated;
        }
    }
    if (b->cursor.region >= first && b->cursor.region < end && b->cursor.used > height)
    {
        height = b->cursor.used;
    }
    return height;
}

litryn_result litryn_optimizer_band_change(builder *b, size_t pi, bool *changed)
{
    *changed = false;
    if (!b->band_flow || (pi >= b->notes_from && b->cursor.pending == b->cursor.due))
    {
        return LITRYN_OK; /* A footnote's body is set in its areas, in no band. */
    }
    litryn_paragraph_flow *f = b->band_flow;
    /* Past a full region. The cursor moves there only as the band changes: the row or paragraph
     * that opens in it goes on from the region it left (litryn_optimizer_table_open). */
    litryn_optimizer_cursor at = b->cursor;
    litryn_optimizer_skip_full(b, &at);
    const size_t r = at.region;
    if (r >= f->region_count)
    {
        return LITRYN_OK; /* Overset: the virtual suffix has no bands. */
    }
    bool right;
    const unsigned span = span_of(f, pi, &right);
    const litryn_paragraph_band *bands = b->result->bands.data;
    const litryn_paragraph_band now = bands[r];
    const band_frame *fr = (const band_frame *)b->band_frames.data + now.frame;
    /* A one-column frame takes a span as its column. */
    const unsigned columns = span && span < fr->columns ? span : (unsigned)fr->columns;
    const bool spans = span && fr->columns > 1;
    const bool spanning = now.columns > 1; /* The cursor's band is a span band. */
    const size_t first = spans ? (right ? fr->columns - columns : 0) : 0;
    if (spanning == spans && (!spans || (now.columns == columns && now.first_column == first)))
    {
        return LITRYN_OK;
    }
    *changed = true;
    b->cursor = at;
    const litryn_layout_unit measure = spans ? litryn_paragraph_flow_span_measure(f, pi) : 0;
    size_t start = r; /* The band holding the cursor. */
    while (start > 0 && bands[start - 1].frame == now.frame && bands[start - 1].top == now.top)
    {
        --start;
    }
    size_t end = r + 1;
    while (end < b->result->bands.length && bands[end].frame == now.frame &&
           bands[end].top == now.top)
    {
        ++end;
    }
    litryn_layout_unit height = 0;
    litryn_optimizer_cursor left = b->cursor; /* Where the text before pi left its notes. */
    if ((r != start || b->cursor.used) && spanning)
    {
        height = b->cursor.used;
    }
    else if (r != start || b->cursor.used)
    {
        /* A band of columns closes balanced (litryn_optimizer_balance_band), holding every note. */
        TRY(litryn_optimizer_balance_band(b, start, end, &height));
        left.pending = height ? left.due : left.pending;
        if (!height)
        {
            height = band_height(b, start, end);
            /* With footnotes, their areas too. */
            TRY(litryn_optimizer_notes_left(b, pi, start, end, &height, &left));
        }
    }
    else if (b->cursor.area)
    {
        /* The notes standing where the band is made again are owed again. */
        litryn_layout_unit none = 0;
        TRY(litryn_optimizer_notes_left(b, pi, start, start, &none, &left));
    }
    const size_t next = height ? end : start; /* The new band's first region. */
    litryn_paragraph_region *regions = b->result->regions.data;
    for (size_t i = start; i < next; ++i)
    {
        regions[i].extent = height;
    }
    TRY(generate(b, next, now.frame, now.top + height, spans ? columns : 0, right, measure));
    /* A carry goes on in the columns after the text's last, as high as the band closed, then in the
     * new band (litryn_paragraph_flow.note_bodies). */
    while (left.pending < left.due && left.region + 1 < next)
    {
        litryn_optimizer_next_region(b, &left);
    }
    b->band_paragraph = pi;
    b->band_enters =
        (litryn_optimizer_cursor){.region = next - 1, .pending = left.pending, .due = left.due};
    b->cursor = b->band_enters;
    litryn_optimizer_next_region(b, &b->cursor);
    return LITRYN_OK;
}
