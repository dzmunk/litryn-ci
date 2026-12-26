/* The publication packet's encoder: its texts, then each page's own unit, by what the runs before
 * it have come to, and those of its runs and their lines, by their records alone (OUTPUT,
 * publication packet). */
#include "native_packet_internal.h"
#include <string.h>

/* Where a page's records start among the publication's, and the segments of both indexes that hold
 * them. */
typedef struct page_cursor
{
    size_t line, region, contributor, cell, bent;
    size_t region_segment, region_segments, cell_segment, cell_segments;
    bool wanted; /* Whether a unit of its runs or lines is. */
} page_cursor;

/* One of a page's copies of a repeated text: its place among those the page lists, from one on
 * (zero: it counts nothing and is not listed), what its numbers have come to, UINT64_MAX its frame
 * before its first run, and that run's. */
typedef struct page_copy
{
    size_t listed;
    litryn_u64 last[NUMBERS], frame;
} page_copy;

typedef struct encoder
{
    litryn_inspection_descriptors d;
    litryn_native_edit_view cells;
    litryn_inspection_reader inspection;
    litryn_native_edit_reader edit;
    size_t region_segments;
    /* The publication's texts, `written` of them before the copies; one of all, when it has none.
     */
    const litryn_inspection_text *texts;
    litryn_inspection_text whole;
    size_t text_count, written;
    /* What the texts before the next copy count, their frame one past that of the last copy which
     * has lines, and that copy; and the first such copy's frame. */
    litryn_u64 counted_texts[NUMBERS], copy_frame;
    size_t next_copy;
    bool copy_placed;
    /* What each written text's numbers have come to in the runs so far, NUMBERS of each, before any
     * of its own where they start, UINT64_MAX its frame; clusters are counted through every text
     * together. And each one's first run's frame, zero without a run. */
    litryn_vector last, frames;
    litryn_u64 cluster;
    size_t text;           /* The last run's of a written text. */
    litryn_vector copies;  /* page_copy, the page's. */
    litryn_vector numbers; /* litryn_packet_numbers, one a run of the page's. */
    litryn_vector scans;   /* line_scan, one a line of it. */
    /* Every page's own unit, one after another, and where each ends. */
    litryn_vector pages;
    size_t *page_ends;
    litryn_vector *out, *ends;
    size_t logical; /* The whole packet's length so far, the units left out counted. */
    litryn_stage_count counted;
} encoder;

/* One line's records: how many, their extent and the smallest of each number they have. */
typedef struct line_scan
{
    size_t regions, contributors, cells, bends;
    litryn_i64 extent[4];
    litryn_u64 low[NUMBERS]; /* UINT64_MAX: none has one. */
} line_scan;

static litryn_result put_relative(unsigned char *p, litryn_u64 value, litryn_u64 base)
{
    REQUIRE(value >= base);
    if (value - base >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    put32(p, (litryn_u32)(value - base));
    return LITRYN_OK;
}

static size_t line_entry(bool framed)
{
    return (framed ? LINE_BOX_ENTRY : 0u) + LINE_ENTRY;
}

static size_t line_bytes(const line_scan *s)
{
    return s->regions * LINE_REGION + s->contributors * 4u + s->cells * LINE_CELL + s->bends * BEND;
}

/* The lines of a framed page, NULL of another. */
static const litryn_page_lines *page_rows(const encoder *e, size_t page)
{
    return e->d.framed ? &e->d.rows->pages[page] : NULL;
}

/* How many runs a page of `lines` lines is in: unframed, they are one. */
static size_t page_runs(const encoder *e, size_t page, size_t lines)
{
    return e->d.framed ? e->d.rows->pages[page].run_count : lines != 0;
}

/* Page `page`'s segments from `at` on, which gains them, and where the next page's records start:
 * a page's records are its segments', in the order of its lines. */
static litryn_result page_extent(const encoder *e, size_t page, page_cursor *at, page_cursor *next)
{
    size_t line = at->line; /* After the last line with a record. */
    *next = *at;
    for (; next->region_segment < e->region_segments; ++next->region_segment)
    {
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(e->inspection.inspection, next->region_segment, &g));
        if (g.page != page)
        {
            break;
        }
        REQUIRE(g.first_region == next->region && g.first_contributor == next->contributor &&
                g.line + g.extent.min_line >= at->line);
        next->region += g.region_count;
        next->contributor += g.contributor_count;
        const size_t end = g.line + g.extent.max_line + 1;
        line = end > line ? end : line;
    }
    for (; next->cell_segment < e->cells.segment_count; ++next->cell_segment)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(e->edit.index, next->cell_segment, &g));
        if (g.page != page)
        {
            break;
        }
        REQUIRE(g.first_cell == next->cell && g.line + g.extent.min_line >= at->line);
        next->cell += g.count;
        next->bent += g.extent.bent;
        const size_t end = g.line + g.extent.max_line + 1;
        line = end > line ? end : line;
    }
    at->region_segments = next->region_segment - at->region_segment;
    at->cell_segments = next->cell_segment - at->cell_segment;
    /* Unframed, a page's lines are those with records, and the last one's the rest. */
    const litryn_page_lines *rows = page_rows(e, page);
    next->line = rows ? at->line + rows->count : page + 1 == e->d.pages ? e->d.lines : line;
    REQUIRE(line <= next->line && next->line <= e->d.lines);
    return LITRYN_OK;
}

/* The numbers of the page's records run by run, into e->numbers. */
static litryn_result page_numbers(encoder *e, size_t page, const page_cursor *at, size_t end)
{
    const litryn_page_lines *rows = page_rows(e, page);
    const size_t runs = page_runs(e, page, end - at->line);
    TRY(litryn_vector_reserve(&e->numbers, runs ? runs : 1));
    litryn_packet_numbers *n = e->numbers.data;
    litryn_packet_number_cursor c = {.inspection = e->inspection.inspection,
                                     .edit = e->edit.index,
                                     .region_segment = at->region_segment,
                                     .regions_left = at->region_segments,
                                     .cell_segment = at->cell_segment,
                                     .cells_left = at->cell_segments};
    for (size_t k = 0; k < runs; ++k)
    {
        const litryn_line_run *run = rows ? &rows->runs[k] : NULL;
        const size_t lines = run ? run->count : end - at->line;
        TRY(litryn_packet_numbers_read(&c, run ? at->line + run->first + lines : end, &n[k]));
        const litryn_u64 order = run ? run->order : at->line;
        const litryn_u64 frame = run ? run->frame : 0;
        litryn_packet_numbers_add(&n[k], NUMBER_ORDER, order, order + lines - 1);
        litryn_packet_numbers_add(&n[k], NUMBER_FRAME, frame, frame);
    }
    REQUIRE(!c.regions_left && !c.cells_left);
    return LITRYN_OK;
}

/* Text `t`'s counts and `frame`, and its components in its own numbers, `first` its first. */
static litryn_result put_text(unsigned char *counts, unsigned char *components,
                              const litryn_inspection_component *tree, size_t first,
                              const litryn_inspection_text *t, litryn_u64 frame)
{
    TRY(put_relative(counts, t->lines, 0));
    TRY(put_relative(counts + 4, t->targets, 0));
    TRY(put_relative(counts + 8, t->groups, 0));
    TRY(put_relative(counts + 12, t->components, 0));
    TRY(put_relative(counts + 16, frame, 0));
    for (size_t i = 0; i < t->components; ++i, components += COMPONENT_ENTRY)
    {
        const litryn_inspection_component c = tree[first + i];
        put32(components, NONE32);
        TRY(c.parent == SIZE_MAX ? LITRYN_OK : put_relative(components, c.parent, first));
        TRY(put_relative(components + 4, c.end, first));
    }
    return LITRYN_OK;
}

/* Whether a copy has anything: one that is not composed has not, and its page does not list it. */
static bool copy_listed(const litryn_inspection_text *t)
{
    return t->lines || t->targets || t->groups || t->components;
}

/* The frames of the page's copies, each as its entry says it, from `w` on: less the last copy's
 * before it, so that a page's say the same whatever other frames the publication has. */
static litryn_result put_copy_frames(encoder *e, unsigned char *w, size_t first_copy)
{
    const page_copy *copies = e->copies.data;
    litryn_u64 *next = &e->counted_texts[NUMBER_FRAME];
    for (size_t i = 0; i < e->copies.length; ++i)
    {
        if (e->texts[first_copy + i].lines)
        {
            const litryn_u64 frame = copies[i].frame;
            REQUIRE(copies[i].last[NUMBER_FRAME] != UINT64_MAX);
            if (!e->copy_placed)
            {
                e->copy_placed = true;
                *next = e->copy_frame = frame;
            }
            put32(w + (copies[i].listed - 1) * TEXT_ENTRY + 16, (litryn_u32)(frame - *next));
            *next = frame + 1;
        }
    }
    return LITRYN_OK;
}

/* The page's own unit, appended to e->pages: its box, how many lines, runs and copies it has, what
 * each copy counts, and of each run whose it is, its lines and its smallest numbers, each less the
 * largest its text's runs before it have. The same bytes then mean that the page's records are to
 * be read as before, wherever the publication's others have moved. */
static litryn_result put_page_unit(encoder *e, size_t page, const page_cursor *at, size_t end)
{
    const litryn_page_lines *rows = page_rows(e, page);
    const size_t lines = end - at->line;
    const size_t runs = page_runs(e, page, lines);
    TRY(page_numbers(e, page, at, end));
    const litryn_packet_numbers *n = e->numbers.data;
    const size_t first_copy = e->next_copy;
    size_t listed = 0;
    size_t components = 0;
    litryn_vector_clear(&e->copies);
    size_t of = first_copy;
    litryn_u64 first = e->counted_texts[NUMBER_COMPONENT];
    for (; of < e->text_count && e->texts[of].page == page; ++of)
    {
        const litryn_inspection_text *t = &e->texts[of];
        page_copy copy = {.listed = copy_listed(t) ? ++listed : 0};
        memcpy(copy.last, e->counted_texts, sizeof(copy.last));
        copy.last[NUMBER_FRAME] = UINT64_MAX;
        TRY(litryn_vector_append(&e->copies, &copy, 1));
        count_text(e->counted_texts, t);
        components += t->components;
    }
    if (lines >= NONE32 || runs >= NONE32 || listed >= NONE32 || components >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t bytes = PAGE_HEAD;
    TRY(add(&bytes, listed, TEXT_ENTRY, SIZE_MAX));
    TRY(add(&bytes, components, COMPONENT_ENTRY, SIZE_MAX));
    TRY(add(&bytes, runs, RUN_ENTRY, SIZE_MAX));
    REQUIRE(bytes <= e->pages.capacity - e->pages.length); /* Reserved for every page. */
    unsigned char *w = (unsigned char *)e->pages.data + e->pages.length;
    litryn_packet_put_box(w, &e->d.page_boxes[page]);
    w += PAGE_BOX;
    put32(w, (litryn_u32)lines);
    put32(w + 4, (litryn_u32)runs);
    put32(w + 8, (litryn_u32)listed);
    put32(w + 12, (litryn_u32)components);
    w += PAGE_COUNTS;
    unsigned char *const listing = w;
    unsigned char *tree = w + listed * TEXT_ENTRY;
    for (; e->next_copy < of; ++e->next_copy)
    {
        const litryn_inspection_text *t = &e->texts[e->next_copy];
        if (copy_listed(t))
        {
            TRY(put_text(w, tree, e->d.components, (size_t)first, t, 0));
            w += TEXT_ENTRY;
            tree += t->components * COMPONENT_ENTRY;
        }
        first += t->components;
    }
    w = tree;
    page_copy *copies = e->copies.data;
    for (size_t k = 0; k < runs; ++k, w += RUN_ENTRY)
    {
        const litryn_line_run *run = rows ? &rows->runs[k] : NULL;
        const size_t text = run ? run->text : 0;
        REQUIRE(text < e->written || (text >= first_copy && text < of));
        page_copy *copy = text < e->written ? NULL : &copies[text - first_copy];
        litryn_u64 *last = copy ? copy->last : (litryn_u64 *)e->last.data + text * NUMBERS;
        if (last[NUMBER_FRAME] == UINT64_MAX)
        {
            last[NUMBER_FRAME] = n[k].low[NUMBER_FRAME];
            *(copy ? &copy->frame : (litryn_u64 *)e->frames.data + text) = last[NUMBER_FRAME];
        }
        if (n[k].high[NUMBER_FRAME] >= NONE32)
        {
            return LITRYN_ERROR_LIMIT;
        }
        put32(w, copy ? 0 : (litryn_u32)(text - e->text));
        put32(w + 4, copy ? (litryn_u32)copy->listed : 0);
        put32(w + 8, (litryn_u32)(run ? run->count : lines));
        e->text = copy ? e->text : text;
        for (size_t i = 0; i < NUMBERS; ++i)
        {
            litryn_u64 *from = i == NUMBER_CLUSTER ? &e->cluster : &last[i];
            const bool has = litryn_packet_numbers_have(&n[k], i);
            put(w + RUN_NUMBERS + i * 8, has ? n[k].low[i] - *from : 0);
            *from = has ? n[k].high[i] : *from;
        }
    }
    TRY(put_copy_frames(e, listing, first_copy));
    e->pages.length += bytes;
    e->page_ends[page] = e->pages.length;
    e->counted.walked += 1 + runs;
    return LITRYN_OK;
}

/* How long page `page`'s own unit is, and its bytes. */
static size_t page_unit(const encoder *e, size_t page, const unsigned char **bytes)
{
    const size_t from = page ? e->page_ends[page - 1] : 0;
    *bytes = (const unsigned char *)e->pages.data + from;
    return e->page_ends[page] - from;
}

static void extent_add(litryn_i64 e[4], bool *any, litryn_i64 left, litryn_i64 top,
                       litryn_i64 right, litryn_i64 bottom)
{
    if (!*any)
    {
        e[0] = left;
        e[1] = top;
        e[2] = right;
        e[3] = bottom;
        *any = true;
        return;
    }
    e[0] = left < e[0] ? left : e[0];
    e[1] = top < e[1] ? top : e[1];
    e[2] = right > e[2] ? right : e[2];
    e[3] = bottom > e[3] ? bottom : e[3];
}

static void lowest(line_scan *s, size_t k, litryn_u64 value)
{
    s->low[k] = value < s->low[k] ? value : s->low[k];
}

static line_scan scan_none(void)
{
    line_scan s = {0};
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        s.low[k] = UINT64_MAX;
    }
    return s;
}

/* line_scan from the chunks' line tables, its records unread: *done is false when a table does not
 * hold the line's records whole (a part of them in another segment, or no table), or they break the
 * order the read checks. */
static litryn_result measured(encoder *e, page_cursor c, const page_cursor *end, size_t line,
                              line_scan *s, bool *any, bool *done)
{
    *done = false;
    if (c.region < end->region)
    {
        TRY(litryn_inspection_reader_seek(&e->inspection, c.region, false));
        const litryn_inspection_segment *g = e->inspection.regions;
        const size_t at = c.region - g->first_region;
        if (litryn_inspection_segment_line(g, at) == line)
        {
            litryn_inspection_line_run run;
            if (!litryn_inspection_segment_line_run(g, at, &run) || !run.tiled ||
                run.first_contributor != c.contributor ||
                run.contributor_count > end->contributor - c.contributor)
            {
                return LITRYN_OK;
            }
            const size_t count = run.end - at;
            if (count > end->region - c.region)
            {
                return LITRYN_OK;
            }
            if (run.end == g->region_count && count < end->region - c.region)
            {
                /* The next segment may hold more of the line. */
                litryn_inspection_region next;
                TRY(litryn_inspection_read_region(&e->inspection, c.region + count, &next));
                if (next.line == line)
                {
                    return LITRYN_OK;
                }
            }
            extent_add(s->extent, any, run.left, run.top, run.right, run.bottom);
            if (run.has_cluster)
            {
                lowest(s, NUMBER_CLUSTER, run.min_cluster);
            }
            if (run.has_target)
            {
                lowest(s, NUMBER_TARGET, run.min_target);
            }
            if (run.has_component)
            {
                lowest(s, NUMBER_COMPONENT, run.min_component);
            }
            s->regions = count;
            s->contributors = run.contributor_count;
        }
    }
    if (c.cell < end->cell)
    {
        TRY(litryn_native_edit_reader_seek(&e->edit, c.cell));
        const litryn_native_edit_segment *g = e->edit.current;
        const size_t at = c.cell - g->first_cell;
        if (litryn_native_edit_segment_cell(g, at).line == line)
        {
            litryn_native_edit_line_measure m;
            if (!litryn_native_edit_segment_line_measure(g, at, &m))
            {
                return LITRYN_OK;
            }
            const size_t count = m.end - at;
            if (count > end->cell - c.cell)
            {
                return LITRYN_OK;
            }
            if (m.end == g->count && count < end->cell - c.cell)
            {
                litryn_native_edit_cell next;
                TRY(litryn_native_edit_read(&e->edit, c.cell + count, &next));
                if (next.line == line)
                {
                    return LITRYN_OK;
                }
            }
            extent_add(s->extent, any, m.left, m.top, m.right, m.bottom);
            if (m.has_cluster)
            {
                lowest(s, NUMBER_CLUSTER, m.min_cluster);
            }
            lowest(s, NUMBER_TARGET, m.min_target);
            lowest(s, NUMBER_GROUP, m.min_group);
            lowest(s, NUMBER_PLACE, m.min_start);
            s->cells = count;
            s->bends = m.bends;
        }
    }
    *done = true;
    return LITRYN_OK;
}

/* The records of line `line` from cursor c: its regions while theirs is this line, their
 * contributors (which follow the regions in order), then its cells. A page's records are in line
 * order, so its lines take every one of them. */
static litryn_result scan_line(encoder *e, size_t page, page_cursor c, const page_cursor *end,
                               size_t line, line_scan *out)
{
    line_scan s = scan_none();
    bool any = false;
    /* From the line tables when they hold the line whole; else read, from nothing. */
    bool done = false;
    TRY(measured(e, c, end, line, &s, &any, &done));
    if (!done)
    {
        s = scan_none();
        any = false;
    }
    for (size_t i = c.region; !done && i < end->region; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&e->inspection, i, &r));
        if (r.line != line)
        {
            break;
        }
        REQUIRE(r.first_contributor == c.contributor + s.contributors &&
                r.contributor_count <= end->contributor - c.contributor - s.contributors);
        extent_add(s.extent, &any, r.left, r.top, r.right, r.bottom);
        if (r.cluster != SIZE_MAX)
        {
            lowest(&s, NUMBER_CLUSTER, r.cluster);
        }
        if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            lowest(&s, NUMBER_TARGET, r.edit_target);
        }
        for (size_t k = 0; k < r.contributor_count; ++k)
        {
            size_t component;
            TRY(litryn_inspection_read_contributor(&e->inspection, r.first_contributor + k,
                                                   &component));
            lowest(&s, NUMBER_COMPONENT, component);
        }
        s.contributors += r.contributor_count;
        ++s.regions;
    }
    for (size_t i = c.cell; !done && i < end->cell; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&e->edit, i, &k));
        if (k.line != line)
        {
            break;
        }
        extent_add(s.extent, &any, k.left, k.top, k.right, k.bottom);
        if (k.cluster != SIZE_MAX)
        {
            lowest(&s, NUMBER_CLUSTER, k.cluster);
        }
        lowest(&s, NUMBER_TARGET, k.target);
        lowest(&s, NUMBER_GROUP, k.navigation_group);
        lowest(&s, NUMBER_PLACE, k.start);
        ++s.cells;
        s.bends += k.bent;
    }
    const litryn_page_lines *rows = page_rows(e, page);
    if (!any && rows)
    {
        const litryn_line_box box = litryn_page_lines_box(rows, page, line - rows->first_line);
        s.extent[0] = box.left;
        s.extent[1] = box.top;
        s.extent[2] = box.right;
        s.extent[3] = box.bottom;
    }
    if (s.regions >= NONE32 || s.contributors >= NONE32 || s.cells >= NONE32)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = s;
    return LITRYN_OK;
}

/* Each line of the page scanned into e->scans, the page's records checked to be its lines'
 * exactly. */
static litryn_result scan_page(encoder *e, size_t page, const page_cursor *at,
                               const page_cursor *end)
{
    const size_t lines = end->line - at->line;
    TRY(litryn_vector_reserve(&e->scans, lines ? lines : 1));
    line_scan *s = e->scans.data;
    page_cursor c = *at;
    for (size_t i = 0; i < lines; ++i)
    {
        TRY(scan_line(e, page, c, end, at->line + i, &s[i]));
        c.region += s[i].regions;
        c.contributor += s[i].contributors;
        c.cell += s[i].cells;
    }
    REQUIRE(c.region == end->region && c.contributor == end->contributor && c.cell == end->cell);
    e->counted.walked += lines;
    return LITRYN_OK;
}

/* The unit of a scanned page's run k at w, an entry for each of its `count` lines from the page's
 * line `first` on: its box when framed, its records' extent, its numbers less its run's
 * (page_numbers) and its records' counts. */
static litryn_result put_run(unsigned char *w, encoder *e, size_t page, size_t k, size_t first,
                             size_t count)
{
    const litryn_page_lines *rows = page_rows(e, page);
    const litryn_packet_numbers *n = (const litryn_packet_numbers *)e->numbers.data + k;
    const line_scan *s = (const line_scan *)e->scans.data + first;
    for (size_t i = 0; i < count; ++i, ++s)
    {
        if (rows)
        {
            const litryn_line_box *box = &rows->runs[k].boxes[i];
            put(w, (litryn_u64)box->left);
            put(w + 8, (litryn_u64)box->top);
            put(w + 16, (litryn_u64)box->right);
            put(w + 24, (litryn_u64)box->bottom);
            w += LINE_BOX_ENTRY;
        }
        for (size_t j = 0; j < 4; ++j)
        {
            put(w + j * 8, (litryn_u64)s->extent[j]);
        }
        for (size_t j = NUMBER_CLUSTER; j < NUMBERS; ++j)
        {
            unsigned char *number = w + 32 + (j - NUMBER_CLUSTER) * 4;
            put32(number, 0);
            TRY(s->low[j] == UINT64_MAX ? LITRYN_OK : put_relative(number, s->low[j], n->low[j]));
        }
        put32(w + 52, (litryn_u32)s->regions);
        put32(w + 56, (litryn_u32)s->contributors);
        put32(w + 60, (litryn_u32)s->cells);
        put32(w + 64, (litryn_u32)s->bends);
        w += LINE_ENTRY;
    }
    return LITRYN_OK;
}

/* Bounds relative to an extent: left and top less its own, its right and bottom less theirs.
 * Arithmetic is modulo 2^64, which the reader inverts exactly. */
static void put_bounds(unsigned char *w, const litryn_i64 e[4], litryn_i64 left, litryn_i64 top,
                       litryn_i64 right, litryn_i64 bottom)
{
    put(w, (litryn_u64)left - (litryn_u64)e[0]);
    put(w + 8, (litryn_u64)top - (litryn_u64)e[1]);
    put(w + 16, (litryn_u64)e[2] - (litryn_u64)right);
    put(w + 24, (litryn_u64)e[3] - (litryn_u64)bottom);
}

/* One line's unit: its regions, contributors and cells relative to its extent and numbers. */
static litryn_result put_line(unsigned char *w, encoder *e, page_cursor c, const line_scan *s)
{
    unsigned char *contributor = w + s->regions * LINE_REGION;
    for (size_t i = 0; i < s->regions; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&e->inspection, c.region + i, &r));
        put_bounds(w, s->extent, r.left, r.top, r.right, r.bottom);
        put32(w + 32, NONE32);
        TRY(r.cluster == SIZE_MAX ? LITRYN_OK
                                  : put_relative(w + 32, r.cluster, s->low[NUMBER_CLUSTER]));
        TRY(put_relative(w + 36, r.first_contributor, c.contributor));
        TRY(put_relative(w + 40, r.contributor_count, 0));
        put32(w + 44, 0);
        TRY(r.edit_state != LITRYN_INSPECTION_EDIT_TARGET
                ? LITRYN_OK
                : put_relative(w + 44, r.edit_target, s->low[NUMBER_TARGET]));
        put32(w + 48, (litryn_u32)r.kind | (litryn_packet_region_flags(&r) << 8) |
                          ((litryn_u32)r.edit_state << 16));
        w += LINE_REGION;
    }
    for (size_t i = 0; i < s->contributors; ++i)
    {
        size_t component;
        TRY(litryn_inspection_read_contributor(&e->inspection, c.contributor + i, &component));
        TRY(put_relative(contributor, component, s->low[NUMBER_COMPONENT]));
        contributor += 4u;
    }
    w = contributor;
    for (size_t i = 0; i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&e->edit, c.cell + i, &k));
        TRY(put_relative(w, k.target, s->low[NUMBER_TARGET]));
        put32(w + 4, NONE32);
        TRY(k.cluster == SIZE_MAX ? LITRYN_OK
                                  : put_relative(w + 4, k.cluster, s->low[NUMBER_CLUSTER]));
        TRY(put_relative(w + 8, k.start, s->low[NUMBER_PLACE]));
        TRY(put_relative(w + 12, k.length, 0));
        TRY(put_relative(w + 16, k.navigation_group, s->low[NUMBER_GROUP]));
        put32(w + 20, (litryn_u32)litryn_packet_cell_flags(&k));
        put_bounds(w + 24, s->extent, k.left, k.top, k.right, k.bottom);
        w += LINE_CELL;
    }
    /* Then its turned cells' bends, in order: place and anchor relative to the extent's left and
     * top (modulo 2^64, as bounds are), axes as they are. */
    for (size_t i = 0; s->bends && i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&e->edit, c.cell + i, &k));
        if (k.bent)
        {
            litryn_native_edit_bend b;
            TRY(litryn_native_edit_bend_get(e->edit.index, c.cell + i, &b));
            for (size_t j = 0; j < 2; ++j)
            {
                b.place[j] = (litryn_i64)((litryn_u64)b.place[j] - (litryn_u64)s->extent[j]);
                b.anchor[j] = (litryn_i64)((litryn_u64)b.anchor[j] - (litryn_u64)s->extent[j]);
            }
            put_bend(w, &b);
            w += BEND;
        }
    }
    return LITRYN_OK;
}

/* How long the caller says unit `unit` is that it has; SIZE_MAX: it has not. */
static size_t held_unit(const litryn_packet_held *held, size_t unit)
{
    return held && held->units && unit < held->count ? held->units[unit] : SIZE_MAX;
}

/* Whether the caller has page `page`'s own unit, `unit`, as it now is. */
static bool held_page(const encoder *e, const litryn_packet_held *held, size_t page, size_t unit)
{
    const unsigned char *bytes;
    const size_t length = page_unit(e, page, &bytes);
    if (held_unit(held, unit) == SIZE_MAX)
    {
        return false;
    }
    const litryn_packet_bytes *was = held->pages ? &held->pages[page] : NULL;
    return !was || (was->data && was->length == length && !memcmp(was->data, bytes, length));
}

/* How many bytes the units of a page's runs take, and those of its lines. */
static litryn_result page_size(const encoder *e, const page_cursor *at, const page_cursor *end,
                               size_t cap, size_t *runs, size_t *lines)
{
    *runs = *lines = 0;
    TRY(add(runs, end->line - at->line, line_entry(e->d.framed), cap));
    TRY(add(lines, end->region - at->region, LINE_REGION, cap));
    TRY(add(lines, end->contributor - at->contributor, 4u, cap));
    TRY(add(lines, end->cell - at->cell, LINE_CELL, cap));
    return add(lines, end->bent - at->bent, BEND, cap);
}

/* How many bytes of the page's runs' and lines' units are wanted, from unit `unit` on, the lines'
 * taking `lines` together: what the caller has is as long as that is, or it is of another page. */
static litryn_result page_wanted(const encoder *e, const litryn_packet_held *held, size_t page,
                                 page_cursor *at, const page_cursor *end, size_t unit, size_t lines,
                                 size_t *wanted)
{
    const litryn_page_lines *rows = page_rows(e, page);
    const size_t runs = page_runs(e, page, end->line - at->line);
    bool lines_wanted = false;
    at->wanted = false;
    *wanted = 0;
    for (size_t k = 0; k < runs; ++k)
    {
        const size_t count = rows ? rows->runs[k].count : end->line - at->line;
        const size_t length = count * line_entry(e->d.framed);
        const size_t own = held_unit(held, unit++);
        REQUIRE(own == SIZE_MAX || own == length);
        at->wanted |= own == SIZE_MAX;
        *wanted += own == SIZE_MAX ? length : 0;
        for (size_t i = 0; i < count; ++i)
        {
            const size_t line = held_unit(held, unit++);
            REQUIRE(line == SIZE_MAX || line <= lines);
            lines_wanted |= line == SIZE_MAX;
            lines -= line == SIZE_MAX ? 0 : line;
        }
    }
    REQUIRE(lines_wanted || !lines);
    at->wanted |= lines_wanted;
    *wanted += lines;
    return LITRYN_OK;
}

/* A unit of `length` bytes more in the packet, in `out` or left out of it. */
static litryn_result put_end(encoder *e, size_t length, bool made)
{
    if (made)
    {
        REQUIRE(length <= e->out->capacity - e->out->length);
        e->out->length += length;
        ++e->counted.encoded;
    }
    else
    {
        ++e->counted.walked;
    }
    e->logical += length;
    return litryn_vector_append(e->ends, &e->logical, 1);
}

/* Page `page`'s units, its own the packet's `unit`th after the first two, those the caller has
 * left out. */
static litryn_result put_page(encoder *e, const litryn_packet_held *held, size_t page,
                              const page_cursor *at, const page_cursor *end, bool written,
                              size_t unit)
{
    unsigned char *const out = e->out->data;
    const litryn_page_lines *rows = page_rows(e, page);
    const size_t runs = page_runs(e, page, end->line - at->line);
    const unsigned char *own;
    const size_t length = page_unit(e, page, &own);
    if (written)
    {
        REQUIRE(length <= e->out->capacity - e->out->length);
        memcpy(out + e->out->length, own, length);
    }
    TRY(put_end(e, length, written));
    ++unit;
    if (at->wanted)
    {
        TRY(scan_page(e, page, at, end));
        TRY(page_numbers(e, page, at, end->line));
    }
    const line_scan *s = e->scans.data;
    page_cursor c = *at;
    for (size_t k = 0, line = 0; k < runs; ++k)
    {
        const size_t count = rows ? rows->runs[k].count : end->line - at->line;
        const size_t entries = count * line_entry(e->d.framed);
        const bool run_wanted = held_unit(held, unit++) == SIZE_MAX;
        if (run_wanted)
        {
            REQUIRE(entries <= e->out->capacity - e->out->length);
            TRY(put_run(out + e->out->length, e, page, k, line, count));
        }
        TRY(put_end(e, entries, run_wanted));
        for (size_t i = 0; i < count; ++i, ++line)
        {
            const size_t has = held_unit(held, unit++);
            const size_t n = at->wanted ? line_bytes(&s[line]) : has;
            REQUIRE(has == SIZE_MAX || has == n);
            if (has == SIZE_MAX)
            {
                REQUIRE(n <= e->out->capacity - e->out->length);
                TRY(put_line(out + e->out->length, e, c, &s[line]));
            }
            TRY(put_end(e, n, has == SIZE_MAX));
            if (at->wanted)
            {
                c.region += s[line].regions;
                c.contributor += s[line].contributors;
                c.cell += s[line].cells;
            }
        }
    }
    return LITRYN_OK;
}

/* The packet's first two units: identity and counts, then the written texts. */
static litryn_result put_texts(encoder *e, size_t total)
{
    const litryn_inspection_descriptors *d = &e->d;
    unsigned char *p = e->out->data;
    memset(p, 0, LITRYN_NATIVE_PACKET_HEAD);
    memcpy(p, PACKET_MAGIC, 8);
    const litryn_u64 h[] = {total,
                            d->identity.frame,
                            d->identity.resources,
                            d->identity.evaluation,
                            d->identity.source,
                            d->identity.revision,
                            d->identity.source_length,
                            d->pages,
                            d->lines,
                            d->clusters,
                            d->component_count,
                            d->region_count,
                            d->contributor_count,
                            d->edit_target_count,
                            e->cells.count,
                            d->framed ? 1u : 0u,
                            e->cells.bent,
                            e->written,
                            e->copy_frame};
    for (size_t i = 0; i < sizeof(h) / sizeof(*h); ++i)
    {
        put(p + 8 + i * 8, h[i]);
    }
    unsigned char *counts = p + LITRYN_NATIVE_PACKET_HEAD;
    unsigned char *tree = counts + e->written * TEXT_ENTRY;
    const litryn_u64 *frames = e->frames.data;
    size_t component = 0;
    for (size_t t = 0; t < e->written; ++t, counts += TEXT_ENTRY)
    {
        TRY(put_text(counts, tree, d->components, component, &e->texts[t], frames[t]));
        tree += e->texts[t].components * COMPONENT_ENTRY;
        component += e->texts[t].components;
    }
    e->out->length = (size_t)(tree - p);
    e->counted.encoded += 1 + e->written + component;
    return LITRYN_OK;
}

/* The texts, what each written one's numbers start from, and the bytes of their unit. */
static litryn_result encoder_texts(encoder *e, size_t cap, size_t *bytes)
{
    const litryn_inspection_descriptors *d = &e->d;
    e->whole = (litryn_inspection_text){.lines = d->lines,
                                        .targets = d->edit_target_count,
                                        .components = d->component_count,
                                        .page = SIZE_MAX};
    e->texts = d->text_count ? d->texts : &e->whole;
    e->text_count = d->text_count ? d->text_count : 1;
    while (e->written < e->text_count && e->texts[e->written].page == SIZE_MAX)
    {
        ++e->written;
    }
    REQUIRE(e->written < SIZE_MAX / NUMBERS);
    const litryn_u64 none = 0;
    TRY(litryn_vector_reserve(&e->last, e->written * NUMBERS));
    TRY(litryn_vector_reserve(&e->frames, e->written));
    for (size_t t = 0; t < e->written; ++t)
    {
        litryn_u64 last[NUMBERS];
        memcpy(last, e->counted_texts, sizeof(last));
        last[NUMBER_FRAME] = UINT64_MAX;
        TRY(litryn_vector_append(&e->last, last, NUMBERS));
        TRY(litryn_vector_append(&e->frames, &none, 1));
        count_text(e->counted_texts, &e->texts[t]);
    }
    e->next_copy = e->written;
    *bytes = 0;
    const litryn_u64 components = e->counted_texts[NUMBER_COMPONENT];
    REQUIRE(components <= d->component_count);
    TRY(add(bytes, e->written, TEXT_ENTRY, cap));
    return add(bytes, (size_t)components, COMPONENT_ENTRY, cap);
}

/* The packet in two passes over its pages: first every page's own unit and what the others of it
 * take, from the segments' extents alone; then the units that are wanted, into bytes reserved
 * once. `first`: the packet's first two units too. */
static litryn_result encode(encoder *e, const litryn_packet_held *held, bool first, size_t cap,
                            page_cursor *cursors, bool *written)
{
    const litryn_inspection_descriptors *d = &e->d;
    size_t texts;
    TRY(encoder_texts(e, cap, &texts));
    size_t room = 0;
    TRY(add(&room, d->pages, PAGE_HEAD, SIZE_MAX));
    TRY(add(&room, d->framed ? d->rows->run_count : d->pages, RUN_ENTRY, SIZE_MAX));
    TRY(add(&room, e->text_count - e->written, TEXT_ENTRY, SIZE_MAX));
    TRY(add(&room, d->component_count - (size_t)e->counted_texts[NUMBER_COMPONENT], COMPONENT_ENTRY,
            SIZE_MAX));
    TRY(litryn_vector_reserve_exact(&e->pages, room));
    size_t total = LITRYN_NATIVE_PACKET_HEAD + texts;
    size_t wanted = first ? total : 0;
    size_t unit = 0; /* The page's own, after the first two. */
    cursors[0] = (page_cursor){0};
    for (size_t page = 0; page < d->pages; ++page)
    {
        page_cursor *at = &cursors[page];
        page_cursor *end = at + 1;
        size_t runs;
        size_t lines;
        size_t some;
        TRY(page_extent(e, page, at, end));
        TRY(put_page_unit(e, page, at, end->line));
        const size_t length = e->page_ends[page] - (page ? e->page_ends[page - 1] : 0);
        written[page] = !held_page(e, held, page, unit);
        REQUIRE(written[page] || held_unit(held, unit) == length);
        e->counted.compared += held && held->pages;
        TRY(page_size(e, at, end, cap, &runs, &lines));
        TRY(add(&total, length, 1, cap));
        TRY(add(&total, runs, 1, cap));
        TRY(add(&total, lines, 1, cap));
        TRY(page_wanted(e, held, page, at, end, unit + 1, lines, &some));
        wanted += (written[page] ? length : 0) + some;
        unit += 1 + page_runs(e, page, end->line - at->line) + (end->line - at->line);
    }
    const page_cursor *last = &cursors[d->pages];
    REQUIRE(last->line == d->lines && last->region == d->region_count &&
            last->contributor == d->contributor_count && last->cell == e->cells.count &&
            last->bent == e->cells.bent && e->next_copy == e->text_count &&
            e->counted_texts[NUMBER_ORDER] == d->lines &&
            e->counted_texts[NUMBER_TARGET] == d->edit_target_count &&
            e->counted_texts[NUMBER_COMPONENT] == d->component_count &&
            (!held || !held->units || held->count == unit));
    TRY(litryn_vector_reserve_exact(e->out, wanted));
    TRY(litryn_vector_reserve_exact(e->ends, 2 + unit));
    TRY(first ? put_texts(e, total) : LITRYN_OK);
    const size_t before[2] = {LITRYN_NATIVE_PACKET_HEAD, LITRYN_NATIVE_PACKET_HEAD + texts};
    TRY(litryn_vector_append(e->ends, before, 2));
    e->logical = before[1];
    for (size_t page = 0; page < d->pages; ++page)
    {
        TRY(put_page(e, held, page, &cursors[page], &cursors[page + 1], written[page],
                     e->ends->length - 2));
    }
    REQUIRE(e->out->length == wanted && e->logical == total);
    return LITRYN_OK;
}

static litryn_result segments(litryn_allocator a, const litryn_native_inspection *v,
                              const litryn_native_edit *edit, const litryn_packet_held *held,
                              bool first, size_t cap, litryn_vector *out, litryn_vector *ends,
                              litryn_packet_report *report)
{
    REQUIRE(out && ends && cap);
    encoder e = {.inspection = {.inspection = v}, .edit = {.index = edit}};
    size_t flat;
    TRY(litryn_packet_descriptors(v, edit, cap, &e.d, &e.cells, &flat));
    const size_t pages = e.d.pages;
    if (pages > SIZE_MAX / sizeof(page_cursor) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_inspection_view view;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(v, &view, &work));
    e.region_segments = view.segment_count;
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    page_cursor *cursors = NULL;
    bool *written = report ? report->written : NULL;
    bool *own_written = NULL;
    e.out = &bytes;
    e.ends = &offsets;
    litryn_result s = litryn_vector_init(&bytes, a, 1, 1);
#define VECTOR(vector, T) \
    s = s == LITRYN_OK ? litryn_vector_init(vector, a, sizeof(T), _Alignof(T)) : s
#define ARRAY(ptr, count, T) \
    s = s == LITRYN_OK && (count) \
            ? litryn_allocate(a, (count) * sizeof(T), _Alignof(T), (void **)&(ptr)) \
            : s
    VECTOR(&offsets, size_t);
    VECTOR(&e.pages, unsigned char);
    VECTOR(&e.last, litryn_u64);
    VECTOR(&e.frames, litryn_u64);
    VECTOR(&e.copies, page_copy);
    VECTOR(&e.numbers, litryn_packet_numbers);
    VECTOR(&e.scans, line_scan);
    ARRAY(cursors, pages + 1, page_cursor);
    ARRAY(e.page_ends, pages, size_t);
    ARRAY(own_written, written ? 0 : pages, bool);
#undef VECTOR
#undef ARRAY
    if (s == LITRYN_OK)
    {
        s = encode(&e, held, first, cap, cursors, written ? written : own_written);
    }
    if (s == LITRYN_OK && report && report->counted)
    {
        litryn_stage_count_add(report->counted, &e.counted);
    }
    litryn_deallocate(a, own_written, pages * sizeof(*own_written), _Alignof(bool));
    litryn_deallocate(a, e.page_ends, pages * sizeof(*e.page_ends), _Alignof(size_t));
    litryn_deallocate(a, cursors, (pages + 1) * sizeof(*cursors), _Alignof(page_cursor));
    litryn_vector_destroy(&e.scans);
    litryn_vector_destroy(&e.numbers);
    litryn_vector_destroy(&e.copies);
    litryn_vector_destroy(&e.frames);
    litryn_vector_destroy(&e.last);
    litryn_vector_destroy(&e.pages);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        litryn_vector_destroy(&offsets);
        return s;
    }
    *out = bytes;
    *ends = offsets;
    return LITRYN_OK;
}

size_t litryn_packet_page_unit(const litryn_page_rows *rows, size_t page)
{
    if (page >= rows->page_count)
    {
        return rows->page_count + rows->run_count + rows->line_count;
    }
    const size_t runs = rows->runs ? (size_t)(rows->pages[page].runs - rows->runs) : 0;
    return page + runs + rows->pages[page].first_line;
}

litryn_result litryn_native_inspection_segments(litryn_allocator a,
                                                const litryn_native_inspection *v,
                                                const litryn_native_edit *edit,
                                                const litryn_packet_held *held, size_t cap,
                                                litryn_vector *out, litryn_vector *ends,
                                                litryn_packet_report *report)
{
    return segments(a, v, edit, held, true, cap, out, ends, report);
}

litryn_result litryn_native_inspection_restore_units(litryn_allocator a,
                                                     const litryn_native_inspection *v,
                                                     const litryn_native_edit *edit,
                                                     const litryn_packet_held *held, size_t cap,
                                                     litryn_vector *out, litryn_vector *ends)
{
    return segments(a, v, edit, held, false, cap, out, ends, NULL);
}
