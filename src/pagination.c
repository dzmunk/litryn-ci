#include "pagination_internal.h"

struct litryn_pagination_result
{
    litryn_allocator allocator;
    const litryn_block_layout_result *layout;
    litryn_layout_unit page_block_extent;
    litryn_vector pages;
    litryn_pagination_line *lines;
    size_t line_count;
};

static litryn_result add(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    /* A column's first line may stand above its top (a first baseline): b below zero. */
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

/* The paragraphs one after another, each line within its paragraph's content after the one before
 * it, and the whitespace between and around them: the stack's extent less the lines' extents. */
static litryn_result validate(litryn_block_layout_reader *v, litryn_layout_unit *extent,
                              litryn_layout_unit *whitespace)
{
    litryn_layout_unit cursor = 0;
    litryn_layout_unit lines = 0;
    size_t next = 0;
    for (size_t pi = 0; pi < v->paragraph_count; ++pi)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(v, pi);
        if (p.first_line != next || p.line_count > v->line_count - next || p.before < 0 ||
            p.after < 0 || p.content_start != p.before || p.content_end < p.content_start ||
            (!p.line_count && p.content_start != p.content_end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit end;
        TRY(add(p.content_end, p.after, &end));
        if (end != p.outer_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit previous_end = p.content_start;
        for (size_t i = 0; i < p.line_count; ++i)
        {
            const litryn_block_layout_line l = litryn_block_layout_line_at(v, next + i);
            if (l.paragraph != pi || l.input_line != next + i || l.block_start < previous_end ||
                l.block_end <= l.block_start || l.block_end > p.content_end ||
                l.baseline < l.block_start || l.baseline > l.block_end ||
                (!i && l.block_start != p.content_start))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(add(lines, l.block_end - l.block_start, &lines));
            previous_end = l.block_end;
        }
        if (p.line_count && previous_end != p.content_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(add(cursor, p.outer_end, &cursor));
        next += p.line_count;
    }
    if (next != v->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *extent = cursor;
    *whitespace = cursor - lines;
    return LITRYN_OK;
}

typedef struct scanner
{
    litryn_block_layout_reader *input;
    litryn_block_layout_stack stack;
    litryn_layout_unit extent;
    litryn_pagination_result *result;
    litryn_pagination_work work;
    size_t next;
    litryn_block_layout_line current;
} scanner;

static litryn_result load(scanner *s)
{
    if (s->next < s->input->line_count)
    {
        TRY(litryn_block_layout_stacked_line(s->input, &s->stack, s->next, &s->current));
        ++s->work.lines_examined;
    }
    return LITRYN_OK;
}

static litryn_result emit_line(scanner *s, litryn_layout_unit start)
{
    litryn_pagination_line l = {.input_line = s->next,
                                .page = s->result->pages.length,
                                .paragraph = s->current.paragraph,
                                .block_start = s->current.block_start - start,
                                .baseline = s->current.baseline - start,
                                .block_end = s->current.block_end - start};
    s->result->lines[s->next] = l;
    ++s->next;
    ++s->work.lines;
    return load(s);
}

static litryn_result paginate(scanner *s)
{
    litryn_layout_unit start = 0;
    TRY(load(s));
    while (start < s->extent)
    {
        /* Output counts/bytes cannot wrap, even for enormous whitespace flow. */
        if (s->result->pages.length >= SIZE_MAX / sizeof(litryn_pagination_page))
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit remaining = s->extent - start;
        litryn_layout_unit amount =
            remaining < s->result->page_block_extent ? remaining : s->result->page_block_extent;
        litryn_layout_unit nominal = start + amount; /* <= validated root extent. */
        litryn_pagination_page p = {
            .first_line = s->next, .flow_start = start, .flow_end = nominal};
        ++s->work.nominal_boundaries;
        while (s->next < s->input->line_count && s->current.block_end <= nominal)
        {
            s->work.exact_line_end_boundaries += s->current.block_end == nominal;
            TRY(emit_line(s, start));
        }
        if (s->next < s->input->line_count)
        {
            s->work.exact_line_start_boundaries += s->current.block_start == nominal;
            if (s->current.block_start < nominal)
            {
                /* The current line ends after nominal. All earlier lines have
                 * been emitted; validation proves it cannot start before start. */
                if (s->current.block_start > start)
                {
                    p.flow_end = s->current.block_start;
                    ++s->work.snapped_boundaries;
                }
                else
                {
                    p.flow_end = s->current.block_end;
                    p.overfull = true;
                    TRY(emit_line(s, start));
                }
            }
        }
        p.line_count = s->next - p.first_line;
        p.block_extent = p.flow_end - start;
        p.blank = p.line_count == 0;
        TRY(litryn_vector_append(&s->result->pages, &p, 1));
        ++s->work.pages;
        s->work.blank_pages += p.blank;
        s->work.overfull_pages += p.overfull;
        if (p.line_count > s->work.max_lines_per_page)
        {
            s->work.max_lines_per_page = p.line_count;
        }
        start = p.flow_end;
    }
    return LITRYN_OK;
}

litryn_result litryn_pagination_build(litryn_allocator allocator,
                                      const litryn_pagination_request *q,
                                      litryn_pagination_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->layout || q->page_block_extent <= 0 ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_block_layout_reader v;
    TRY(litryn_block_layout_read(q->layout, &v));
    litryn_layout_unit extent;
    litryn_layout_unit whitespace;
    TRY(validate(&v, &extent, &whitespace));
    /* Each page contains at most nominal capacity of whitespace; overfull pages
     * contain only one atomic line. Reject an impossible minimum output size
     * without iterating through a gigantic spacing interval. */
    uint64_t minimum_pages =
        (uint64_t)(whitespace / q->page_block_extent) + (whitespace % q->page_block_extent != 0);
    if (minimum_pages > SIZE_MAX / sizeof(litryn_pagination_page))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (v.line_count > SIZE_MAX / sizeof(litryn_pagination_line))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_pagination_result *r;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_pagination_result), (void **)&r));
    *r = (litryn_pagination_result){
        .allocator = allocator, .layout = q->layout, .page_block_extent = q->page_block_extent};
    litryn_result status = litryn_vector_init(&r->pages, allocator, sizeof(litryn_pagination_page),
                                              _Alignof(litryn_pagination_page));
    r->line_count = v.line_count;
    if (status == LITRYN_OK && v.line_count)
    {
        status = litryn_allocate(allocator, v.line_count * sizeof(*r->lines),
                                 _Alignof(litryn_pagination_line), (void **)&r->lines);
    }
    scanner s = {.input = &v, .result = r, .extent = extent};
    if (status == LITRYN_OK)
    {
        status = paginate(&s);
    }
    if (status != LITRYN_OK)
    {
        litryn_pagination_destroy(r);
    }
    else
    {
        *out = (litryn_pagination_report){.result = r, .work = s.work};
    }
    return status;
}

void litryn_pagination_destroy(litryn_pagination_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_deallocate(r->allocator, r->lines, r->line_count * sizeof(*r->lines),
                      _Alignof(litryn_pagination_line));
    litryn_vector_destroy(&r->pages);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_pagination_result));
}

litryn_result litryn_pagination_get(const litryn_pagination_result *r, litryn_pagination_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_pagination_view){.layout = r->layout,
                                    .page_block_extent = r->page_block_extent,
                                    .pages = r->pages.data,
                                    .page_count = r->pages.length,
                                    .lines = r->lines,
                                    .line_count = r->line_count};
    return LITRYN_OK;
}

static litryn_result columns(litryn_publishing_flow_result *r, const litryn_publishing_view *model)
{
    size_t frame = model->stories[r->view.story].first_frame;
    size_t visited = 0;
    while (frame != SIZE_MAX)
    {
        const litryn_publishing_frame_view location =
            litryn_publishing_frame_at(model->order, frame);
        if (!location.definition || ++visited > model->frame_count ||
            location.definition->story != r->view.story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A shaped frame's outline, read here from the model itself. */
        size_t outline_first = r->rings.length;
        litryn_layout_unit inset = 0;
        /* A path frame's path, read here from the model itself. */
        const size_t chord_first = r->chords.length;
        litryn_publishing_path path = {0};
        if (location.definition->along)
        {
            TRY(litryn_publishing_frame_path(r->view.publishing, frame, &r->chords, &path));
        }
        else if (location.definition->shaped)
        {
            TRY(litryn_publishing_frame_outline(r->view.publishing, frame, &r->rings, &inset));
        }
        /* Counted before the columns: their outline wraps' rings follow it in the same list. */
        const size_t outline_count = r->rings.length - outline_first;
        for (size_t i = 0; i < location.definition->columns; ++i)
        {
            litryn_publishing_flow_column c = {.outline_first = outline_first,
                                               .outline_count = outline_count,
                                               .outline_inset = inset,
                                               .chord_first = chord_first,
                                               .chord_count = r->chords.length - chord_first,
                                               .path = path};
            TRY(litryn_publishing_column_materialize(r->view.publishing, frame, i, &c.box));
            /* The outline wraps reaching it, read as text layout reads them. */
            c.wrap_first = r->wrap_outlines.length;
            if (r->wrap_sources.outlines)
            {
                TRY(litryn_publishing_wrap_outlines(r->view.publishing, frame, i, &r->rings,
                                                    &r->wrap_outlines));
            }
            c.wrap_count = r->wrap_outlines.length - c.wrap_first;
            const litryn_layout_unit measure = c.box.right - c.box.left;
            r->narrowest = !r->columns.length || measure < r->narrowest ? measure : r->narrowest;
            TRY(litryn_vector_append(&r->columns, &c, 1));
        }
        frame = location.next;
    }
    return LITRYN_OK;
}

/* A paragraph's lanes (its record's), zero lanes for none. */
static litryn_publishing_flow_split plan_split(const litryn_publishing_flow_plan *plan,
                                               size_t paragraph)
{
    if (!plan_has(plan, LITRYN_PARAGRAPH_HAS_SPLITS))
    {
        return (litryn_publishing_flow_split){0};
    }
    const litryn_paragraph_record *r = plan_record(plan, paragraph);
    return (litryn_publishing_flow_split){.lanes = r->setup.split_lanes,
                                          .from_right = r->split_from_right,
                                          .gutter = r->split_gutter,
                                          .left = r->split_left,
                                          .width = r->split_width};
}

/* With spans, the plan's regions (litryn_publishing_flow_plan.regions): in thread order, each
 * frame's bands from its top down without overlap, a band of columns every column of its frame
 * at one top and extent, a span band one region of its columns at the start or end edge. */
static litryn_result band_columns(litryn_publishing_flow_result *r,
                                  const litryn_publishing_view *model,
                                  const litryn_publishing_flow_plan *plan)
{
    size_t frame = model->stories[r->view.story].first_frame;
    size_t visited = 0;
    litryn_layout_unit below = 0; /* Where the frame's next band may start. */
    for (size_t i = 0; i < plan->region_count;)
    {
        const litryn_publishing_flow_region *d = &plan->regions[i];
        while (frame != SIZE_MAX && frame != d->frame)
        {
            frame = litryn_publishing_frame_at(model->order, frame).next;
            below = 0;
        }
        const litryn_publishing_frame *definition =
            litryn_publishing_frame_at(model->order, frame).definition;
        if (!definition || ++visited > plan->region_count || definition->story != r->view.story ||
            d->top < below || !d->columns || d->columns > definition->columns)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A band of columns holds every column of its frame; a span band is one region. */
        const size_t count = d->columns == 1 ? definition->columns : 1;
        if (count > plan->region_count - i ||
            (d->columns > 1 &&
             (d->first_column != (d->from_right ? definition->columns - d->columns : 0) ||
              (d->from_right && d->first_column == 0))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t c = 0; c < count; ++c)
        {
            const litryn_publishing_flow_region *e = &plan->regions[i + c];
            if (e->frame != d->frame || e->top != d->top || e->extent != d->extent ||
                e->columns != d->columns || (count > 1 && (e->first_column != c || e->from_right)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_flow_column column = {.region = *e};
            TRY(litryn_publishing_region_materialize(r->view.publishing, frame, e->first_column,
                                                     e->columns, e->measure, e->from_right, e->top,
                                                     e->extent, &column.box));
            if (e->columns == 1)
            {
                litryn_publishing_column_box whole;
                TRY(litryn_publishing_column_materialize(r->view.publishing, frame, e->first_column,
                                                         &whole));
                if (column.box.right != whole.right)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT; /* A column's own width. */
                }
                r->narrowest =
                    !r->columns.length || e->measure < r->narrowest ? e->measure : r->narrowest;
            }
            TRY(litryn_vector_append(&r->columns, &column, 1));
        }
        below = d->top + d->extent;
        i += count;
    }
    return LITRYN_OK;
}

/* Whether a column's top is no column, frame or page top: a span band below another band. */
static bool inner_top(const litryn_publishing_flow_result *r, size_t column)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    return c->region.columns > 1 && c->region.top > 0;
}

/* A thread column's extent: its box's, or a balanced frame's. */
static litryn_layout_unit column_extent(const litryn_publishing_flow_result *r, size_t column)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    return column - r->view.balance.first_column < r->view.balance.column_count
               ? r->view.balance.extent
               : c->box.bottom - c->box.top;
}

/* Footnotes (litryn_publishing_flow_plan.areas): each area is a column of its own at its column's
 * foot, appended after the thread's, which holds its text above the area and the gap. */
static litryn_result note_areas(litryn_publishing_flow_result *r,
                                const litryn_publishing_flow_plan *plan)
{
    const size_t thread = r->columns.length;
    if (plan->note_gap < 0 || (plan->area_count && !plan->areas) ||
        (plan->note_count && !plan->note_at))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The notes' measure: the thread's narrowest column (a span band's is no column). */
    litryn_layout_unit narrowest = 0;
    for (size_t c = 0; c < thread; ++c)
    {
        const litryn_publishing_flow_column *col =
            &((const litryn_publishing_flow_column *)r->columns.data)[c];
        const litryn_layout_unit width = col->box.right - col->box.left;
        if (col->region.columns <= 1 && (!narrowest || width < narrowest))
        {
            narrowest = width;
        }
    }
    for (size_t k = 0; k < plan->area_count; ++k)
    {
        const litryn_publishing_flow_area *a = &plan->areas[k];
        litryn_publishing_flow_column *cs = r->columns.data;
        /* A span band holds no area: its notes are carried under it. */
        if (a->column >= thread || (k && a->column <= plan->areas[k - 1].column) ||
            cs[a->column].region.columns > 1 || a->height <= 0 ||
            a->height > INT64_MAX - plan->note_gap ||
            a->height + plan->note_gap > column_extent(r, a->column))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The gap is the area's top, above its first line: a box's top edge, a rule over the
         * notes, can stand in it. */
        cs[a->column].reserve = a->height + plan->note_gap;
        litryn_publishing_flow_column area = {
            .box = cs[a->column].box, .area_of = a->column + 1, .used = plan->note_gap};
        /* At its column's foot: a balanced column's, which its extent ends. */
        area.box.bottom = area.box.top + column_extent(r, a->column);
        area.box.top = area.box.bottom - cs[a->column].reserve;
        area.box.right = area.box.left + narrowest;
        TRY(litryn_vector_append(&r->columns, &area, 1));
    }
    return LITRYN_OK;
}

/* A footnote paragraph's drop cap (LANGUAGE §4): the lines it keeps together from its first and
 * the extent its missing lines take below its last when it is shorter than its cap. */
static litryn_result note_cap(const litryn_publishing_flow_plan *plan,
                              const litryn_block_layout_paragraph *p, size_t *joined,
                              litryn_layout_unit *missing)
{
    const size_t pi = p->input_paragraph;
    const litryn_paragraph_flow_cap c = plan_record(plan, pi)->setup.cap;
    const size_t cap = c.lines;
    *joined = cap < p->line_count ? cap : p->line_count;
    *missing = 0;
    if (cap > p->line_count)
    {
        const litryn_layout_unit lacking = (litryn_layout_unit)(cap - p->line_count);
        if (c.pitch <= 0 || c.pitch > INT64_MAX / lacking)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *missing = lacking * c.pitch;
    }
    return LITRYN_OK;
}

/* A footnote's split paragraph (LANGUAGE §4): the least band whose lanes, each taking its lines
 * while they fit, hold them all, the height its lines take as one in an area; zero lanes for a
 * paragraph not split. */
static litryn_result note_lanes(litryn_block_layout_reader *blocks,
                                const litryn_publishing_flow_plan *plan,
                                const litryn_block_layout_paragraph *p, unsigned *lanes,
                                litryn_layout_unit *band)
{
    *lanes = plan_split(plan, p->input_paragraph).lanes;
    *band = 0;
    if (!*lanes || !p->line_count)
    {
        *lanes = 0;
        return LITRYN_OK;
    }
    litryn_layout_unit total = 0;
    litryn_layout_unit low = 0;
    for (size_t n = 0; n < p->line_count; ++n)
    {
        const litryn_block_layout_line line_at =
            litryn_block_layout_line_at(blocks, p->first_line + n);
        const litryn_block_layout_line *line = &line_at;
        const litryn_layout_unit height = line->block_end - line->block_start;
        TRY(add(total, height, &total));
        low = height > low ? height : low;
    }
    litryn_layout_unit high = total;
    while (low < high)
    {
        const litryn_layout_unit middle = low + (high - low) / 2;
        unsigned used = 1;
        litryn_layout_unit lane = 0;
        for (size_t n = 0; n < p->line_count; ++n)
        {
            const litryn_block_layout_line line_at =
                litryn_block_layout_line_at(blocks, p->first_line + n);
            const litryn_block_layout_line *line = &line_at;
            const litryn_layout_unit height = line->block_end - line->block_start;
            if (height > middle - lane)
            {
                ++used;
                lane = 0;
            }
            lane += height;
        }
        if (used <= *lanes)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    *band = low;
    return LITRYN_OK;
}

/* A column's record in `row_feet`, NULL where no table's row stands in it. */
static column_foot *row_foot(const litryn_publishing_flow_result *r, size_t column)
{
    column_foot *feet = r->row_feet.data;
    size_t low = 0;
    size_t high = r->row_feet.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (feet[middle].column < column)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < r->row_feet.length && feet[low].column == column ? &feet[low] : NULL;
}

/* The lowest end of a thread column's placed lines and table rows, its top without any. Lines that
 * follow the plan stand one below another, those of a row beside a wrap on one baseline: only its
 * last row is read. A table's cells and a split paragraph's lanes stand side by side, and a row
 * ends below its cells' lines, their insets and its least height counted. */
static litryn_layout_unit column_lowest(const litryn_publishing_flow_result *r, size_t column,
                                        litryn_publishing_flow_lines *lines)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    const size_t end = c->first_line + c->line_count;
    const column_foot *foot = row_foot(r, column);
    litryn_layout_unit lowest = c->box.top + (foot ? foot->end : 0);
    litryn_publishing_flow_line after = {0};
    for (size_t i = end; i-- > c->first_line;)
    {
        const litryn_publishing_flow_line line = litryn_publishing_flow_line_at(lines, i);
        if (r->follows && i + 1 < end && !(after.wrapped && line.baseline == after.baseline))
        {
            break;
        }
        lowest = line.block_end > lowest ? line.block_end : lowest;
        after = line;
    }
    return lowest;
}

/* The one of columns [from, end) holding line `line`, SIZE_MAX for none: the lines of the text go
 * through the thread's columns in order and the notes' through the areas after them. */
static size_t column_holding(const litryn_publishing_flow_result *r, size_t line, size_t from,
                             size_t end)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    size_t low = from;
    size_t high = end;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (cs[middle].first_line <= line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    /* The last that starts at the line or before it: one before it that does holds none past it. */
    return low > from && line - cs[low - 1].first_line < cs[low - 1].line_count ? low - 1
                                                                                : SIZE_MAX;
}

/* The first note whose first line, or with `mark` its mark's, is at or past `line`. */
static size_t note_from(const litryn_publishing_flow_plan *plan, size_t line, bool mark)
{
    size_t low = 0;
    size_t high = plan->note_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_publishing_flow_note n = plan->note_at(plan->note_user, middle);
        if ((mark ? n.mark_line : n.first_line) < line)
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

/* The footnotes' paragraphs [from, end), their lines placed as one from the first: a drop cap's
 * stand in one area, and a split paragraph's. */
static litryn_result check_joined(const litryn_publishing_flow_result *r,
                                  litryn_block_layout_reader *blocks,
                                  const litryn_publishing_flow_plan *plan, size_t from, size_t end)
{
    const size_t thread = r->columns.length - plan->area_count;
    for (size_t pi = from; pi < end; ++pi)
    {
        const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(blocks, pi);
        const litryn_block_layout_paragraph *p = &p_at;
        size_t joined;
        litryn_layout_unit missing;
        TRY(note_cap(plan, p, &joined, &missing));
        if (plan_split(plan, p->input_paragraph).lanes)
        {
            joined = p->line_count;
        }
        if (joined > 1 &&
            column_holding(r, p->first_line, thread, r->columns.length) !=
                column_holding(r, p->first_line + joined - 1, thread, r->columns.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* What placing the unit from note line `line` below a column's text takes of its area: a hanging
 * marker takes no extent, going with the line after it, a drop cap's lines go together, with the
 * extent of those it lacks, and a split paragraph's in its band; `kept`, with the lines after it
 * that the note's keeps hold to it. */
static litryn_result note_need(const litryn_publishing_flow_result *r,
                               litryn_block_layout_reader *blocks,
                               const litryn_publishing_flow_plan *plan, size_t line, bool kept,
                               litryn_layout_unit *need)
{
    while (line + 1 < r->line_count &&
           plan_hanging(plan, litryn_block_layout_paragraph_at(
                                  blocks, litryn_block_layout_line_at(blocks, line).paragraph)
                                  .input_paragraph))
    {
        ++line;
    }
    const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(
        blocks, litryn_block_layout_line_at(blocks, line).paragraph);
    const litryn_block_layout_paragraph *p = &p_at;
    size_t joined;
    litryn_layout_unit missing;
    TRY(note_cap(plan, p, &joined, &missing));
    unsigned lanes;
    litryn_layout_unit band;
    TRY(note_lanes(blocks, plan, p, &lanes, &band));
    const litryn_paragraph_keep keep = plan_record(plan, p->input_paragraph)->setup.keep;
    size_t unit = line == p->first_line && joined > 1 ? line + joined : line + 1;
    while (kept && !litryn_paragraph_keep_parts(keep, unit - p->first_line, p->line_count))
    {
        ++unit;
    }
    if (lanes)
    {
        if (line != p->first_line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its lines stand in one area. */
        }
        TRY(add(*need, band, need));
    }
    for (size_t k = line; k < unit && !lanes; ++k)
    {
        const litryn_block_layout_line l = litryn_block_layout_line_at(blocks, k);
        TRY(add(*need, l.block_end - l.block_start, need));
    }
    return unit == p->first_line + p->line_count ? add(*need, missing, need) : LITRYN_OK;
}

/* The notes marked in the thread's columns [from, end), and those marked past the thread where it
 * ends there: each one's first line, placed, stands in the area of its mark's column, a span band's
 * mark's in a later column's. */
static litryn_result check_marks(const litryn_publishing_flow_result *r,
                                 const litryn_publishing_flow_plan *plan, size_t from, size_t end)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    const size_t thread = r->columns.length - plan->area_count;
    const size_t past = end < thread ? cs[end].first_line : SIZE_MAX;
    size_t note = from ? note_from(plan, cs[from].first_line, true) : 0;
    size_t before = note ? plan->note_at(plan->note_user, note - 1).first_line : 0;
    for (; note < plan->note_count; ++note)
    {
        const litryn_publishing_flow_note n = plan->note_at(plan->note_user, note);
        if (n.mark_line >= r->text_lines || n.first_line >= r->line_count ||
            (note && n.first_line <= before))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (n.mark_line >= past)
        {
            break;
        }
        before = n.first_line;
        const size_t area = column_holding(r, n.first_line, thread, r->columns.length);
        const size_t mark = column_holding(r, n.mark_line, from, end);
        const bool band = mark != SIZE_MAX && cs[mark].region.columns > 1;
        if (area != SIZE_MAX &&
            (band ? cs[area].area_of - 1 <= mark : cs[area].area_of - 1 != mark))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* The areas of the thread's columns [from, end), one it has none for too, hold all they can: no
 * line owed to a column (its note's mark in it or before) that its area leaves out would have
 * fitted there below the text's last line with those its keeps hold to it, or alone in a column
 * that holds nothing. */
static litryn_result check_left_out(const litryn_publishing_flow_result *r,
                                    litryn_block_layout_reader *blocks,
                                    const litryn_publishing_flow_plan *plan,
                                    litryn_publishing_flow_lines *lines, size_t from, size_t end)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    const size_t thread = r->columns.length - plan->area_count;
    /* The first area of these columns or of a later one, and the notes' next line there. */
    size_t area = thread;
    for (size_t high = r->columns.length; area < high;)
    {
        const size_t middle = area + (high - area) / 2;
        if (cs[middle].area_of <= from)
        {
            area = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    size_t next = area > thread ? cs[area - 1].first_line + cs[area - 1].line_count : r->text_lines;
    for (size_t t = from; t < end; ++t)
    {
        const litryn_publishing_flow_column *c = &cs[t];
        const litryn_layout_unit text_end = column_lowest(r, t, lines) - c->box.top;
        litryn_layout_unit held = 0;
        if (area < r->columns.length && cs[area].area_of == t + 1)
        {
            held = cs[area].box.bottom - cs[area].box.top;
            next = cs[area].first_line + cs[area].line_count;
            ++area;
        }
        if (next == r->line_count)
        {
            break;
        }
        if (c->region.columns > 1)
        {
            continue; /* A span band holds no area. */
        }
        /* The note the next line is of, the last that starts at it or before. */
        const litryn_publishing_flow_note owed =
            plan->note_at(plan->note_user, note_from(plan, next + 1, false) - 1);
        if (owed.mark_line >= c->first_line + c->line_count)
        {
            continue; /* Not owed here yet. */
        }
        const litryn_layout_unit room = column_extent(r, t) - text_end - held;
        litryn_layout_unit need = held ? 0 : plan->note_gap;
        TRY(note_need(r, blocks, plan, next, true, &need));
        if (need > room && !held && !text_end)
        {
            need = plan->note_gap;
            TRY(note_need(r, blocks, plan, next, false, &need));
        }
        if (need <= room)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* It would have fitted. */
        }
    }
    return LITRYN_OK;
}

/* Footnotes, checked on the placement (litryn_publishing_flow_plan.areas): an area holds exactly
 * the lines the plan gives it, or none where a line of the text is unplaced, as no note's line is
 * placed then; and the notes of the columns that are other than the last flow's stand where their
 * marks take them, as many of them as fit. */
static litryn_result check_notes(const litryn_publishing_flow_result *r,
                                 litryn_block_layout_reader *blocks,
                                 const litryn_publishing_flow_plan *plan,
                                 litryn_publishing_flow_lines *lines)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    const size_t thread = r->columns.length - plan->area_count;
    const size_t text = plan->note_at(plan->note_user, 0).first_line;
    if (r->line_count != blocks->line_count || text > r->line_count || r->text_lines != text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The placed lines of the text come before those not placed, and so do the notes'. */
    const bool text_placed = r->text_placed == text;
    if (!text_placed && r->view.placed_lines != r->text_placed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_flow_run *runs = r->placed.data;
    for (size_t k = 0; k < r->placed.length; ++k)
    {
        const size_t from = runs[k].from;
        TRY(check_joined(r, blocks, plan, from > plan->note_paragraph ? from : plan->note_paragraph,
                         runs[k].end));
    }
    for (size_t c = thread; c < r->columns.length; ++c)
    {
        const litryn_publishing_flow_area *a = &plan->areas[c - thread];
        /* With the text overset an area stays, as the text above it was set beside it. */
        if (text_placed ? cs[c].used != cs[c].box.bottom - cs[c].box.top ||
                              cs[c].first_line != a->first_line || cs[c].line_count != a->line_count
                        : cs[c].line_count != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const unsigned char *changed = r->changed.data;
    TRY(thread ? LITRYN_OK : check_marks(r, plan, 0, 0));
    for (size_t from = 0; from < thread; ++from)
    {
        size_t end = from;
        while (end < thread && changed[end])
        {
            ++end;
        }
        if (end > from)
        {
            TRY(check_marks(r, plan, from, end));
            TRY(text_placed ? check_left_out(r, blocks, plan, lines, from, end) : LITRYN_OK);
        }
        from = end;
    }
    return LITRYN_OK;
}

static void advance_column(litryn_publishing_flow_result *r, size_t *column, size_t next_line)
{
    ++*column;
    if (*column == r->text_columns)
    {
        /* The text skips the areas: each starts where the text left the thread. */
        for (; *column < r->columns.length; ++*column)
        {
            ((litryn_publishing_flow_column *)r->columns.data)[*column].first_line = next_line;
        }
    }
    if (*column < r->columns.length)
    {
        ((litryn_publishing_flow_column *)r->columns.data)[*column].first_line = next_line;
    }
}

/* Consume only empty vertical flow between a paragraph's own lines. Differences stay nonnegative
 * and bounded by the immutable input interval; absolute placement is checked separately. */
static litryn_layout_unit consume_spacing(litryn_publishing_flow_result *r, size_t *column,
                                          litryn_layout_unit amount, size_t next_line)
{
    while (amount && *column < r->columns.length)
    {
        litryn_publishing_flow_column *c =
            &((litryn_publishing_flow_column *)r->columns.data)[*column];
        if (c->chord_count)
        {
            return 0; /* No spacing on a path. */
        }
        const litryn_layout_unit remaining = capacity(r, *column) - c->used;
        const litryn_layout_unit take = amount < remaining ? amount : remaining;
        c->used += take;
        amount -= take;
        if (amount)
        {
            advance_column(r, column, next_line);
        }
    }
    return amount;
}

/* Paragraph spacing never crosses a column's end (LANGUAGE §7): the part that does not fit is
 * cut, and the next line starts at the next column's top. The virtual suffix has no end: there
 * the spacing adds to *virtual_used, when given. */
static litryn_result cut_spacing(litryn_publishing_flow_result *r, size_t column,
                                 litryn_layout_unit amount, litryn_layout_unit *virtual_used)
{
    if (column < r->columns.length)
    {
        litryn_publishing_flow_column *c =
            &((litryn_publishing_flow_column *)r->columns.data)[column];
        const litryn_layout_unit remaining = capacity(r, column) - c->used;
        c->used += c->chord_count ? 0 : amount < remaining ? amount : remaining;
        return LITRYN_OK;
    }
    return virtual_used ? add(*virtual_used, amount, virtual_used) : LITRYN_OK;
}

/* Where a paragraph's before-space starts: past a full column, whose end cut what came before.
 * Nothing used yet there makes it a column's top, which drops the before-space. */
static bool column_top(litryn_publishing_flow_result *r, size_t *column, size_t next_line)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    if (*column < r->columns.length && cs[*column].used == capacity(r, *column))
    {
        advance_column(r, column, next_line);
    }
    return *column < r->columns.length && cs[*column].used == 0 && !inner_top(r, *column);
}

/* A line set in its column's box. */
static void set_in_column(litryn_publishing_flow_line *line,
                          const litryn_publishing_column_box *box)
{
    line->left = box->left;
    line->top = box->top;
    line->right = box->right;
    line->bottom = box->bottom;
}

/* The next line, placed or not. One that follows the plan is set in its column's box, or in the
 * stretch of it that is held. */
static litryn_result put_line(litryn_publishing_flow_result *r,
                              const litryn_publishing_flow_line *line)
{
    bool apart = false;
    if (line->column != SIZE_MAX)
    {
        const litryn_publishing_column_box *box =
            &((const litryn_publishing_flow_column *)r->columns.data)[line->column].box;
        apart = line->left != box->left || line->right != box->right || line->top != box->top ||
                line->bottom != box->bottom;
        r->view.lanes |= apart;
    }
    if (r->follows)
    {
        ++r->line_count;
        if (line->lane || apart != line->wrapped)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!apart)
        {
            return LITRYN_OK;
        }
        litryn_publishing_flow_column *c =
            &((litryn_publishing_flow_column *)r->columns.data)[line->column];
        const line_stretch beside = {
            .line = line->input_line - c->first_line, .left = line->left, .right = line->right};
        c->beside_first = c->beside_count ? c->beside_first : r->beside.length;
        ++c->beside_count;
        return litryn_vector_append(&r->beside, &beside, 1);
    }
    TRY(litryn_vector_append(&r->lines, line, 1));
    r->line_count = r->lines.length;
    return LITRYN_OK;
}

/* A split paragraph's lines in one column (litryn_publishing_flow_split): the band they started
 * at, its lane so far, and the lines of r->lines from `first` on. */
typedef struct lane_part
{
    size_t column, first, lane;
    litryn_layout_unit top, used, bottom;
} lane_part;

/* A part ends: its lines' boxes run from its top to its lowest line's end, and its column has used
 * as much. */
static litryn_result close_part(litryn_publishing_flow_result *r, lane_part *part)
{
    if (part->column == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    litryn_publishing_flow_column *c =
        &((litryn_publishing_flow_column *)r->columns.data)[part->column];
    litryn_publishing_flow_line *lines = r->lines.data;
    litryn_layout_unit top;
    litryn_layout_unit bottom;
    TRY(add(c->box.top, part->top, &top));
    TRY(add(c->box.top, part->bottom, &bottom));
    for (size_t i = part->first; i < r->line_count; ++i)
    {
        lines[i].top = top;
        lines[i].bottom = bottom;
    }
    c->used = part->bottom;
    part->column = SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result place_thread(litryn_publishing_flow_result *r,
                                  litryn_block_layout_reader *blocks,
                                  const litryn_line_compose_view *composed)
{
    size_t column = 0;
    for (size_t pi = 0; pi < blocks->paragraph_count; ++pi)
    {
        const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(blocks, pi);
        const litryn_block_layout_paragraph *p = &p_at;
        /* Without a plan there are no breaks and nothing a column's top keeps. */
        const bool top = column_top(r, &column, p->first_line);
        TRY(cut_spacing(r, column, top ? 0 : p->before, NULL));
        litryn_layout_unit previous = p->content_start;
        for (size_t n = 0; n < p->line_count; ++n)
        {
            const size_t i = p->first_line + n;
            const litryn_block_layout_line input_at = litryn_block_layout_line_at(blocks, i);
            const litryn_block_layout_line *input = &input_at;
            litryn_publishing_flow_line line = {.input_line = i, .column = SIZE_MAX};
            consume_spacing(r, &column, input->block_start - previous, i);
            const litryn_layout_unit height = input->block_end - input->block_start;
            while (column < r->columns.length)
            {
                litryn_publishing_flow_column *c =
                    &((litryn_publishing_flow_column *)r->columns.data)[column];
                if (c->used == c->box.bottom - c->box.top)
                {
                    advance_column(r, &column, i);
                    continue;
                }
                if (litryn_line_compose_line_at(composed, i).max_inline_advance !=
                        c->box.right - c->box.left &&
                    r->view.first_width_mismatch == SIZE_MAX)
                {
                    /* Even a skipped candidate needs composition at its own width
                     * before its height can establish that it does not fit. */
                    r->view.first_width_mismatch = i;
                    r->view.mismatch_column = column;
                }
                if (height <= c->box.bottom - c->box.top - c->used)
                {
                    line.column = column;
                    line.required_measure = c->box.right - c->box.left;
                    set_in_column(&line, &c->box);
                    TRY(add(c->box.top, c->used, &line.block_start));
                    TRY(add(line.block_start, input->baseline - input->block_start,
                            &line.baseline));
                    TRY(add(line.block_start, height, &line.block_end));
                    c->used = c->chord_count ? c->box.bottom - c->box.top : c->used + height;
                    ++c->line_count;
                    ++r->view.placed_lines;
                    break;
                }
                advance_column(r, &column, i);
            }
            TRY(put_line(r, &line));
            previous = input->block_end;
        }
        TRY(cut_spacing(r, column, p->outer_end - previous, NULL));
    }
    /* Unvisited finite columns are blank but retain their identities and bounds. */
    for (size_t i = column + (column < r->columns.length); i < r->columns.length; ++i)
    {
        ((litryn_publishing_flow_column *)r->columns.data)[i].first_line = blocks->line_count;
    }
    r->view.overset = r->view.placed_lines != blocks->line_count;
    return litryn_flow_changes_settle(r, NULL);
}

/* Whether a line is a list's marker (its record's hanging_end). */
static bool marker_line(litryn_block_layout_reader *blocks, const litryn_publishing_flow_plan *plan,
                        size_t line)
{
    const size_t pi = litryn_block_layout_paragraph_at(
                          blocks, litryn_block_layout_line_at(blocks, line).paragraph)
                          .input_paragraph;
    return plan_hanging(plan, pi) != 0;
}

/* A line's edge: an object's at its column's top or bottom (its record's setup.anchor). */
static unsigned char line_edge(litryn_block_layout_reader *blocks,
                               const litryn_publishing_flow_plan *plan, size_t line)
{
    const size_t pi = litryn_block_layout_paragraph_at(
                          blocks, litryn_block_layout_line_at(blocks, line).paragraph)
                          .input_paragraph;
    return plan_has(plan, LITRYN_PARAGRAPH_HAS_ANCHORS) ? plan_record(plan, pi)->setup.anchor : 0;
}

static litryn_result place_marker(litryn_publishing_flow_result *r,
                                  litryn_block_layout_reader *blocks,
                                  const litryn_publishing_flow_plan *plan,
                                  const litryn_block_layout_paragraph *p, size_t *column)
{
    size_t next = p->first_line + p->line_count;
    /* The markers of an item opening with a list (LANGUAGE §12) all stand on the line after
     * them, the innermost item's first, after its before-space; an item opening with an object
     * at its column's top or bottom, or a margin note, has its marker on its first line of text. */
    while (p->line_count == 1 && next + 1 < blocks->line_count &&
           (marker_line(blocks, plan, next) || line_edge(blocks, plan, next)))
    {
        ++next;
    }
    if (p->line_count != 1 || next >= blocks->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_flow_position selected = plan->position_at(plan->position_user, next);
    if (selected.column < *column || selected.column > r->columns.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (*column < selected.column)
    {
        advance_column(r, column, p->first_line);
    }
    const size_t i = p->first_line;
    const litryn_block_layout_line input_at = litryn_block_layout_line_at(blocks, i);
    const litryn_block_layout_line *input = &input_at;
    litryn_publishing_flow_line line = {.input_line = i, .column = SIZE_MAX};
    if (*column < r->columns.length)
    {
        litryn_publishing_flow_column *c =
            &((litryn_publishing_flow_column *)r->columns.data)[*column];
        line.column = *column;
        line.required_measure = c->box.right - c->box.left;
        set_in_column(&line, &c->box);
        /* On the baseline of the line it marks, whatever each one's height. */
        const litryn_block_layout_line marked = litryn_block_layout_line_at(blocks, next);
        TRY(add(c->box.top, selected.block_start, &line.baseline));
        TRY(add(line.baseline, marked.baseline - marked.block_start, &line.baseline));
        line.block_start = line.baseline - (input->baseline - input->block_start);
        TRY(add(line.block_start, input->block_end - input->block_start, &line.block_end));
        ++c->line_count;
        ++r->view.placed_lines;
    }
    return put_line(r, &line);
}

/* A cell of the table row being placed: its first placed line, its end, the rows it spans, whether
 * it is quarter-turned (litryn_paragraph_setup.cell_measure) and its alignment. */
typedef struct table_cell
{
    size_t first_line;
    litryn_layout_unit end;
    unsigned row_span;
    bool turned;
    unsigned char align;
} table_cell;

/* A cell spanning rows whose last row is still to close: the rows it still spans (its own row's
 * close counted), its top, end, lines [from, to) and alignment. */
typedef struct table_span
{
    size_t from, to;
    litryn_layout_unit top, end;
    unsigned rows;
    unsigned char align;
} table_span;

/* The table row being placed (litryn_paragraph_setup.cell): its column (the column count in
 * the virtual suffix), its top and the furthest its cells reach there, and its cells (table_cell,
 * `cells` of them), at most one a column. Where the quarter-turned cell being placed has stacked
 * its lines down to, from the row's top; its top inset (its first paragraph's space before) and,
 * once it closes, its end: that inset, its measure and its bottom inset (its last paragraph's
 * space after) below the row's top. Of the table: its cells spanning rows (table_span, `spans` of
 * them), the column and top of its header or footer rows being placed, its header rows' extent
 * once placed (zero none), the part the last row was of, and where each part before a break
 * ended. Its vectors keep their storage from row to row and table to table. */
typedef struct table_row
{
    size_t column, cells;
    litryn_layout_unit top, bottom;
    litryn_vector cell_list;
    litryn_layout_unit turn_used, turn_inset, turn_end;
    size_t spans;
    litryn_vector span_list;
    size_t rows_column;
    litryn_layout_unit rows_top, header;
    unsigned char previous;
    litryn_vector parts; /* Each part before a break: its column and its last row's bottom. */
} table_row;

typedef struct table_part_end
{
    size_t column;
    litryn_layout_unit bottom;
} table_part_end;

static void table_row_destroy(table_row *row)
{
    litryn_vector_destroy(&row->parts);
    litryn_vector_destroy(&row->cell_list);
    litryn_vector_destroy(&row->span_list);
}

static litryn_layout_unit *table_used(litryn_publishing_flow_result *r, size_t column,
                                      litryn_layout_unit *virtual_used)
{
    return column < r->columns.length
               ? &((litryn_publishing_flow_column *)r->columns.data)[column].used
               : virtual_used;
}

/* A paragraph's row's part of its table (its record's setup.row_role). */
static unsigned char plan_role(const litryn_publishing_flow_plan *plan, size_t paragraph,
                               size_t count)
{
    return plan_has(plan, LITRYN_PARAGRAPH_HAS_ROW_ROLES) && paragraph < count
               ? plan_record(plan, paragraph)->setup.row_role
               : LITRYN_PUBLISHING_ROW_BODY;
}

/* The space above the table paragraph opens, or below the one it closes (its record's
 * setup.table_spaces). */
static litryn_layout_unit plan_space(const litryn_publishing_flow_plan *plan, size_t paragraph,
                                     bool below)
{
    return plan_record(plan, paragraph)->setup.table_spaces[below];
}

/* A row opens where the column stands (past a full one); a later cell starts at its top again. A
 * body row after a body row in another column than it continues the table there: from the
 * column's top, below the table's header rows' extent repeated there (LANGUAGE §8). */
static litryn_result table_open(litryn_publishing_flow_result *r, unsigned char cell,
                                unsigned char role, bool opens_group, unsigned row_span,
                                bool turned, litryn_layout_unit space, size_t *column,
                                size_t first_line, litryn_layout_unit *virtual_used, table_row *row)
{
    if (cell & LITRYN_PUBLISHING_TABLE_OPENS)
    {
        row->header = 0;
        row->previous = LITRYN_PUBLISHING_ROW_BODY;
        row->spans = 0;
        litryn_vector_clear(&row->parts);
    }
    if (cell & LITRYN_PUBLISHING_ROW_OPENS)
    {
        const size_t before = row->column;
        if (!column_top(r, column, first_line) && space)
        {
            TRY(cut_spacing(r, *column, space, virtual_used));
            (void)column_top(r, column, first_line); /* Past a column the space filled. */
        }
        if (!(cell & LITRYN_PUBLISHING_TABLE_OPENS) && row->spans && *column != before)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* The rows a cell spans stand in one column. */
        }
        if (!(cell & LITRYN_PUBLISHING_TABLE_OPENS) && role == LITRYN_PUBLISHING_ROW_BODY &&
            row->previous == LITRYN_PUBLISHING_ROW_BODY && opens_group && *column != before &&
            *column < r->columns.length)
        {
            litryn_publishing_flow_column *c =
                &((litryn_publishing_flow_column *)r->columns.data)[*column];
            if (before >= r->columns.length || c->used ||
                (row->header && row->header >= capacity(r, *column)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A part starts at a column's top. */
            }
            const table_part_end ended = {
                before, ((const litryn_publishing_flow_column *)r->columns.data)[before].used};
            TRY(litryn_vector_append(&row->parts, &ended, 1));
            c->used = row->header;
        }
        row->column = *column;
        row->top = row->bottom = *table_used(r, *column, virtual_used);
        row->cells = 0;
        if ((cell & LITRYN_PUBLISHING_TABLE_OPENS) ||
            (role == LITRYN_PUBLISHING_ROW_FOOTER && row->previous != LITRYN_PUBLISHING_ROW_FOOTER))
        {
            row->rows_column = row->column;
            row->rows_top = row->top;
        }
    }
    else if (cell & LITRYN_PUBLISHING_CELL_OPENS)
    {
        if (*column != row->column)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A row stands in one column. */
        }
        *table_used(r, *column, virtual_used) = row->top;
    }
    if (cell & LITRYN_PUBLISHING_CELL_OPENS)
    {
        const table_cell opened = {
            .first_line = r->line_count,
            .end = row->top,
            .row_span = row_span,
            .turned = turned,
            .align = (unsigned char)((cell >> LITRYN_PUBLISHING_CELL_ALIGN_SHIFT) - 1)};
        if (row->cells == row->cell_list.length)
        {
            TRY(litryn_vector_append(&row->cell_list, &opened, 1));
        }
        ((table_cell *)row->cell_list.data)[row->cells++] = opened;
        row->turn_used = row->top;
    }
    return LITRYN_OK;
}

/* A quarter-turned cell's paragraph (litryn_paragraph_setup.cell_measure): from where its
 * cell has stacked to, its whole before-space, then its lines one after another, each measured at
 * the cell's measure less its indents, then its whole after-space, none cut by the column's end.
 * Its lines stand in its row's column (overset with the row in the virtual suffix) and leave the
 * column's used extent as it was: the cell ends its top inset, measure and bottom inset below the
 * row's top (table_row.turn_end). */
static litryn_result place_turned(litryn_publishing_flow_result *r,
                                  litryn_block_layout_reader *blocks,
                                  const litryn_line_compose_view *composed,
                                  const litryn_publishing_flow_plan *plan,
                                  const litryn_block_layout_paragraph *p,
                                  litryn_layout_unit measure, size_t column, table_row *row)
{
    const size_t pi = p->input_paragraph;
    const litryn_paragraph_record *record = plan_record(plan, pi);
    if (column != row->column || !row->cells ||
        !((const table_cell *)row->cell_list.data)[row->cells - 1].turned ||
        plan_hanging(plan, pi) || plan_split(plan, pi).lanes || record->setup.cap.lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_layout_unit indent =
        plan_has(plan, LITRYN_PARAGRAPH_HAS_INDENTS) ? record->setup.indent : 0;
    litryn_layout_unit width;
    TRY(add(measure, indent, &width));
    TRY(add(row->turn_used, p->before, &row->turn_used));
    litryn_layout_unit previous = p->content_start;
    for (size_t n = 0; n < p->line_count; ++n)
    {
        const size_t i = p->first_line + n;
        const litryn_block_layout_line input_at = litryn_block_layout_line_at(blocks, i);
        const litryn_block_layout_line *input = &input_at;
        const litryn_layout_unit height = input->block_end - input->block_start;
        const litryn_publishing_flow_position selected = plan->position_at(plan->position_user, i);
        TRY(add(row->turn_used, input->block_start - previous, &row->turn_used));
        litryn_layout_unit narrowed = indent;
        if (!n && plan_has(plan, LITRYN_PARAGRAPH_HAS_LINE_INDENTS))
        {
            /* Its first indent (LANGUAGE §4), signed, never before the start edge. */
            const litryn_layout_unit first = record->setup.line_indents[0];
            if (!plan_has(plan, LITRYN_PARAGRAPH_HAS_INDENTS) || first > INT64_MAX - narrowed ||
                narrowed + first < 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            narrowed += first;
        }
        if (selected.column != column || selected.lane || selected.block_start != row->turn_used ||
            litryn_line_compose_line_at(composed, i).max_inline_advance !=
                (width > narrowed ? width - narrowed : 1))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_flow_line line = {.input_line = i, .column = SIZE_MAX};
        if (column < r->columns.length)
        {
            litryn_publishing_flow_column *c =
                &((litryn_publishing_flow_column *)r->columns.data)[column];
            line.column = column;
            line.required_measure = litryn_line_compose_line_at(composed, i).max_inline_advance;
            set_in_column(&line, &c->box);
            TRY(add(c->box.top, row->turn_used, &line.block_start));
            TRY(add(line.block_start, input->baseline - input->block_start, &line.baseline));
            TRY(add(line.block_start, height, &line.block_end));
            ++c->line_count;
            ++r->view.placed_lines;
        }
        TRY(put_line(r, &line));
        TRY(add(row->turn_used, height, &row->turn_used));
        previous = input->block_end;
    }
    return add(row->turn_used, p->outer_end - previous, &row->turn_used);
}

/* Line `i` moves down by `shift`, its lane's box with it (a line in no lane keeps its column's). */
static void move_line(litryn_publishing_flow_result *r, const litryn_publishing_flow_column *c,
                      size_t i, litryn_layout_unit shift)
{
    litryn_publishing_flow_line *line = &((litryn_publishing_flow_line *)r->lines.data)[i];
    const bool lane = !line->wrapped && (line->left != c->box.left || line->right != c->box.right ||
                                         line->top != c->box.top || line->bottom != c->box.bottom);
    line->block_start += shift;
    line->baseline += shift;
    line->block_end += shift;
    if (lane)
    {
        line->top += shift;
        line->bottom += shift;
    }
}

/* A cell ends where its paragraphs end; a row at its tallest cell or least height, and then its
 * cells take their alignment within it. The last header row learns their extent, from the first's
 * top; the last footer row theirs, which every part before a break holds below its last row. */
static litryn_result table_close(litryn_publishing_flow_result *r, unsigned char cell,
                                 unsigned char role, bool last_of_role, litryn_layout_unit least,
                                 size_t column, litryn_layout_unit *virtual_used, table_row *row)
{
    if (!(cell & (LITRYN_PUBLISHING_CELL_CLOSES | LITRYN_PUBLISHING_ROW_CLOSES)))
    {
        return LITRYN_OK;
    }
    if (column != row->column || !row->cells)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit *used = table_used(r, column, virtual_used);
    if (cell & LITRYN_PUBLISHING_CELL_CLOSES)
    {
        table_cell *closed = (table_cell *)row->cell_list.data + row->cells - 1;
        /* A quarter-turned cell's end is its own (place_turned leaves the column's used extent at
         * the row's top). */
        closed->end = closed->turned ? row->turn_end : *used;
        if (closed->row_span > 1)
        {
            /* A cell spanning rows ends the last one it spans, no higher than itself. */
            const table_span span = {.rows = closed->row_span,
                                     .top = row->top,
                                     .end = closed->end,
                                     .from = closed->first_line,
                                     .to = r->line_count,
                                     .align = closed->align};
            if (row->spans == row->span_list.length)
            {
                TRY(litryn_vector_append(&row->span_list, &span, 1));
            }
            ((table_span *)row->span_list.data)[row->spans++] = span;
        }
        else
        {
            row->bottom = closed->end > row->bottom ? closed->end : row->bottom;
        }
    }
    if (!(cell & LITRYN_PUBLISHING_ROW_CLOSES))
    {
        return LITRYN_OK;
    }
    litryn_layout_unit bottom = row->bottom;
    table_span *spans = row->span_list.data;
    for (size_t s = 0; s < row->spans; ++s)
    {
        if (spans[s].rows == 1)
        {
            bottom = spans[s].end > bottom ? spans[s].end : bottom;
        }
    }
    if (least)
    {
        litryn_layout_unit lowest;
        TRY(add(row->top, least, &lowest));
        bottom = lowest > bottom ? lowest : bottom;
    }
    if (column < r->columns.length)
    {
        const litryn_publishing_flow_column *c =
            &((const litryn_publishing_flow_column *)r->columns.data)[column];
        if (bottom > c->box.bottom - c->box.top)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* The optimizer moves a row that does not fit.
                                                   */
        }
        const column_foot foot = {column, bottom};
        const size_t feet = r->row_feet.length;
        if (feet && ((column_foot *)r->row_feet.data)[feet - 1].column == column)
        {
            ((column_foot *)r->row_feet.data)[feet - 1] = foot;
        }
        else
        {
            TRY(litryn_vector_append(&r->row_feet, &foot, 1));
        }
    }
    *used = bottom;
    const litryn_publishing_flow_column *columns = r->columns.data;
    const litryn_publishing_flow_line *lines = r->lines.data;
    /* Spanning cells whose last row this is take their alignment within the rows they span. */
    for (size_t s = 0; s < row->spans;)
    {
        if (--spans[s].rows)
        {
            ++s;
            continue;
        }
        const litryn_layout_unit room = bottom - spans[s].end;
        const litryn_layout_unit shift = spans[s].align == 2   ? room
                                         : spans[s].align == 1 ? room / 2
                                                               : 0;
        for (size_t i = spans[s].from; shift && i < spans[s].to; ++i)
        {
            if (lines[i].column != SIZE_MAX)
            {
                move_line(r, &columns[lines[i].column], i, shift);
            }
        }
        spans[s] = spans[--row->spans];
    }
    const table_cell *cells = row->cell_list.data;
    for (size_t k = 0; k < row->cells; ++k)
    {
        if (cells[k].row_span > 1)
        {
            continue; /* Aligned within its rows when the last closes. */
        }
        const litryn_layout_unit room = bottom - cells[k].end;
        if (room < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_layout_unit shift = cells[k].align == 2   ? room
                                         : cells[k].align == 1 ? room / 2
                                                               : 0;
        const size_t end = k + 1 < row->cells ? cells[k + 1].first_line : r->line_count;
        for (size_t i = cells[k].first_line; shift && i < end; ++i)
        {
            if (lines[i].column != SIZE_MAX)
            {
                move_line(r, &columns[lines[i].column], i, shift);
            }
        }
    }
    row->previous = role;
    if (role != LITRYN_PUBLISHING_ROW_BODY && last_of_role)
    {
        if (column != row->rows_column)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Header or footer rows stand in one column. */
        }
        const litryn_layout_unit extent = bottom - row->rows_top;
        if (role == LITRYN_PUBLISHING_ROW_HEADER)
        {
            row->header = extent;
            return LITRYN_OK;
        }
        const table_part_end *ends = row->parts.data;
        for (size_t k = 0; k < row->parts.length; ++k)
        {
            if (extent > capacity(r, ends[k].column) - ends[k].bottom)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* No room for the repeated footer. */
            }
            column_foot *foot = row_foot(r, ends[k].column);
            if (!foot)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            foot->end = ends[k].bottom + extent;
        }
    }
    return LITRYN_OK;
}

/* Whether a column begins a page of the side a side break (4 left, 5 right) asks for, or any
 * page for a page break (LANGUAGE §7). */
static bool opens_side(const litryn_publishing_flow_result *r, size_t column, unsigned transition)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    if (column && cs[column].box.page == cs[column - 1].box.page)
    {
        return false;
    }
    return transition == 3 ||
           cs[column].box.side ==
               (transition == 4 ? LITRYN_PUBLISHING_SIDE_LEFT : LITRYN_PUBLISHING_SIDE_RIGHT);
}

/* A break the position already satisfies does nothing (LANGUAGE §7): nothing is set yet in
 * this column, and it begins the frame or page the break asks for, of its side for a side break.
 * The optimizer decides the same from its cursor and region starts. */
static bool break_satisfied(const litryn_publishing_flow_result *r, size_t column,
                            unsigned transition)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    if (cs[column].used || cs[column].line_count)
    {
        return false;
    }
    if (transition >= 3)
    {
        return opens_side(r, column, transition);
    }
    return transition == 1 || column == 0 ||
           (transition == 2 && cs[column].box.frame != cs[column - 1].box.frame);
}

/* Whether two columns are of one band: one frame's, at one top (with spans, bands of columns stand
 * one below another in a frame). */
static bool same_band(const litryn_publishing_flow_column *a,
                      const litryn_publishing_flow_column *b)
{
    return a->box.frame == b->box.frame && a->box.top == b->box.top;
}

/* With spans, the columns a region holding a paragraph's lines spans: its span, at most all the
 * frame's columns, or one. */
static size_t span_class(const litryn_publishing_flow_result *r,
                         const litryn_publishing_flow_plan *plan, size_t paragraph, size_t column)
{
    const unsigned span = plan_has(plan, LITRYN_PARAGRAPH_HAS_SPANS)
                              ? plan_record(plan, paragraph)->setup.span_columns
                              : 0;
    const size_t frame_columns = ((const column_frame *)r->column_frames.data)[column].columns;
    return span > 1 && frame_columns > 1 ? (span < frame_columns ? span : frame_columns) : 1;
}

/* The baseline grid (litryn_paragraph_setup.grid_align): where input line `i`, line `n` of
 * paragraph `pi`, stands from `used` in column `column`; `used` unless the line is aligned. */
static litryn_result grid_top(const litryn_publishing_flow_result *r, grid g,
                              litryn_block_layout_reader *blocks,
                              const litryn_publishing_flow_plan *plan, size_t pi, size_t n,
                              size_t i, size_t column, litryn_layout_unit used,
                              litryn_layout_unit *out)
{
    const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(blocks, pi);
    const litryn_block_layout_paragraph *p = &p_at;
    const litryn_layout_unit above = litryn_block_layout_line_at(blocks, i).baseline -
                                     litryn_block_layout_line_at(blocks, i).block_start;
    *out = used;
    const litryn_paragraph_record *record = plan_record(plan, p->input_paragraph);
    if (column >= r->columns.length || above <= 0 || plan_record(plan, pi)->setup.cell ||
        (n && n < record->setup.cap.lines))
    {
        return LITRYN_OK;
    }
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    /* A column's first line by its frame's first baseline (its record's setup.first_metrics), as
     * the optimizer stands it (litryn_paragraph_flow.first_kinds). */
    litryn_layout_unit stand = above;
    const column_frame *frame = &((const column_frame *)r->column_frames.data)[column];
    const bool top =
        frame->columns && !used && !c->region.top && !c->area_of && !plan_split(plan, pi).lanes &&
        !(plan_has(plan, LITRYN_PARAGRAPH_HAS_ANCHORS) && plan_record(plan, pi)->setup.anchor);
    const bool by_metrics =
        top && frame->first_baseline && plan_has(plan, LITRYN_PARAGRAPH_HAS_FIRST_METRICS);
    const bool by_leading =
        by_metrics && frame->first_baseline == LITRYN_PUBLISHING_BASELINE_LEADING;
    const bool by_ascent = top && !frame->first_baseline && !frame->along &&
                           plan_has(plan, LITRYN_PARAGRAPH_HAS_FIRST_FLOORS) &&
                           record->setup.first_floor >= 0;
    if (by_leading || by_ascent)
    {
        litryn_line_geometry_view geometry;
        TRY(litryn_line_geometry_get(blocks->geometry, &geometry));
        litryn_line_geometry_reader reader = {.view = &geometry};
        const litryn_line_geometry_line line = litryn_line_geometry_line_at(
            &reader, litryn_block_layout_line_at(blocks, i).input_line);
        /* Ascent: its own extra leading dropped (its record's setup.first_floor), never standing
         * lower. */
        const litryn_layout_unit floor = record->setup.first_floor;
        const litryn_layout_unit least = line.content_ascent > floor ? line.content_ascent : floor;
        stand = by_leading ? line.strut_above + line.strut_below : least < above ? least : above;
    }
    else if (by_metrics)
    {
        stand = frame->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH
                    ? frame->first_length
                    : record->setup.first_metrics[frame->first_baseline - 1];
    }
    if (g.increment && plan_has(plan, LITRYN_PARAGRAPH_HAS_GRID) &&
        plan_record(plan, pi)->setup.grid_align)
    {
        TRY(litryn_layout_grid_place(g.increment, g.start, g.tolerance, c->region.top, used, stand,
                                     out));
    }
    *out += stand - above;
    return LITRYN_OK;
}

/* Whether a line may stand above column `column`'s top: its first, by a first baseline; the others
 * of a row beside a wrap stand by that one. */
static bool first_risen(const litryn_publishing_flow_result *r,
                        const litryn_publishing_flow_plan *plan, size_t column)
{
    if (column >= r->columns.length)
    {
        return false;
    }
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    const column_frame *frame = &((const column_frame *)r->column_frames.data)[column];
    return frame->columns &&
           (frame->first_baseline || plan_has(plan, LITRYN_PARAGRAPH_HAS_FIRST_FLOORS)) &&
           !c->used && !c->area_of;
}

/* Text on both sides: the row a paragraph's line opened in its first
 * stretch, in column `column`, whose stretch `next` the paragraph's next line may take at the
 * row's baseline; `next` zero when none is open. */
typedef struct place_row
{
    size_t column, next;
    litryn_layout_unit top, above, below;
} place_row;

/* What placing a story's paragraphs with a plan shares between their runs (place_run). */
typedef struct placing
{
    litryn_publishing_flow_result *r;
    litryn_block_layout_reader *blocks;
    const litryn_line_compose_view *composed;
    const litryn_publishing_flow_plan *plan;
    table_row *row;
    litryn_layout_unit *walked; /* With objects at a column's edge, each line's place. */
    grid g;
    /* With footnotes the text is placed in the thread's columns, then the bodies, from this
     * paragraph on, in the areas (litryn_publishing_flow_plan.areas). */
    size_t notes_from, thread;
    flow_cursor here;     /* Where the next paragraph starts. */
    size_t marker_column; /* Where the marker before it stands, SIZE_MAX for none. */
    bool marker_top;
} placing;

/* The paragraphs [from, end) are placed one by one, their lines from `first_line` to `end_line`.
 * Footnotes may go on in one paragraph after an area that stands. */
static litryn_result placed_run(litryn_publishing_flow_result *r, size_t from, size_t end,
                                size_t first_line, size_t end_line)
{
    const litryn_publishing_flow_run run = {from, end, first_line, end_line};
    const litryn_publishing_flow_run *runs = r->placed.data;
    const size_t count = r->placed.length;
    if (from == end)
    {
        return LITRYN_OK;
    }
    r->view.placed_paragraphs += end - from - (count && runs[count - 1].end > from);
    return litryn_vector_append(&r->placed, &run, 1);
}

/* Whether every line within [from, to) of a column has all of its width: no wrap meets the band and
 * no shape narrows it, so none does a part of it. */
static litryn_result band_whole(litryn_publishing_flow_result *r, size_t column,
                                litryn_layout_unit from, litryn_layout_unit to, bool *whole)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    wrap_room room = PLACE_WRAP_NONE;
    litryn_layout_unit stretches[2 * LITRYN_PUBLISHING_STRETCHES];
    litryn_layout_unit below = 0;
    size_t count = 0;
    TRY(litryn_flow_wrap_room(r, column, from, to - from, &room, stretches, &count, &below));
    *whole = room == PLACE_WRAP_NONE || (room == PLACE_WRAP_ROOM && count == 1 && !stretches[0] &&
                                         stretches[1] == c->box.right - c->box.left);
    return LITRYN_OK;
}

/* Paragraphs [pi, *end) of the text, at most to `limit`, where composition moved them together from
 * here inside one column that holds them: checked once, against the column. *end is `pi` for one to
 * be placed. */
static litryn_result place_moved(placing *s, size_t pi, size_t limit, size_t *end)
{
    litryn_publishing_flow_result *r = s->r;
    const litryn_publishing_flow_plan *plan = s->plan;
    flow_cursor *here = &s->here;
    *end = pi;
    litryn_publishing_flow_carry carry = plan->carried_at(plan->position_user, pi, limit);
    /* The markers it ends in stand with the line after them. */
    size_t held = carry.end;
    while (held > pi && held <= limit && plan_hanging(plan, held - 1))
    {
        --held;
    }
    carry = held > pi && held < carry.end ? plan->carried_at(plan->position_user, pi, held) : carry;
    if (held <= pi || carry.end != held || held > limit || carry.column > r->columns.length ||
        carry.column < here->column || (carry.column > here->column && carry.from) ||
        carry.to < carry.from)
    {
        return LITRYN_OK;
    }
    const size_t first = lines_to(s->blocks, pi);
    const size_t lines = lines_to(s->blocks, held) - first;
    const bool suffix = carry.column == r->columns.length;
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_layout_unit used =
        here->column == carry.column ? (suffix ? here->virtual_used : cs[carry.column].used) : 0;
    if (used != carry.from || (!suffix && carry.to > capacity(r, carry.column)))
    {
        return LITRYN_OK;
    }
    bool whole = true;
    TRY(suffix ? LITRYN_OK : band_whole(r, carry.column, carry.from, carry.to, &whole));
    if (!whole)
    {
        return LITRYN_OK;
    }
    while (here->column < carry.column)
    {
        advance_column(r, &here->column, first);
    }
    if (suffix)
    {
        here->virtual_used = carry.to;
    }
    else
    {
        cs[carry.column].used = carry.to;
        cs[carry.column].line_count += lines;
        r->view.placed_lines += lines;
    }
    r->line_count += lines;
    ++r->view.moved_runs;
    *end = held;
    return LITRYN_OK;
}

/* Places the paragraphs [start, end) one by one from where placing stands: their lines from
 * `first_line` to `end_line`, which cut only a footnote's paragraph, where an area begins or ends,
 * so between two of its lines. */
static litryn_result place_run(placing *s, size_t start, size_t end, size_t first_line,
                               size_t end_line)
{
    litryn_publishing_flow_result *r = s->r;
    litryn_block_layout_reader *blocks = s->blocks;
    const litryn_line_compose_view *composed = s->composed;
    const litryn_publishing_flow_plan *plan = s->plan;
    table_row *row = s->row;
    litryn_layout_unit *walked = s->walked;
    const grid g = s->g;
    const size_t thread = s->thread;
    size_t column = s->here.column;
    litryn_layout_unit virtual_used = s->here.virtual_used;
    size_t marker_column = s->marker_column;
    bool marker_top = s->marker_top;
    for (size_t pi = start; pi < end; ++pi)
    {
        const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(blocks, pi);
        const litryn_block_layout_paragraph *p = &p_at;
        const bool note = pi >= s->notes_from; /* A body is set with no spacing, break or floor. */
        const size_t n0 = first_line > p->first_line ? first_line - p->first_line : 0;
        const size_t n1 =
            end_line - p->first_line < p->line_count ? end_line - p->first_line : p->line_count;
        size_t cap_joined = 0;
        litryn_layout_unit cap_missing = 0;
        if (note)
        {
            TRY(note_cap(plan, p, &cap_joined, &cap_missing));
        }
        if (note &&
            (p->before || p->outer_end - p->content_end != cap_missing ||
             plan_record(plan, pi)->setup.break_before ||
             (plan->start_region_count && plan->start_region_at(plan->start_region_user, pi)) ||
             plan_record(plan, pi)->setup.cell ||
             (plan_has(plan, LITRYN_PARAGRAPH_HAS_SPANS) &&
              plan_record(plan, pi)->setup.span_columns > 1)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A paragraph of another span class closes the band holding the cursor: it goes on in
         * the next band, whose top is no column top for a span (litryn_publishing_flow_plan). A
         * footnote's body is set in its areas, in no band. */
        if (!note && plan->region_count && column < r->columns.length &&
            ((const litryn_publishing_flow_column *)r->columns.data)[column].region.columns !=
                span_class(r, plan, p->input_paragraph, column))
        {
            const litryn_publishing_flow_column *cs = r->columns.data;
            const size_t from = column;
            do
            {
                advance_column(r, &column, p->first_line);
            } while (column < r->columns.length && same_band(&cs[column], &cs[from]));
        }
        const litryn_paragraph_record *record = plan_record(plan, pi);
        const unsigned transition = record->setup.break_before;
        if (transition && column < r->columns.length && !break_satisfied(r, column, transition))
        {
            const litryn_publishing_flow_column *columns_ = r->columns.data;
            const litryn_publishing_column_box origin = columns_[column].box;
            do
            {
                advance_column(r, &column, p->first_line);
            } while (column < r->columns.length &&
                     ((transition == 2 && columns_[column].box.frame == origin.frame) ||
                      (transition >= 3 && (columns_[column].box.page == origin.page ||
                                           !opens_side(r, column, transition)))));
        }
        /* The preceding paragraph's after-space has already been consumed.
         * Apply this paragraph's break before its own before-space, including
         * zero-line paragraphs. Combining the two spaces loses that boundary. */
        const size_t floor =
            plan->start_region_count ? plan->start_region_at(plan->start_region_user, pi) : 0;
        if (floor > r->columns.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (floor > column && transition > 1 && floor < r->columns.length)
        {
            const litryn_publishing_flow_column *cs = r->columns.data;
            if ((transition == 2 && cs[floor].box.frame == cs[floor - 1].box.frame) ||
                (transition >= 3 && !opens_side(r, floor, transition)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        while (column < floor)
        {
            advance_column(r, &column, p->first_line);
        }
        const unsigned char cell = record->setup.cell;
        if (r->follows && cell)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A row moves its cells' lines. */
        }
        const litryn_layout_unit turn_measure = cell ? record->setup.cell_measure : 0;
        if (turn_measure < 0 || (turn_measure && !cell))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (cell)
        {
            TRY(table_open(r, cell, plan_role(plan, pi, blocks->paragraph_count),
                           !pi || !plan_record(plan, pi - 1)->frame_keep.with_next,
                           record->setup.row_span, turn_measure != 0,
                           (cell & LITRYN_PUBLISHING_TABLE_OPENS) ? plan_space(plan, pi, false) : 0,
                           &column, p->first_line, &virtual_used, row));
        }
        if (turn_measure)
        {
            if (cell & LITRYN_PUBLISHING_CELL_OPENS)
            {
                row->turn_inset = p->before;
            }
            TRY(place_turned(r, blocks, composed, plan, p, turn_measure, column, row));
            if (cell & LITRYN_PUBLISHING_CELL_CLOSES)
            {
                TRY(add(row->top, row->turn_inset, &row->turn_end));
                TRY(add(row->turn_end, turn_measure, &row->turn_end));
                TRY(add(row->turn_end, p->after, &row->turn_end));
            }
            TRY(table_close(r, cell, plan_role(plan, pi, blocks->paragraph_count),
                            (cell & LITRYN_PUBLISHING_TABLE_CLOSES) ||
                                plan_role(plan, pi + 1, blocks->paragraph_count) !=
                                    plan_role(plan, pi, blocks->paragraph_count),
                            record->setup.row_height, column, &virtual_used, row));
            TRY(cut_spacing(
                r, column, (cell & LITRYN_PUBLISHING_TABLE_CLOSES) ? plan_space(plan, pi, true) : 0,
                &virtual_used));
            continue;
        }
        const litryn_paragraph_record *input_record = plan_record(plan, p->input_paragraph);
        const bool hanging = plan_hanging(plan, p->input_paragraph) != 0;
        const litryn_publishing_flow_split split = plan_split(plan, p->input_paragraph);
        const litryn_layout_unit lane_width =
            split.lanes ? litryn_publishing_lane_width(r->narrowest, split) : 0;
        /* Lanes have a width, in a table's cell its content's; a list's marker is never split. */
        if (split.lanes && (!lane_width || hanging || !cell != !split.width || split.left < 0 ||
                            input_record->setup.cap.lines))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        lane_part part = {.column = SIZE_MAX};
        if (hanging)
        {
            /* A marker takes no extent and stands on the next line's baseline, in that line's
             * column. Its item's before-space starts where that line would, before it moves
             * on. */
            marker_top = column_top(r, &column, p->first_line);
            marker_column = column;
            TRY(place_marker(r, blocks, plan, p, &column));
            continue;
        }
        const litryn_layout_unit indent =
            plan_has(plan, LITRYN_PARAGRAPH_HAS_INDENTS) ? input_record->setup.indent : 0;
        /* A column's top drops the before-space but its kept part, unless an explicit page
         * break precedes it or it is the first column of a story opening its page
         * (LANGUAGE §7). */
        const bool after_marker =
            marker_column != SIZE_MAX && !transition && floor <= marker_column;
        const bool top = after_marker ? marker_top : column_top(r, &column, p->first_line);
        const size_t spaced = after_marker ? marker_column : column;
        marker_column = SIZE_MAX;
        litryn_layout_unit before = p->before;
        if (record->setup.kept_before > before)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A top keeps no more than it has. */
        }
        if (top && transition < 3 && !(plan->opens_page && spaced == 0))
        {
            before = record->setup.kept_before;
        }
        TRY(cut_spacing(r, spaced, before, &virtual_used));
        litryn_layout_unit previous =
            n0 ? litryn_block_layout_line_at(blocks, first_line - 1).block_end : p->content_start;
        place_row stretch_row = {0}; /* Rows close with their paragraph. */
        for (size_t n = n0; n < n1; ++n)
        {
            const size_t i = p->first_line + n;
            const litryn_block_layout_line input_at = litryn_block_layout_line_at(blocks, i);
            const litryn_block_layout_line *input = &input_at;
            const litryn_layout_unit height = input->block_end - input->block_start;
            const litryn_publishing_flow_position selected =
                plan->position_at(plan->position_user, i);
            const litryn_layout_unit remainder =
                consume_spacing(r, &column, input->block_start - previous, i);
            TRY(add(virtual_used, remainder, &virtual_used));
            const bool risen =
                stretch_row.next && stretch_row.column == selected.column && stretch_row.top < 0;
            if (selected.column < column || selected.column > r->columns.length ||
                (selected.block_start < 0 && !risen && !first_risen(r, plan, selected.column)) ||
                (selected.column < r->columns.length && (selected.column >= thread) != note))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Text in the thread, notes in areas. */
            }
            while (column < selected.column)
            {
                advance_column(r, &column, i);
            }
            /* With spans, a line stands in a region of its paragraph's span: all the frame's
             * columns when it has fewer. */
            if (!note && plan->region_count && column < r->columns.length)
            {
                const litryn_publishing_flow_column *c =
                    &((const litryn_publishing_flow_column *)r->columns.data)[column];
                if (c->region.columns != span_class(r, plan, p->input_paragraph, column))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            litryn_publishing_flow_line line = {.input_line = i, .column = SIZE_MAX};
            if (split.lanes && column != part.column)
            {
                TRY(close_part(r, &part));
            }
            /* A drop cap narrows its lines after the first (setup.cap). */
            litryn_layout_unit narrowed = indent;
            if (n && n < input_record->setup.cap.lines)
            {
                TRY(add(narrowed, input_record->setup.cap.width, &narrowed));
            }
            if (!n && plan_has(plan, LITRYN_PARAGRAPH_HAS_LINE_INDENTS))
            {
                /* Its first indent (LANGUAGE §4), signed, never before the start edge. */
                const litryn_layout_unit first = input_record->setup.line_indents[0];
                if (!plan_has(plan, LITRYN_PARAGRAPH_HAS_INDENTS) || first > INT64_MAX - narrowed ||
                    narrowed + first < 0)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                narrowed += first;
            }
            if (column == r->columns.length)
            {
                if (selected.block_start != virtual_used || selected.lane)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                TRY(add(virtual_used, height, &virtual_used));
            }
            else if (split.lanes)
            {
                litryn_publishing_flow_column *c =
                    &((litryn_publishing_flow_column *)r->columns.data)[column];
                if (part.column == SIZE_MAX)
                {
                    /* A part starts in its first lane where the column has reached, on the
                     * baseline grid where its first line's baseline meets a grid line. */
                    litryn_layout_unit band;
                    TRY(grid_top(r, g, blocks, plan, pi, n, i, column, c->used, &band));
                    part = (lane_part){
                        .column = column, .first = r->line_count, .top = band, .bottom = band};
                    if (selected.lane || c->used == capacity(r, column))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
                else if (selected.lane == part.lane + 1)
                {
                    part.lane = selected.lane;
                    part.used = 0;
                }
                litryn_layout_unit at;
                TRY(add(part.top, part.used, &at));
                if (selected.lane != part.lane || selected.lane >= split.lanes ||
                    selected.block_start != at || height > capacity(r, column) - at ||
                    litryn_line_compose_line_at(composed, i).max_inline_advance !=
                        (lane_width > narrowed ? lane_width - narrowed : 1))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                /* Lanes from their area's left, or from its right for a right-to-left
                 * paragraph, a width and a gutter apart: within the column, which is no
                 * narrower than the thread's narrowest, or within its cell's content. */
                const litryn_layout_unit step =
                    (lane_width + split.gutter) * (litryn_layout_unit)part.lane;
                litryn_layout_unit area_left = c->box.left;
                litryn_layout_unit area_right = c->box.right;
                if (split.width)
                {
                    TRY(add(c->box.left, split.left, &area_left));
                    TRY(add(area_left, split.width, &area_right));
                    if (area_right > c->box.right)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
                line.column = column;
                line.lane = part.lane;
                line.required_measure = litryn_line_compose_line_at(composed, i).max_inline_advance;
                line.left = split.from_right ? area_right - lane_width - step : area_left + step;
                line.right = line.left + lane_width;
                TRY(add(c->box.top, at, &line.block_start));
                TRY(add(line.block_start, input->baseline - input->block_start, &line.baseline));
                TRY(add(line.block_start, height, &line.block_end));
                part.used += height;
                part.bottom = at + height > part.bottom ? at + height : part.bottom;
                ++c->line_count;
                ++r->view.placed_lines;
            }
            else
            {
                litryn_publishing_flow_column *c =
                    &((litryn_publishing_flow_column *)r->columns.data)[column];
                const litryn_layout_unit above = input->baseline - input->block_start;
                const litryn_layout_unit full_width = c->box.right - c->box.left;
                /* A row's next stretch (text on both sides), at the row's baseline, when the line's
                 * extents are within the row's; else it goes on below the stretch_row. */
                litryn_layout_unit at = c->used;
                litryn_layout_unit from = 0;
                litryn_layout_unit to = full_width;
                bool seated = false;
                size_t stretch_count = 0;
                wrap_room wrap = PLACE_WRAP_NONE;
                litryn_layout_unit stretches[2 * LITRYN_PUBLISHING_STRETCHES];
                if (stretch_row.next && stretch_row.column == column &&
                    above <= stretch_row.above && height - above <= stretch_row.below)
                {
                    litryn_layout_unit below = 0;
                    TRY(litryn_flow_wrap_room(r, column, stretch_row.top,
                                              stretch_row.above + stretch_row.below, &wrap,
                                              stretches, &stretch_count, &below));
                    if (wrap == PLACE_WRAP_ROOM && stretch_row.next < stretch_count &&
                        stretches[2 * stretch_row.next + 1] - stretches[2 * stretch_row.next] -
                                narrowed >=
                            1)
                    {
                        seated = true;
                        at = stretch_row.top + stretch_row.above - above;
                        from = stretches[2 * stretch_row.next];
                        to = stretches[2 * stretch_row.next + 1];
                    }
                }
                if (!seated)
                {
                    stretch_row.next = 0;
                    /* On the baseline grid, where its baseline meets a grid line. */
                    const bool full = c->used == capacity(r, column);
                    litryn_layout_unit snapped;
                    TRY(grid_top(r, g, blocks, plan, pi, n, i, column, c->used, &snapped));
                    c->used = full ? c->used : snapped;
                    /* Beside a text wrap: down past what meets it where it has no room; a
                     * jump-column block meeting it here is the plan's error.
                     */
                    wrap = PLACE_WRAP_NONE;
                    stretch_count = 0;
                    for (unsigned moved = 0; !full; ++moved)
                    {
                        litryn_layout_unit below = 0;
                        TRY(litryn_flow_wrap_room(r, column, c->used, height, &wrap, stretches,
                                                  &stretch_count, &below));
                        if (wrap == PLACE_WRAP_ROOM && stretches[1] - stretches[0] - narrowed < 1)
                        {
                            wrap = PLACE_WRAP_DOWN;
                        }
                        if (wrap != PLACE_WRAP_DOWN || c->used == capacity(r, column) ||
                            (moved > 64 && !c->outline_count && !c->wrap_count))
                        {
                            break;
                        }
                        c->used = below < capacity(r, column) ? below : capacity(r, column);
                    }
                    at = c->used;
                    if (wrap == PLACE_WRAP_ROOM)
                    {
                        from = stretches[0];
                        to = stretches[1];
                    }
                }
                const litryn_layout_unit width = to - from;
                /* With objects at a column's edge, the place is checked once they move: the walk's
                 * place is kept for it. */
                if (walked)
                {
                    walked[i] = at;
                }
                if ((selected.block_start != at && !walked) || selected.lane ||
                    wrap == PLACE_WRAP_DOWN || wrap == PLACE_WRAP_NEXT ||
                    height > capacity(r, column) - at ||
                    litryn_line_compose_line_at(composed, i).max_inline_advance !=
                        (width > narrowed ? width - narrowed : 1) ||
                    (!seated && c->used == capacity(r, column)))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                line.column = column;
                line.required_measure = litryn_line_compose_line_at(composed, i).max_inline_advance;
                set_in_column(&line, &c->box);
                if (width != full_width)
                {
                    line.left = c->box.left + from;
                    line.right = c->box.left + to;
                    line.wrapped = true;
                }
                /* A path frame holds one line, at its top. */
                if (c->chord_count && (c->used || walked))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                TRY(add(c->box.top, at, &line.block_start));
                TRY(add(line.block_start, input->baseline - input->block_start, &line.baseline));
                TRY(add(line.block_start, height, &line.block_end));
                if (seated)
                {
                    stretch_row.next =
                        stretch_row.next + 1 < stretch_count ? stretch_row.next + 1 : 0;
                }
                else
                {
                    stretch_row = stretch_count > 1 ? (place_row){.column = column,
                                                                  .next = 1,
                                                                  .top = at,
                                                                  .above = above,
                                                                  .below = height - above}
                                                    : (place_row){0};
                    c->used = c->chord_count ? capacity(r, column) : c->used + height;
                }
                ++c->line_count;
                ++r->view.placed_lines;
            }
            TRY(put_line(r, &line));
            previous = input->block_end;
        }
        TRY(close_part(r, &part));
        if (n1 < p->line_count)
        {
            continue; /* It goes on in an area that stands. */
        }
        /* A note's drop cap is placed whole: the lines it lacks fit in its area. */
        if (note && cap_missing && column < r->columns.length &&
            cap_missing > capacity(r, column) -
                              ((const litryn_publishing_flow_column *)r->columns.data)[column].used)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(cut_spacing(r, column, p->outer_end - previous, &virtual_used));
        if (cell)
        {
            const unsigned char role = plan_role(plan, pi, blocks->paragraph_count);
            TRY(table_close(r, cell, role,
                            (cell & LITRYN_PUBLISHING_TABLE_CLOSES) ||
                                plan_role(plan, pi + 1, blocks->paragraph_count) != role,
                            record->setup.row_height, column, &virtual_used, row));
            TRY(cut_spacing(
                r, column, (cell & LITRYN_PUBLISHING_TABLE_CLOSES) ? plan_space(plan, pi, true) : 0,
                &virtual_used));
        }
    }
    s->here = (flow_cursor){.column = column, .virtual_used = virtual_used};
    s->marker_column = marker_column;
    s->marker_top = marker_top;
    return LITRYN_OK;
}

/* The text, its paragraphs before the footnotes'. With the last flow, what stands is taken from it,
 * what composition moved together is checked at once, and the others are placed. */
static litryn_result place_text(placing *s, flow_take *t)
{
    litryn_publishing_flow_result *r = s->r;
    if (!t)
    {
        litryn_flow_columns_changed(r, 0, s->thread);
        TRY(place_run(s, 0, s->notes_from, 0, SIZE_MAX));
        return placed_run(r, 0, s->notes_from, 0, r->line_count);
    }
    size_t run = 0; /* The first of the paragraphs placed one by one up to here, and its line. */
    size_t run_line = 0;
    size_t from = SIZE_MAX; /* The first column that holds text placed since the last taken. */
    for (size_t pi = 0; pi < s->notes_from;)
    {
        const size_t column = s->here.column;
        const size_t line = r->line_count;
        size_t end = pi;
        bool taken = false;
        if (s->marker_column == SIZE_MAX)
        {
            size_t limit = pi;
            TRY(litryn_flow_take_text(r, t, s->blocks, pi, &s->here, &end, &limit));
            taken = end > pi;
            TRY(taken || limit == pi ? LITRYN_OK : place_moved(s, pi, limit, &end));
        }
        if (end > pi)
        {
            TRY(placed_run(r, run, pi, run_line, line));
            run = end;
            run_line = r->line_count;
        }
        else
        {
            end = pi + 1;
            TRY(place_run(s, pi, end, 0, SIZE_MAX));
        }
        from = !taken && column < from ? column : from;
        if (taken)
        {
            litryn_flow_columns_changed(r, from, column + 1);
            from = SIZE_MAX;
        }
        pi = end;
    }
    litryn_flow_columns_changed(r, from, s->here.column + 1);
    return placed_run(r, run, s->notes_from, run_line, r->line_count);
}

/* The footnotes' lines from here to line `end`, placed one by one. */
static litryn_result place_note_lines(placing *s, size_t end)
{
    const size_t first = s->r->line_count;
    if (first == end)
    {
        return LITRYN_OK;
    }
    const size_t from = litryn_block_layout_line_at(s->blocks, first).paragraph;
    const size_t past = litryn_block_layout_line_at(s->blocks, end - 1).paragraph + 1;
    TRY(place_run(s, from, past, first, end));
    return s->r->line_count == end ? placed_run(s->r, from, past, first, end)
                                   : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The plan's areas [first, end) with their lines, which follow those before them. */
static litryn_result place_areas(placing *s, size_t first, size_t end)
{
    if (first == end)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_flow_area *last = &s->plan->areas[end - 1];
    s->here = (flow_cursor){.column = s->thread + first};
    ((litryn_publishing_flow_column *)s->r->columns.data)[s->here.column].first_line =
        s->r->line_count;
    TRY(place_note_lines(s, last->first_line + last->line_count));
    return s->here.column == s->thread + end - 1 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The footnotes' bodies, through the areas, past the thread's columns, or in the virtual suffix
 * when the text is there. With the last flow, each area that stands is taken from it, the lines no
 * area holds too, and the others are placed. */
static litryn_result place_notes(placing *s, flow_take *t)
{
    litryn_publishing_flow_result *r = s->r;
    const litryn_publishing_flow_plan *plan = s->plan;
    const size_t lines = s->blocks->line_count;
    if (s->notes_from == s->blocks->paragraph_count)
    {
        return LITRYN_OK;
    }
    r->text_columns = SIZE_MAX;
    while (s->here.column < s->thread)
    {
        advance_column(r, &s->here.column, r->line_count);
    }
    if (r->line_count != plan->note_at(plan->note_user, 0).first_line)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (t && r->text_placed != r->text_lines)
    {
        r->line_count = lines; /* None of theirs is placed. */
        return LITRYN_OK;
    }
    if (!t || !litryn_flow_can_take_notes(r, t))
    {
        litryn_flow_columns_changed(r, 0, s->thread);
        return place_note_lines(s, lines);
    }
    size_t placed = 0; /* The first area not placed or taken up to here. */
    size_t line = r->line_count;
    for (size_t k = 0; k < plan->area_count; ++k)
    {
        const litryn_publishing_flow_area *area = &plan->areas[k];
        if (area->first_line != line || !area->line_count || area->line_count > lines - line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line += area->line_count;
        if (litryn_flow_area_stands(r, t, s->thread + k, area))
        {
            TRY(place_areas(s, placed, k));
            TRY(litryn_flow_take_area(r, t, s->thread + k));
            placed = k + 1;
        }
    }
    TRY(place_areas(s, placed, plan->area_count));
    bool taken;
    TRY(litryn_flow_take_rest(r, t, lines, &taken));
    s->here = (flow_cursor){.column = r->columns.length};
    return taken ? LITRYN_OK : place_note_lines(s, lines);
}

/* The grid is the publishing model's, not the plan's. */
static litryn_result read_grid(const litryn_publishing_flow_result *r,
                               const litryn_publishing_flow_plan *plan, grid *g)
{
    *g = (grid){.tolerance = plan->grid_tolerance};
    if (!plan_has(plan, LITRYN_PARAGRAPH_HAS_GRID))
    {
        return LITRYN_OK;
    }
    litryn_publishing_view model;
    TRY(litryn_publishing_get(r->view.publishing, &model));
    if (model.baseline_grid.absolute.numerator)
    {
        TRY(litryn_layout_from_length(model.baseline_grid, &g->increment));
        if (model.baseline_grid_start.absolute.numerator)
        {
            TRY(litryn_layout_from_length(model.baseline_grid_start, &g->start));
        }
    }
    return g->increment > 0 && g->tolerance >= 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result place_paragraphs(litryn_publishing_flow_result *r,
                                      litryn_block_layout_reader *blocks,
                                      const litryn_line_compose_view *composed,
                                      const litryn_publishing_flow_plan *plan, table_row *row,
                                      litryn_layout_unit *walked, flow_take *take)
{
    placing s = {.r = r,
                 .blocks = blocks,
                 .composed = composed,
                 .plan = plan,
                 .row = row,
                 .walked = walked,
                 .notes_from = plan->note_count ? plan->note_paragraph : blocks->paragraph_count,
                 .thread = r->columns.length - plan->area_count,
                 .marker_column = SIZE_MAX};
    TRY(read_grid(r, plan, &s.g));
    if (s.notes_from > blocks->paragraph_count || (plan->note_count && s.notes_from == 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->text_columns = plan->area_count ? s.thread : SIZE_MAX;
    r->inputs = (placement_inputs){.g = s.g,
                                   .opens_page = plan->opens_page,
                                   .grid = plan_has(plan, LITRYN_PARAGRAPH_HAS_GRID),
                                   .wraps_ignored = r->wraps_ignored,
                                   .note_gap = plan->note_gap,
                                   .area_count = plan->area_count,
                                   .note_count = plan->note_count,
                                   .notes_from = s.notes_from,
                                   .paragraphs = blocks->paragraph_count};
    for (size_t k = 0; plan->note_count && k < s.thread; ++k)
    {
        static const unsigned char stands = 0;
        TRY(litryn_vector_append(&r->changed, &stands, 1));
    }
    flow_take *t = take && litryn_flow_can_take(r, take, blocks) ? take : NULL;
    TRY(place_text(&s, t));
    r->text_end = s.here;
    r->text_lines = r->line_count;
    r->text_placed = r->view.placed_lines;
    if (t)
    {
        litryn_flow_room_changed(r, t, s.here.column);
    }
    TRY(place_notes(&s, t));
    if (r->line_count != blocks->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Unvisited finite columns are blank but retain their identities and bounds. */
    for (size_t i = s.here.column + (s.here.column < r->columns.length); i < r->columns.length; ++i)
    {
        ((litryn_publishing_flow_column *)r->columns.data)[i].first_line = blocks->line_count;
    }
    r->view.overset = r->view.placed_lines != blocks->line_count;
    r->view.taken_paragraphs = t ? blocks->paragraph_count - r->view.placed_paragraphs : 0;
    return litryn_flow_changes_settle(r, t ? t->was : NULL);
}

/* Objects at their column's top or bottom (litryn_paragraph_setup.anchor, LANGUAGE §5),
 * placed apart from the optimizer: from the lines as the plan's walk set them, a column at a time,
 * every block (a maximal run of lines of one edge) moves to the column's top or foot, stacked in
 * order, and every other line past them; a list's marker stands with the line after it. Then each
 * placed line must stand where the plan put it, and each block in the column of the line after it,
 * its anchor. */

/* The next line from `i` in the column, past markers: its index, or `end`. */
static size_t next_set(litryn_block_layout_reader *blocks, const litryn_publishing_flow_plan *plan,
                       size_t i, size_t end)
{
    while (i < end && marker_line(blocks, plan, i))
    {
        ++i;
    }
    return i;
}

typedef struct edge_block
{
    size_t past; /* Its end among the column's lines. */
    litryn_layout_unit top, height, slot;
} edge_block;

static litryn_result edge_block_at(const litryn_publishing_flow_result *r,
                                   litryn_block_layout_reader *blocks,
                                   const litryn_publishing_flow_plan *plan, size_t first,
                                   size_t end, litryn_layout_unit foot, edge_block *out)
{
    const litryn_publishing_flow_line *ls = r->lines.data;
    const unsigned char edge = line_edge(blocks, plan, first);
    size_t past = first + 1;
    while (past < end && !marker_line(blocks, plan, past) && line_edge(blocks, plan, past) == edge)
    {
        ++past;
    }
    const size_t last = past - 1;
    const size_t after = next_set(blocks, plan, past, end);
    const litryn_layout_unit limit = after < end ? ls[after].block_start : foot;
    if (ls[last].block_end < ls[first].block_start || limit < ls[last].block_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Apart from what follows by its last paragraph's after-space, as the walk cut it, when its
     * last line ends that paragraph. */
    const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(
        blocks, litryn_block_layout_line_at(blocks, last).paragraph);
    const litryn_block_layout_paragraph *p = &p_at;
    litryn_layout_unit gap = 0;
    if (last == p->first_line + p->line_count - 1)
    {
        gap = p->outer_end - p->content_end;
        gap = gap < limit - ls[last].block_end ? gap : limit - ls[last].block_end;
    }
    *out = (edge_block){.past = past,
                        .top = ls[first].block_start,
                        .height = ls[last].block_end - ls[first].block_start,
                        .slot = ls[last].block_end - ls[first].block_start + gap};
    return LITRYN_OK;
}

static litryn_result place_anchors(litryn_publishing_flow_result *r,
                                   litryn_block_layout_reader *blocks,
                                   const litryn_publishing_flow_plan *plan,
                                   const litryn_layout_unit *walked, litryn_layout_unit *moved)
{
    if (!plan_has(plan, LITRYN_PARAGRAPH_HAS_ANCHORS) || r->line_count != blocks->line_count ||
        plan->note_count ||
        plan_has(plan, LITRYN_PARAGRAPH_HAS_ROW_ROLES | LITRYN_PARAGRAPH_HAS_SPLITS |
                           LITRYN_PARAGRAPH_HAS_GRID) ||
        plan->region_count || plan->balance.column_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_flow_line *ls = r->lines.data;
    const litryn_publishing_flow_column *cs = r->columns.data;
    for (size_t first = 0; first < r->line_count;)
    {
        const size_t column = ls[first].column;
        size_t end = first + 1;
        while (end < r->line_count && ls[end].column == column)
        {
            ++end;
        }
        if (column == SIZE_MAX || column >= r->columns.length)
        {
            first = end;
            continue;
        }
        const litryn_layout_unit top = cs[column].box.top;
        const litryn_layout_unit foot = top + capacity(r, column);
        litryn_layout_unit tops = 0;
        litryn_layout_unit bottoms = 0;
        for (size_t i = first; i < end;)
        {
            const unsigned char edge =
                marker_line(blocks, plan, i) ? 0 : line_edge(blocks, plan, i);
            if (!edge)
            {
                ++i;
                continue;
            }
            edge_block block;
            TRY(edge_block_at(r, blocks, plan, i, end, foot, &block));
            TRY(add(edge == 1 ? tops : bottoms, block.slot, edge == 1 ? &tops : &bottoms));
            i = block.past;
        }
        litryn_layout_unit tops_before = 0;
        litryn_layout_unit bottoms_before = 0;
        /* A bottom block fills its column to its foot. */
        if (bottoms)
        {
            ((litryn_publishing_flow_column *)r->columns.data)[column].used = capacity(r, column);
        }
        for (size_t i = first; i < end;)
        {
            if (marker_line(blocks, plan, i))
            {
                ++i; /* With the line after it, below. */
                continue;
            }
            const unsigned char edge = line_edge(blocks, plan, i);
            litryn_layout_unit shift = tops - tops_before - bottoms_before;
            size_t past = i + 1;
            if (edge)
            {
                edge_block block;
                TRY(edge_block_at(r, blocks, plan, i, end, foot, &block));
                past = block.past;
                const litryn_layout_unit to =
                    edge == 1 ? top + tops_before
                              : foot - (bottoms - bottoms_before - block.slot) - block.height;
                shift = to - block.top;
                TRY(add(edge == 1 ? tops_before : bottoms_before, block.slot,
                        edge == 1 ? &tops_before : &bottoms_before));
            }
            for (; i < past; ++i)
            {
                ls[i].block_start += shift;
                ls[i].baseline += shift;
                ls[i].block_end += shift;
                moved[i] = shift;
                /* Within the column; any other line between the top blocks and the bottom ones. */
                if (ls[i].block_start < top || ls[i].block_end > foot ||
                    (!edge && (ls[i].block_start < top + tops || ls[i].block_end > foot - bottoms)))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        first = end;
    }
    for (size_t i = 0; i < r->line_count; ++i)
    {
        if (ls[i].column == SIZE_MAX || ls[i].column >= r->columns.length)
        {
            continue;
        }
        if (marker_line(blocks, plan, i))
        {
            /* A marker stands on the baseline of the next line of text, as it was given it. */
            size_t after = i + 1;
            while (after < r->line_count &&
                   (marker_line(blocks, plan, after) || line_edge(blocks, plan, after)))
            {
                ++after;
            }
            if (after >= r->line_count || ls[after].column != ls[i].column ||
                ls[after].baseline != ls[i].baseline)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        /* Where the walk set it, before a table's cell alignment moved it, and then moved with
         * its block or past the blocks. */
        if (plan->position_at(plan->position_user, i).block_start != walked[i] + moved[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Beside a text wrap a line was set at its stretch where the walk set it: one that moves
         * meets no wrap there nor where it moves to (text layout refuses it, 3160). */
        if (moved[i])
        {
            const litryn_layout_unit height = ls[i].block_end - ls[i].block_start;
            for (int k = 0; k < 2; ++k)
            {
                wrap_room wrap = PLACE_WRAP_NONE;
                litryn_layout_unit stretches[2 * LITRYN_PUBLISHING_STRETCHES];
                litryn_layout_unit below = 0;
                size_t count = 0;
                TRY(litryn_flow_wrap_room(r, ls[i].column, walked[i] + (k ? moved[i] : 0), height,
                                          &wrap, stretches, &count, &below));
                if (wrap != PLACE_WRAP_NONE)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        /* A block stands in its anchor's column. */
        const unsigned char edge = line_edge(blocks, plan, i);
        const size_t after = next_set(blocks, plan, i + 1, r->line_count);
        if (edge && after < r->line_count && line_edge(blocks, plan, after) != edge &&
            ls[after].column != ls[i].column)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result place_plan(litryn_publishing_flow_result *r,
                                litryn_block_layout_reader *blocks,
                                const litryn_line_compose_view *composed,
                                const litryn_publishing_flow_plan *plan, flow_take *take)
{
    table_row row = {.column = SIZE_MAX};
    TRY(litryn_vector_init(&row.parts, r->allocator, sizeof(table_part_end),
                           _Alignof(table_part_end)));
    TRY(litryn_vector_init(&row.cell_list, r->allocator, sizeof(table_cell), _Alignof(table_cell)));
    TRY(litryn_vector_init(&row.span_list, r->allocator, sizeof(table_span), _Alignof(table_span)));
    if (r->follows && plan_has(plan, LITRYN_PARAGRAPH_HAS_ANCHORS))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Its lines move once every one is placed. */
    }
    /* With objects at a column's edge: each line's place as the walk set it, and its move. */
    litryn_layout_unit *walked = NULL;
    const size_t lines = blocks->line_count ? blocks->line_count : 1;
    if (plan_has(plan, LITRYN_PARAGRAPH_HAS_ANCHORS))
    {
        if (lines > SIZE_MAX / (2 * sizeof(litryn_layout_unit)))
        {
            table_row_destroy(&row);
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_result made = litryn_allocate(r->allocator, 2 * lines * sizeof(*walked),
                                                   _Alignof(litryn_layout_unit), (void **)&walked);
        if (made != LITRYN_OK)
        {
            table_row_destroy(&row);
            return made;
        }
        for (size_t i = 0; i < 2 * lines; ++i)
        {
            walked[i] = 0;
        }
    }
    litryn_result s = place_paragraphs(r, blocks, composed, plan, &row, walked, take);
    table_row_destroy(&row);
    if (s == LITRYN_OK && walked)
    {
        r->view.realigned = true; /* Its lines move once every one is placed. */
        s = place_anchors(r, blocks, plan, walked, walked + lines);
    }
    if (walked)
    {
        litryn_deallocate(r->allocator, walked, 2 * lines * sizeof(*walked),
                          _Alignof(litryn_layout_unit));
    }
    return s;
}

/* Whether column `column` holds `lines` lines `height` high from its top: a path's holds one.
 * An orphans or widows rule a column holds too few lines for does not apply there (LANGUAGE §6). */
static bool column_holds(const litryn_publishing_flow_result *r, size_t column, size_t lines,
                         litryn_layout_unit height)
{
    const litryn_publishing_flow_column *c = (const litryn_publishing_flow_column *)r->columns.data;
    if (column >= r->columns.length || c[column].chord_count)
    {
        return lines <= 1;
    }
    const litryn_layout_unit extent = c[column].box.bottom - c[column].box.top;
    return height <= 0 || (litryn_layout_unit)lines <= extent / height;
}

/* The columns a paragraph spans, zero for none (its record's setup.span_columns). */
static unsigned plan_span(const litryn_publishing_flow_plan *plan, size_t pi)
{
    const unsigned span =
        plan_has(plan, LITRYN_PARAGRAPH_HAS_SPANS) ? plan_record(plan, pi)->setup.span_columns : 0;
    return span > 1 ? span : 0;
}

/* Whether paragraph `pi` of `count`'s keep chain goes on to the next: kept with it, in its band
 * (a band change ends the chain, its records' setup.span_columns). */
static bool chained(const litryn_publishing_flow_plan *plan, size_t pi, size_t count)
{
    const bool changes = pi + 1 < count && plan_span(plan, pi) != plan_span(plan, pi + 1);
    return plan_record(plan, pi)->frame_keep.with_next && !changes;
}

/* A paragraph's orphans and widows, its lines [first, end) standing in several columns, `opens`
 * where its group opens at the top of a column whose next is no taller (check_keeps). */
static litryn_result check_parts(const litryn_publishing_flow_result *r,
                                 litryn_publishing_flow_lines *lines, litryn_paragraph_keep keep,
                                 size_t first, size_t end, bool opens)
{
    /* The part before the one being read: its first line and that line's column and height, and
     * how many lines it holds. */
    size_t from = first;
    size_t from_column = SIZE_MAX;
    size_t given = 0;
    litryn_layout_unit from_height = 0;
    litryn_publishing_flow_line next = litryn_publishing_flow_line_at(lines, first);
    for (size_t at = first; at < end;)
    {
        const litryn_publishing_flow_line top = next;
        size_t past = at + 1;
        while (past < end &&
               (next = litryn_publishing_flow_line_at(lines, past)).column == top.column)
        {
            ++past;
        }
        const size_t count = past - at;
        const litryn_layout_unit height = top.block_end - top.block_start;
        const size_t asked = past < end && count < keep.minimum_before  ? keep.minimum_before
                             : at > first && count < keep.minimum_after ? keep.minimum_after
                                                                        : 0;
        /* After an earlier part, that part's column keeps its own rule. */
        const size_t before = from == first ? keep.minimum_before : keep.minimum_after;
        const bool forced = at != first && !column_holds(r, from_column, before, from_height);
        /* There a part that is not the last stands, and a widow the part before cannot give lines
         * to. */
        const bool stands = opens && (at == first || past < end || given <= asked - count ||
                                      given - (asked - count) < before);
        if (top.column != SIZE_MAX && asked && !stands && !forced &&
            column_holds(r, top.column, asked, height))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        from = at;
        from_column = top.column;
        given = count;
        from_height = height;
        at = past;
    }
    return LITRYN_OK;
}

/* Check physical placement, independently of the optimizer's retry decisions.
 * Virtual lines have no paint; a finite chain predecessor cannot be left behind
 * when the following paragraph becomes virtual. Empty paragraphs preserve a
 * chain only when their own with-next declaration continues it. An orphans or widows rule stands
 * aside where its column holds too few lines (and a widow after such a column's run), and for a
 * paragraph that starts where its group opens at a column's top when the next column is no taller:
 * there moving gains nothing, nor, for a widow, does the run before it have lines to give.
 * Checks the chains of the paragraphs [from, end), asked for in order, past those already checked,
 * which end before paragraph *checked. */
static litryn_result check_keeps(const litryn_publishing_flow_result *r,
                                 litryn_block_layout_reader *blocks,
                                 const litryn_publishing_flow_plan *plan,
                                 litryn_publishing_flow_lines *lines, size_t from, size_t end,
                                 size_t *checked)
{
    size_t previous = SIZE_MAX;
    size_t kept = 0; /* The lines of this paragraph kept in the previous one's column. */
    /* Whether the current keep group opened at its column's top (keep-together), and that column.
     */
    bool top = false;
    size_t top_column = SIZE_MAX;
    /* A footnote's lines keep nothing: they go where their marks take them. */
    const size_t keep_count =
        plan_has(plan, LITRYN_PARAGRAPH_HAS_KEEPS) ? blocks->paragraph_count : 0;
    const size_t keeps =
        plan->note_count && plan->note_paragraph < keep_count ? plan->note_paragraph : keep_count;
    from = from > *checked ? from : *checked;
    end = end < keeps ? end : keeps;
    if (from >= end)
    {
        return LITRYN_OK;
    }
    while (from > *checked && chained(plan, from - 1, blocks->paragraph_count))
    {
        --from;
    }
    while (end < keeps && chained(plan, end - 1, blocks->paragraph_count))
    {
        ++end;
    }
    *checked = end;
    for (size_t pi = from; pi < end; ++pi)
    {
        const litryn_block_layout_paragraph p_at = litryn_block_layout_paragraph_at(blocks, pi);
        const litryn_block_layout_paragraph *p = &p_at;
        const litryn_paragraph_keep keep = plan_record(plan, pi)->frame_keep;
        if (p->line_count)
        {
            const size_t first = p->first_line;
            const size_t past = first + p->line_count;
            const size_t column = litryn_publishing_flow_line_at(lines, first).column;
            const size_t last =
                past - first > 1 ? litryn_publishing_flow_line_at(lines, past - 1).column : column;
            if (previous == SIZE_MAX)
            {
                top = !first || litryn_publishing_flow_line_at(lines, first - 1).column != column;
                const litryn_publishing_flow_column *cs = r->columns.data;
                top_column = top && column < r->columns.length &&
                                     (column + 1 >= r->columns.length ||
                                      cs[column + 1].box.bottom - cs[column + 1].box.top <=
                                          cs[column].box.bottom - cs[column].box.top)
                                 ? column
                                 : SIZE_MAX;
            }
            if (keep.together && !top && column != SIZE_MAX && column != last)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t i = first; previous != SIZE_MAX && i < past && i - first < kept; ++i)
            {
                if (previous != litryn_publishing_flow_line_at(lines, i).column)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            /* Lines go through the columns in order: in one column, none is parted from another. */
            if (column != last)
            {
                TRY(check_parts(r, lines, keep, first, past, top_column != SIZE_MAX));
            }
            previous = last;
            kept = keep.with_next;
        }
        if (!chained(plan, pi, blocks->paragraph_count))
        {
            previous = SIZE_MAX;
        }
    }
    return LITRYN_OK;
}

/* A plan's balanced frame: every column of one frame, two or more, each holding less than its box.
 */
static litryn_result balanced_frame(litryn_publishing_flow_result *r,
                                    litryn_publishing_flow_balance balance)
{
    const litryn_publishing_flow_column *cs = r->columns.data;
    const size_t end = balance.first_column + balance.column_count;
    if (balance.column_count < 2 || balance.first_column > r->columns.length ||
        balance.column_count > r->columns.length - balance.first_column || balance.extent <= 0 ||
        (balance.first_column &&
         same_band(&cs[balance.first_column - 1], &cs[balance.first_column])) ||
        (end < r->columns.length && same_band(&cs[end], &cs[end - 1])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = balance.first_column; i < end; ++i)
    {
        if (!same_band(&cs[i], &cs[balance.first_column]) || cs[i].region.columns > 1 ||
            balance.extent >= cs[i].box.bottom - cs[i].box.top)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    r->view.balance = balance;
    return LITRYN_OK;
}

/* What the story's auto-size frame's text takes (litryn_publishing_flow_view.grown), measured
 * before alignment moves its lines. */
static void grown_extent(litryn_publishing_flow_result *r, const litryn_publishing_view *model,
                         litryn_publishing_flow_lines *lines)
{
    r->view.grown = -1;
    const litryn_publishing_story *story = &model->stories[r->view.story];
    for (size_t at = story->first_frame, steps = 0;
         at < model->frame_count && steps < model->frame_count; ++steps)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(model->order, at);
        /* Body frames finish the thread and always have a fixed height. */
        if (position.definition->generated)
        {
            break;
        }
        if (position.definition->grow)
        {
            r->view.grown = 0;
            break;
        }
        at = position.next;
    }
    if (r->view.grown < 0)
    {
        return;
    }
    const litryn_publishing_flow_column *cs = r->columns.data;
    const column_frame *frames = r->column_frames.data;
    for (size_t k = 0; k < r->columns.length; ++k)
    {
        if (!cs[k].area_of && frames[k].grow && cs[k].line_count)
        {
            const litryn_layout_unit extent =
                column_lowest(r, k, lines) - cs[k].box.top + cs[k].reserve;
            r->view.grown = extent > r->view.grown ? extent : r->view.grown;
        }
    }
}

/* A thread column's room (`vertical-align`): from the lowest end of its placed lines to its box's
 * foot, above its footnote area and gap; none below zero. */
static litryn_layout_unit column_room(const litryn_publishing_flow_result *r, size_t column,
                                      litryn_publishing_flow_lines *lines)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    const litryn_layout_unit foot = c->box.bottom - c->reserve;
    const litryn_layout_unit lowest = column_lowest(r, column, lines);
    return foot > lowest ? foot - lowest : 0;
}

/* A column's used extent reaches its moved lines, within its box above its area. */
static void reach_lines(litryn_publishing_flow_result *r, size_t column,
                        litryn_publishing_flow_lines *lines)
{
    litryn_publishing_flow_column *c = &((litryn_publishing_flow_column *)r->columns.data)[column];
    const litryn_layout_unit foot = c->box.bottom - c->reserve;
    const litryn_layout_unit lowest = column_lowest(r, column, lines);
    if (c->line_count && lowest <= foot && lowest - c->box.top > c->used)
    {
        c->used = lowest - c->box.top;
    }
}

/* `vertical-align` (LANGUAGE §5), once every line is
 * placed and checked: what each column holds is what it holds at the top. A frame aligned to the
 * center or the bottom moves the lines of all its thread columns down by the least room any of
 * them holding lines leaves, half of it rounded down or all of it, so its columns keep one top.
 * A justified one spreads each column's own room between its lines' steps: a line starting at
 * or below the end of the line before it starts a step (a list's marker shares its item's), and
 * step k of n moves down floor(room * k / (n - 1)), its last line ending at the foot; one step
 * stays at the top. A column's used extent reaches its moved lines. Footnote areas stay at their
 * feet; the virtual suffix has no frame. */
static litryn_result align_frames(litryn_publishing_flow_result *r,
                                  litryn_publishing_flow_lines *lines)
{
    const column_frame *frames = r->column_frames.data;
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_line *ls = r->lines.data;
    for (size_t first = 0; first < r->columns.length;)
    {
        const size_t frame = cs[first].box.frame;
        size_t end = first + 1;
        while (end < r->columns.length && cs[end].box.frame == frame && !cs[end].area_of)
        {
            ++end;
        }
        const size_t from = first;
        first = end;
        const unsigned char align = frames[from].vertical_align;
        if (cs[from].area_of || !frames[from].columns || align == LITRYN_PUBLISHING_ALIGN_TOP)
        {
            continue;
        }
        litryn_layout_unit least = -1;
        for (size_t k = from; k < end; ++k)
        {
            if (!cs[k].line_count)
            {
                continue;
            }
            r->view.realigned = true; /* Its lines may move from where they were placed. */
            const litryn_layout_unit room = column_room(r, k, lines);
            least = least < 0 || room < least ? room : least;
            if (align != LITRYN_PUBLISHING_ALIGN_JUSTIFY || !room)
            {
                continue;
            }
            size_t steps = 0;
            for (size_t i = cs[k].first_line; i < cs[k].first_line + cs[k].line_count; ++i)
            {
                steps += i == cs[k].first_line || ls[i].block_start >= ls[i - 1].block_end;
            }
            size_t step = 0;
            litryn_layout_unit before = 0; /* The end of the line before, where it was placed. */
            for (size_t i = cs[k].first_line; steps > 1 && i < cs[k].first_line + cs[k].line_count;
                 ++i)
            {
                step += i != cs[k].first_line && ls[i].block_start >= before;
                before = ls[i].block_end;
                /* floor(room * step / (steps - 1)), its part over steps - 1 apart: no wide
                 * product (a column holds far fewer than 2^31 lines). */
                const litryn_u64 over = (litryn_u64)(steps - 1);
                if (over >= (UINT64_C(1) << 31))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                const litryn_u64 shift =
                    (litryn_u64)room / over * step + (litryn_u64)room % over * step / over;
                move_line(r, &cs[k], i, (litryn_layout_unit)shift);
            }
        }
        const litryn_layout_unit shift = align == LITRYN_PUBLISHING_ALIGN_JUSTIFY  ? 0
                                         : align == LITRYN_PUBLISHING_ALIGN_CENTER ? least / 2
                                                                                   : least;
        for (size_t k = from; k < end; ++k)
        {
            for (size_t i = cs[k].first_line; shift > 0 && i < cs[k].first_line + cs[k].line_count;
                 ++i)
            {
                move_line(r, &cs[k], i, shift);
            }
            column_foot *foot = row_foot(r, k);
            if (foot && shift > 0)
            {
                foot->end += shift; /* Its table's rows moved with their lines. */
            }
            reach_lines(r, k, lines);
        }
    }
    return LITRYN_OK;
}

void litryn_publishing_flow_rebind(litryn_publishing_flow_result *r,
                                   const litryn_publishing *publishing, const void *position_user)
{
    if (r && publishing)
    {
        r->view.publishing = publishing;
    }
    if (r && position_user)
    {
        r->position_user = position_user;
    }
}

void litryn_publishing_flow_destroy(litryn_publishing_flow_result *r)
{
    if (r)
    {
        litryn_vector_destroy(&r->lines);
        litryn_vector_destroy(&r->columns);
        litryn_vector_destroy(&r->rings);
        litryn_vector_destroy(&r->chords);
        litryn_vector_destroy(&r->wrap_outlines);
        litryn_vector_destroy(&r->wrap_reads);
        litryn_vector_destroy(&r->wrap_blocks);
        litryn_vector_destroy(&r->blocks);
        litryn_vector_destroy(&r->beside);
        litryn_vector_destroy(&r->row_feet);
        litryn_vector_destroy(&r->placed);
        litryn_vector_destroy(&r->changed);
        litryn_edit_list_destroy(&r->line_list);
        litryn_vector_destroy(&r->column_frames);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publishing_flow_result));
    }
}

/* What placement reads of each column's frame (column_frame), for a later flow to compare. */
static litryn_result read_column_frames(litryn_publishing_flow_result *r,
                                        const litryn_publishing_view *model)
{
    TRY(litryn_vector_reserve(&r->column_frames, r->columns.length));
    const litryn_publishing_flow_column *cs = r->columns.data;
    for (size_t k = 0; k < r->columns.length; ++k)
    {
        column_frame read = {0};
        if (cs[k].box.frame < model->frame_count)
        {
            const litryn_publishing_frame *frame =
                litryn_publishing_frame_at(model->order, cs[k].box.frame).definition;
            read.columns = frame->columns;
            read.vertical_align = frame->vertical_align;
            read.grow = frame->grow != 0;
            read.first_baseline = frame->first_baseline;
            read.along = frame->along;
            if (frame->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH &&
                frame->first_baseline_length.absolute.numerator)
            {
                TRY(litryn_layout_from_length(frame->first_baseline_length, &read.first_length));
            }
        }
        TRY(litryn_vector_append(&r->column_frames, &read, 1));
    }
    return LITRYN_OK;
}

/* The blocks text wraps made for composition, for this flow and a later one to compare. */
static litryn_result read_blocks(litryn_publishing_flow_result *r,
                                 const litryn_publishing_flow_plan *plan)
{
    if (!plan->block_count)
    {
        return LITRYN_OK;
    }
    if (!plan->block_at)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve(&r->blocks, plan->block_count));
    size_t column = 0;
    for (size_t k = 0; k < plan->block_count; ++k)
    {
        const litryn_publishing_flow_block block = plan->block_at(plan->position_user, k);
        if (block.column < column)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        column = block.column;
        TRY(litryn_vector_append(&r->blocks, &block, 1));
    }
    return LITRYN_OK;
}

/* Whether every frame's lines stay where they are placed: none aligns them or grows to them. */
static bool frames_stand(const litryn_publishing_flow_result *r)
{
    const column_frame *frames = r->column_frames.data;
    for (size_t k = 0; k < r->column_frames.length; ++k)
    {
        if (frames[k].grow || (frames[k].columns && frames[k].vertical_align))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_publishing_flow_build(litryn_allocator allocator,
                                           const litryn_publishing_flow_request *q,
                                           litryn_publishing_flow_result **out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->publishing || !q->layout || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view model;
    litryn_block_layout_reader blocks;
    litryn_line_compose_view composed;
    TRY(litryn_publishing_get(q->publishing, &model));
    if (q->story >= model.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_block_layout_read(q->layout, &blocks));
    TRY(litryn_flow_composition(&blocks, &composed));
    if (q->plan && (q->plan->line_count != blocks.line_count ||
                    (q->plan->line_count && !q->plan->position_at)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < q->object_count; ++k)
    {
        if (!q->objects || !q->objects[k].wrap ||
            (k && q->objects[k].page < q->objects[k - 1].page))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (q->plan)
    {
        if ((q->plan->start_region_count != 0) != (q->plan->start_region_at != NULL) ||
            (q->plan->start_region_count && q->plan->start_region_count != blocks.paragraph_count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The plan is of input paragraphs, block layout's one for one, ascending. */
        if (blocks.paragraph_count &&
            (litryn_block_layout_paragraph_at(&blocks, 0).input_paragraph ||
             litryn_block_layout_paragraph_at(&blocks, blocks.paragraph_count - 1)
                     .input_paragraph != blocks.paragraph_count - 1))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Each record's values are checked where it is made. */
        if ((q->plan->region_count != 0) != (q->plan->regions != NULL) ||
            (plan_has(q->plan, LITRYN_PARAGRAPH_HAS_SPANS) && !q->plan->region_count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_publishing_flow_result *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_publishing_flow_result),
                        (void **)&r));
    *r = (litryn_publishing_flow_result){
        .allocator = allocator,
        .view = {.publishing = q->publishing,
                 .layout = q->layout,
                 .story = q->story,
                 .first_width_mismatch = SIZE_MAX,
                 .mismatch_column = SIZE_MAX},
        .text_columns = SIZE_MAX,
        .wraps_ignored = q->wraps_ignored,
        .wrap_sources = q->wraps_ignored ? (litryn_publishing_wrap_sources){0} : model.wrap_sources,
        .objects = q->objects,
        .object_count = q->wraps_ignored ? 0 : q->object_count};
    litryn_result status =
        litryn_vector_init(&r->columns, allocator, sizeof(litryn_publishing_flow_column),
                           _Alignof(litryn_publishing_flow_column));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->lines, allocator, sizeof(litryn_publishing_flow_line),
                                    _Alignof(litryn_publishing_flow_line));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->rings, allocator, sizeof(litryn_path_segment),
                                    _Alignof(litryn_path_segment));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->chords, allocator, sizeof(litryn_path_chord),
                                    _Alignof(litryn_path_chord));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&r->wrap_outlines, allocator, sizeof(litryn_publishing_wrap_outline),
                               _Alignof(litryn_publishing_wrap_outline));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->wrap_reads, allocator, sizeof(column_wraps),
                                    _Alignof(column_wraps));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&r->wrap_blocks, allocator, sizeof(litryn_publishing_wrap_block),
                               _Alignof(litryn_publishing_wrap_block));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->blocks, allocator, sizeof(litryn_publishing_flow_block),
                                    _Alignof(litryn_publishing_flow_block));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&r->beside, allocator, sizeof(line_stretch), _Alignof(line_stretch));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&r->row_feet, allocator, sizeof(column_foot), _Alignof(column_foot));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->placed, allocator, sizeof(litryn_publishing_flow_run),
                                    _Alignof(litryn_publishing_flow_run));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->changed, allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_list_init(&r->line_list, allocator);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&r->column_frames, allocator, sizeof(column_frame),
                                    _Alignof(column_frame));
    }
    if (status == LITRYN_OK)
    {
        status = q->plan && q->plan->region_count ? band_columns(r, &model, q->plan)
                                                  : columns(r, &model);
    }
    if (status == LITRYN_OK && q->plan && q->plan->balance.column_count)
    {
        status = balanced_frame(r, q->plan->balance);
    }
    /* After the balanced frame: an area stands at a balanced column's foot. */
    if (status == LITRYN_OK && q->plan && (q->plan->area_count || q->plan->note_count))
    {
        status = note_areas(r, q->plan);
    }
    if (status == LITRYN_OK)
    {
        status = read_column_frames(r, &model);
    }
    if (status == LITRYN_OK)
    {
        r->follows = q->plan && q->plan->plain && !q->hold_lines && frames_stand(r);
        r->position_at = q->plan ? q->plan->position_at : NULL;
        r->position_user = q->plan ? q->plan->position_user : NULL;
        status = r->follows ? read_blocks(r, q->plan)
                            : litryn_vector_reserve(&r->lines, blocks.line_count);
    }
    const litryn_publishing_flow_result *was = q->previous;
    const bool taking = was && q->stretches && r->follows && q->plan->carried_at;
    flow_take take = {.was = was, .plan = q->plan, .stretches = q->stretches};
    if (taking)
    {
        take.thread = r->columns.length - q->plan->area_count;
        take.area = was->columns.length - was->inputs.area_count;
    }
    if (status == LITRYN_OK)
    {
        status = q->plan ? place_plan(r, &blocks, &composed, q->plan, taking ? &take : NULL)
                         : place_thread(r, &blocks, &composed);
    }
    litryn_publishing_flow_lines lines;
    status = status == LITRYN_OK ? litryn_publishing_flow_read(r, &lines) : status;
    /* The text's last line: with footnotes, before the notes' lines. */
    const size_t text_end = q->plan && q->plan->note_count ? r->text_lines : r->line_count;
    if (status == LITRYN_OK && r->view.balance.column_count &&
        (r->view.overset || !text_end || text_end > r->line_count ||
         litryn_publishing_flow_line_at(&lines, text_end - 1).column -
                 r->view.balance.first_column >=
             r->view.balance.column_count))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT; /* Only the frame holding the last line balances. */
    }
    /* A chain this flow placed none of stands as a flow that checked it had it. */
    const litryn_publishing_flow_run *runs = r->placed.data;
    size_t checked = 0;
    for (size_t k = 0; status == LITRYN_OK && q->plan && k < r->placed.length; ++k)
    {
        status = check_keeps(r, &blocks, q->plan, &lines, runs[k].from, runs[k].end, &checked);
    }
    if (status == LITRYN_OK && q->plan && q->plan->note_count)
    {
        status = check_notes(r, &blocks, q->plan, &lines);
    }
    if (status == LITRYN_OK)
    {
        grown_extent(r, &model, &lines);
        status = align_frames(r, &lines);
    }
    if (status != LITRYN_OK)
    {
        litryn_publishing_flow_destroy(r);
        return status;
    }
    r->objects = NULL;
    r->object_count = 0;
    r->view.columns = r->columns.data;
    r->view.column_count = r->columns.length;
    r->view.lines = r->lines.data;
    r->view.line_count = r->line_count;
    r->view.placed_runs = r->placed.data;
    r->view.placed_run_count = r->placed.length;
    r->view.chords = r->chords.data;
    r->view.chord_count = r->chords.length;
    *out = r;
    return LITRYN_OK;
}
