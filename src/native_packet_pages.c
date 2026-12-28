/* The publication packet's writer: its texts, then each page's own unit, by what the runs before it
 * have come to, and those of its runs and their lines, by their records alone (OUTPUT, publication
 * packet). */
#include "native_packet_internal.h"
#include <string.h>

/* Where a page's records start among the publication's, and the segments of both indexes that hold
 * them. */
typedef struct page_cursor
{
    size_t line, run, region, contributor, cell, bent;
    size_t region_segment, region_segments, cell_segment, cell_segments;
} page_cursor;

/* One line's records: where they start, how many there are, their extent and the smallest of each
 * number they have. */
typedef struct line_scan
{
    size_t region, contributor, cell;
    size_t regions, contributors, cells, bends;
    litryn_i64 extent[4];
    litryn_u64 low[NUMBERS]; /* UINT64_MAX: none has one. */
    /* The names both chunks give the line's records (litryn_record_line_name), and whether these
     * tell all of them. */
    litryn_u64 name[2];
    bool named;
} line_scan;

struct litryn_packet_writer
{
    litryn_allocator allocator;
    litryn_inspection_descriptors d;
    litryn_native_edit_view cells;
    litryn_inspection_reader inspection;
    litryn_native_edit_reader edit;
    size_t region_segments;
    page_cursor *cursors; /* One a page, and where the last one's records end. */
    size_t length;        /* The packet's. */
    litryn_vector head;   /* Its first two units. */
    /* Every page's own unit, and every page's name (litryn_packet_writing), each one after another,
     * and where each ends; and where each run's word ends in its page's name. */
    litryn_vector own, names, words;
    size_t *own_ends, *name_ends;
    /* The page read last, SIZE_MAX for none: the numbers of its runs, its lines' records, and both
     * as the writer's reader is shown them. */
    size_t page;
    litryn_vector numbers; /* litryn_packet_numbers. */
    litryn_vector scans;   /* line_scan. */
    litryn_vector runs;    /* litryn_packet_run. */
    litryn_vector lines;   /* litryn_packet_line. */
    litryn_vector unit;    /* The bytes of the unit asked for last. */
};

/* What each number has come to in some runs, one after another: UINT64_MAX before the first that
 * has it, unless it is known where it starts; and the smallest that one has. */
typedef struct run_numbers
{
    litryn_u64 last[NUMBERS], first[NUMBERS];
} run_numbers;

/* One of a page's copies of a repeated text: its place among those the page lists, from one on
 * (zero: it counts nothing and is not listed), and its runs' numbers, which start where the texts
 * before it end, but for its frame. */
typedef struct page_copy
{
    size_t listed;
    run_numbers numbers;
} page_copy;

/* What the pages' own units are made from, page after page. */
typedef struct opening
{
    litryn_packet_writer *w;
    size_t cap;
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
    /* Each written text's numbers in the runs so far, those of its lines of each flow apart
     * (run_numbers, LITRYN_PAGE_FLOWS a text): an edit moves a text's own and its notes' unalike.
     * The text's start where those of the texts before it end, but for its frame. Clusters are
     * counted through every text together. */
    litryn_vector counts;
    litryn_u64 cluster;
    size_t text;          /* The last run's of a written text. */
    litryn_vector copies; /* page_copy, the page's. */
    litryn_vector parts;  /* litryn_packet_part, of the page's runs. */
    litryn_vector ends;   /* How many of them there are up to each run's last. */
    litryn_stage_count counted;
} opening;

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
static const litryn_page_lines *page_rows(const litryn_packet_writer *w, size_t page)
{
    return w->d.framed ? &w->d.rows->pages[page] : NULL;
}

/* How many lines a page's run k has: unframed, its lines are one run. */
static size_t run_lines(const litryn_packet_writer *w, size_t page, size_t k)
{
    const litryn_page_lines *rows = page_rows(w, page);
    return rows ? rows->runs[k].count : w->cursors[page + 1].line - w->cursors[page].line;
}

static size_t page_runs(const litryn_packet_writer *w, size_t page)
{
    return w->cursors[page + 1].run - w->cursors[page].run;
}

/* Page `page`'s segments from its cursor on, which gains them, and where the next page's records
 * start: a page's records are its segments', in the order of its lines. */
static litryn_result page_extent(const litryn_packet_writer *w, size_t page)
{
    page_cursor *at = &w->cursors[page];
    page_cursor *next = at + 1;
    size_t line = at->line; /* After the last line with a record. */
    *next = *at;
    for (; next->region_segment < w->region_segments; ++next->region_segment)
    {
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(w->inspection.inspection, next->region_segment, &g));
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
    for (; next->cell_segment < w->cells.segment_count; ++next->cell_segment)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(w->edit.index, next->cell_segment, &g));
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
    const litryn_page_lines *rows = page_rows(w, page);
    next->line = rows ? at->line + rows->count : page + 1 == w->d.pages ? w->d.lines : line;
    next->run = at->run + (rows ? rows->run_count : next->line != at->line);
    REQUIRE(line <= next->line && next->line <= w->d.lines);
    return LITRYN_OK;
}

/* The numbers of the page's records run by run, into w->numbers; optional `parts` gains the parts
 * its records are in, `ends` how many there are up to each run's last. */
static litryn_result page_numbers(litryn_packet_writer *w, size_t page, litryn_vector *parts,
                                  litryn_vector *ends)
{
    const page_cursor *at = &w->cursors[page];
    const litryn_page_lines *rows = page_rows(w, page);
    const size_t runs = page_runs(w, page);
    TRY(litryn_vector_reserve(&w->numbers, runs ? runs : 1));
    litryn_packet_numbers *n = w->numbers.data;
    litryn_packet_number_cursor c = {.inspection = w->inspection.inspection,
                                     .edit = w->edit.index,
                                     .region_segment = at->region_segment,
                                     .regions_left = at->region_segments,
                                     .cell_segment = at->cell_segment,
                                     .cells_left = at->cell_segments,
                                     .parts = parts};
    for (size_t k = 0; k < runs; ++k)
    {
        const litryn_line_run *run = rows ? &rows->runs[k] : NULL;
        const size_t lines = run_lines(w, page, k);
        const size_t first = at->line + (run ? run->first : 0);
        TRY(litryn_packet_numbers_read(&c, first + lines, &n[k]));
        const litryn_u64 order = run ? run->order : at->line;
        const litryn_u64 frame = run ? run->frame : 0;
        litryn_packet_numbers_add(&n[k], NUMBER_ORDER, order, order + lines - 1);
        litryn_packet_numbers_add(&n[k], NUMBER_FRAME, frame, frame);
        TRY(parts ? litryn_vector_append(ends, &parts->length, 1) : LITRYN_OK);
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

/* The frames of the page's copies, each as its entry says it, from `at` on: less the last copy's
 * before it, so that a page's say the same whatever other frames the publication has. */
static litryn_result put_copy_frames(opening *o, unsigned char *at, size_t first_copy)
{
    const page_copy *copies = o->copies.data;
    litryn_u64 *next = &o->counted_texts[NUMBER_FRAME];
    for (size_t i = 0; i < o->copies.length; ++i)
    {
        if (o->texts[first_copy + i].lines)
        {
            const litryn_u64 frame = copies[i].numbers.first[NUMBER_FRAME];
            REQUIRE(copies[i].numbers.last[NUMBER_FRAME] != UINT64_MAX);
            if (!o->copy_placed)
            {
                o->copy_placed = true;
                *next = o->copy_frame = frame;
            }
            put32(at + (copies[i].listed - 1) * TEXT_ENTRY + 16, (litryn_u32)(frame - *next));
            *next = frame + 1;
        }
    }
    return LITRYN_OK;
}

/* The numbers of written text `text`'s lines of flow `flow`. */
static run_numbers *written_numbers(opening *o, size_t text, size_t flow)
{
    return (run_numbers *)o->counts.data + text * LITRYN_PAGE_FLOWS + flow;
}

/* A run's numbers at `at`, each less the largest that `of`, those it is counted among, came to. */
static void put_numbers(unsigned char *at, opening *o, const litryn_packet_numbers *n,
                        run_numbers *of)
{
    for (size_t i = 0; i < NUMBERS; ++i)
    {
        litryn_u64 *last = i == NUMBER_CLUSTER ? &o->cluster : &of->last[i];
        const bool has = litryn_packet_numbers_have(n, i);
        if (has && *last == UINT64_MAX)
        {
            *last = of->first[i] = n->low[i];
        }
        put(at + i * 8, has ? n->low[i] - *last : 0);
        *last = has ? n->high[i] : *last;
    }
}

/* The page's own unit: its box, how many lines, runs and copies it has, what each copy counts, and
 * of each run whose it is, its lines and its smallest numbers, each less the largest its text's
 * runs of its flow before it have. The same bytes then mean that the page's records are to be read
 * as before, wherever the publication's others have moved. */
static litryn_result put_page_unit(opening *o, size_t page)
{
    litryn_packet_writer *w = o->w;
    const litryn_page_lines *rows = page_rows(w, page);
    const size_t lines = w->cursors[page + 1].line - w->cursors[page].line;
    const size_t runs = page_runs(w, page);
    const litryn_packet_numbers *n = w->numbers.data;
    const size_t first_copy = o->next_copy;
    size_t listed = 0;
    size_t components = 0;
    litryn_vector_clear(&o->copies);
    size_t of = first_copy;
    litryn_u64 first = o->counted_texts[NUMBER_COMPONENT];
    for (; of < o->text_count && o->texts[of].page == page; ++of)
    {
        const litryn_inspection_text *t = &o->texts[of];
        page_copy copy = {.listed = copy_listed(t) ? ++listed : 0};
        memcpy(copy.numbers.last, o->counted_texts, sizeof(copy.numbers.last));
        copy.numbers.last[NUMBER_FRAME] = UINT64_MAX;
        TRY(litryn_vector_append(&o->copies, &copy, 1));
        count_text(o->counted_texts, t);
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
    REQUIRE(bytes <= w->own.capacity - w->own.length); /* Reserved for every page. */
    unsigned char *at = (unsigned char *)w->own.data + w->own.length;
    litryn_packet_put_box(at, &w->d.page_boxes[page]);
    at += PAGE_BOX;
    put32(at, (litryn_u32)lines);
    put32(at + 4, (litryn_u32)runs);
    put32(at + 8, (litryn_u32)listed);
    put32(at + 12, (litryn_u32)components);
    at += PAGE_COUNTS;
    unsigned char *const listing = at;
    unsigned char *tree = at + listed * TEXT_ENTRY;
    for (; o->next_copy < of; ++o->next_copy)
    {
        const litryn_inspection_text *t = &o->texts[o->next_copy];
        if (copy_listed(t))
        {
            TRY(put_text(at, tree, w->d.components, (size_t)first, t, 0));
            at += TEXT_ENTRY;
            tree += t->components * COMPONENT_ENTRY;
        }
        first += t->components;
    }
    at = tree;
    page_copy *copies = o->copies.data;
    for (size_t k = 0; k < runs; ++k, at += RUN_ENTRY)
    {
        const size_t text = rows ? rows->runs[k].text : 0;
        const size_t flow = rows ? rows->runs[k].flow : LITRYN_PAGE_FLOW_TEXT;
        REQUIRE((text < o->written || (text >= first_copy && text < of)) &&
                flow < LITRYN_PAGE_FLOWS);
        page_copy *copy = text < o->written ? NULL : &copies[text - first_copy];
        if (n[k].high[NUMBER_FRAME] >= NONE32)
        {
            return LITRYN_ERROR_LIMIT;
        }
        put32(at, copy ? 0 : (litryn_u32)(text - o->text));
        put32(at + 4, copy ? (litryn_u32)copy->listed : 0);
        put32(at + 8, (litryn_u32)run_lines(w, page, k));
        put32(at + 12, (litryn_u32)flow);
        o->text = copy ? o->text : text;
        put_numbers(at + RUN_NUMBERS, o, &n[k],
                    copy ? &copy->numbers : written_numbers(o, text, flow));
    }
    TRY(put_copy_frames(o, listing, first_copy));
    w->own.length += bytes;
    w->own_ends[page] = w->own.length;
    o->counted.walked += 1 + runs;
    return LITRYN_OK;
}

/* What the run's units are made from, after the page's name so far: its boxes and the parts its
 * records are in, by the numbers of their chunks, and how those stand to one another and on the
 * page. *named is false where a chunk has no number. */
static litryn_result put_word(opening *o, size_t page, size_t k, bool *named)
{
    litryn_packet_writer *w = o->w;
    const litryn_line_run *run = &page_rows(w, page)->runs[k];
    const size_t line = w->cursors[page].line + run->first;
    const size_t *ends = o->ends.data;
    const size_t first = k ? ends[k - 1] : 0;
    const litryn_packet_part *parts = o->parts.data;
    const litryn_packet_numbers *n = (const litryn_packet_numbers *)w->numbers.data + k;
    const litryn_u64 boxes[] = {litryn_page_line_boxes_id(run->chunk), litryn_line_run_place(run),
                                run->count, ends[k] - first};
    TRY(litryn_vector_append(&w->names, boxes, sizeof(boxes)));
    *named = *named && boxes[0];
    for (size_t i = first; i < ends[k]; ++i)
    {
        const litryn_packet_part *p = &parts[i];
        litryn_u64 place[6 + NUMBERS - NUMBER_CLUSTER] = {
            p->chunk, p->first, p->count, (litryn_u64)p->x, (litryn_u64)p->y, p->line - line};
        for (size_t j = NUMBER_CLUSTER; j < NUMBERS; ++j)
        {
            place[6 + j - NUMBER_CLUSTER] = p->has >> j & 1u ? p->base[j] - n->low[j] : 0;
        }
        TRY(litryn_vector_append(&w->names, place, sizeof(place)));
        *named = *named && p->chunk;
    }
    return litryn_vector_append(&w->words, &w->names.length, 1);
}

/* The page's name: its own unit, then its runs' words. One that has a run without has none, nor
 * have its runs. */
static litryn_result put_name(opening *o, size_t page)
{
    litryn_packet_writer *w = o->w;
    const size_t start = w->names.length;
    const size_t from = page ? w->own_ends[page - 1] : 0;
    bool named = w->d.framed;
    TRY(litryn_vector_append(&w->names, (const unsigned char *)w->own.data + from,
                             w->own_ends[page] - from));
    for (size_t k = 0; named && k < page_runs(w, page); ++k)
    {
        TRY(put_word(o, page, k, &named));
    }
    if (!named)
    {
        w->names.length = start;
        w->words.length = w->cursors[page].run;
        for (size_t k = 0; k < page_runs(w, page); ++k)
        {
            TRY(litryn_vector_append(&w->words, &start, 1));
        }
    }
    w->name_ends[page] = w->names.length;
    return LITRYN_OK;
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

/* The scan of a line whose records start at c, with none of them yet. */
static line_scan scan_none(const page_cursor *c)
{
    line_scan s = {.region = c->region, .contributor = c->contributor, .cell = c->cell};
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        s.low[k] = UINT64_MAX;
    }
    return s;
}

/* line_scan from the chunks' line tables, its records unread: *done is false when a table does not
 * hold the line's records whole (a part of them in another segment, or no table), or they break the
 * order the read checks. */
static litryn_result measured(litryn_packet_writer *w, const page_cursor *end, size_t line,
                              line_scan *s, bool *any, bool *done)
{
    *done = false;
    s->named = true;
    if (s->region < end->region)
    {
        TRY(litryn_inspection_reader_seek(&w->inspection, s->region, false));
        const litryn_inspection_segment *g = w->inspection.regions;
        const size_t at = s->region - g->first_region;
        if (litryn_inspection_segment_line(g, at) == line)
        {
            litryn_inspection_line_run run;
            if (!litryn_inspection_segment_line_run(g, at, &run) || !run.tiled ||
                run.first_contributor != s->contributor ||
                run.contributor_count > end->contributor - s->contributor)
            {
                return LITRYN_OK;
            }
            const size_t count = run.end - at;
            if (count > end->region - s->region)
            {
                return LITRYN_OK;
            }
            if (run.end == g->region_count && count < end->region - s->region)
            {
                /* The next segment may hold more of the line. */
                litryn_inspection_region next;
                TRY(litryn_inspection_read_region(&w->inspection, s->region + count, &next));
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
            s->name[0] = run.name;
            s->named = run.name != 0;
        }
    }
    if (s->cell < end->cell)
    {
        TRY(litryn_native_edit_reader_seek(&w->edit, s->cell));
        const litryn_native_edit_segment *g = w->edit.current;
        const size_t at = s->cell - g->first_cell;
        if (litryn_native_edit_segment_cell(g, at).line == line)
        {
            litryn_native_edit_line_measure m;
            if (!litryn_native_edit_segment_line_measure(g, at, &m))
            {
                return LITRYN_OK;
            }
            const size_t count = m.end - at;
            if (count > end->cell - s->cell)
            {
                return LITRYN_OK;
            }
            if (m.end == g->count && count < end->cell - s->cell)
            {
                litryn_native_edit_cell next;
                TRY(litryn_native_edit_read(&w->edit, s->cell + count, &next));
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
            s->name[1] = m.name;
            s->named = s->named && m.name;
        }
    }
    *done = true;
    return LITRYN_OK;
}

/* The records of line `line` from cursor c: its regions while theirs is this line, their
 * contributors (which follow the regions in order), then its cells. A page's records are in line
 * order, so its lines take every one of them. */
static litryn_result scan_line(litryn_packet_writer *w, size_t page, const page_cursor *c,
                               const page_cursor *end, size_t line, line_scan *out)
{
    line_scan s = scan_none(c);
    bool any = false;
    /* From the line tables when they hold the line whole; else read, from nothing. */
    bool done = false;
    TRY(measured(w, end, line, &s, &any, &done));
    if (!done)
    {
        s = scan_none(c);
        any = false;
    }
    for (size_t i = c->region; !done && i < end->region; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&w->inspection, i, &r));
        if (r.line != line)
        {
            break;
        }
        REQUIRE(r.first_contributor == c->contributor + s.contributors &&
                r.contributor_count <= end->contributor - c->contributor - s.contributors);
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
            TRY(litryn_inspection_read_contributor(&w->inspection, r.first_contributor + k,
                                                   &component));
            lowest(&s, NUMBER_COMPONENT, component);
        }
        s.contributors += r.contributor_count;
        ++s.regions;
    }
    for (size_t i = c->cell; !done && i < end->cell; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&w->edit, i, &k));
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
    const litryn_page_lines *rows = page_rows(w, page);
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

/* Each line of the page scanned, the page's records checked to be its lines' exactly. */
static litryn_result scan_page(litryn_packet_writer *w, size_t page)
{
    page_cursor c = w->cursors[page];
    const page_cursor *end = &w->cursors[page + 1];
    const size_t lines = end->line - c.line;
    TRY(litryn_vector_reserve(&w->scans, lines ? lines : 1));
    line_scan *s = w->scans.data;
    for (size_t i = 0; i < lines; ++i)
    {
        TRY(scan_line(w, page, &c, end, c.line + i, &s[i]));
        c.region += s[i].regions;
        c.contributor += s[i].contributors;
        c.cell += s[i].cells;
    }
    REQUIRE(c.region == end->region && c.contributor == end->contributor && c.cell == end->cell);
    return LITRYN_OK;
}

/* The page's runs and lines, as the reader is shown them. */
static litryn_result page_read(litryn_packet_writer *w, size_t page)
{
    if (w->page == page)
    {
        return LITRYN_OK;
    }
    w->page = SIZE_MAX;
    const page_cursor *at = &w->cursors[page];
    const size_t lines = at[1].line - at->line;
    const size_t runs = page_runs(w, page);
    TRY(scan_page(w, page));
    TRY(page_numbers(w, page, NULL, NULL));
    TRY(litryn_vector_reserve(&w->lines, lines ? lines : 1));
    TRY(litryn_vector_reserve(&w->runs, runs ? runs : 1));
    const line_scan *s = w->scans.data;
    litryn_packet_line *line = w->lines.data;
    for (size_t i = 0; i < lines; ++i)
    {
        line[i] = (litryn_packet_line){
            .length = line_bytes(&s[i]), .name = {s[i].name[0], s[i].name[1]}, .named = s[i].named};
    }
    litryn_packet_run *run = w->runs.data;
    const size_t *words = w->words.data;
    const size_t named = w->name_ends[page] - (page ? w->name_ends[page - 1] : 0);
    size_t word = w->name_ends[page] - named +
                  (named ? w->own_ends[page] - (page ? w->own_ends[page - 1] : 0) : 0);
    size_t first = 0;
    for (size_t k = 0; k < runs; ++k)
    {
        const size_t end = words[at->run + k];
        const size_t count = run_lines(w, page, k);
        run[k] = (litryn_packet_run){.length = count * line_entry(w->d.framed),
                                     .word = (const unsigned char *)w->names.data + word,
                                     .word_length = end - word,
                                     .first = first,
                                     .count = count};
        word = end;
        first += count;
    }
    w->page = page;
    return LITRYN_OK;
}

/* The unit of run k of the page read, at `at`, an entry for each of its lines: its box when framed,
 * its records' extent, its numbers less its run's (page_numbers) and its records' counts. */
static litryn_result put_run(unsigned char *at, const litryn_packet_writer *w, size_t k)
{
    const litryn_page_lines *rows = page_rows(w, w->page);
    const litryn_packet_numbers *n = (const litryn_packet_numbers *)w->numbers.data + k;
    const litryn_packet_run *run = (const litryn_packet_run *)w->runs.data + k;
    const line_scan *s = (const line_scan *)w->scans.data + run->first;
    for (size_t i = 0; i < run->count; ++i, ++s)
    {
        if (rows)
        {
            const litryn_line_box *box = &rows->runs[k].boxes[i];
            put(at, (litryn_u64)box->left);
            put(at + 8, (litryn_u64)box->top);
            put(at + 16, (litryn_u64)box->right);
            put(at + 24, (litryn_u64)box->bottom);
            at += LINE_BOX_ENTRY;
        }
        for (size_t j = 0; j < 4; ++j)
        {
            put(at + j * 8, (litryn_u64)s->extent[j]);
        }
        for (size_t j = NUMBER_CLUSTER; j < NUMBERS; ++j)
        {
            unsigned char *number = at + 32 + (j - NUMBER_CLUSTER) * 4;
            put32(number, 0);
            TRY(s->low[j] == UINT64_MAX ? LITRYN_OK : put_relative(number, s->low[j], n->low[j]));
        }
        put32(at + 52, (litryn_u32)s->regions);
        put32(at + 56, (litryn_u32)s->contributors);
        put32(at + 60, (litryn_u32)s->cells);
        put32(at + 64, (litryn_u32)s->bends);
        at += LINE_ENTRY;
    }
    return LITRYN_OK;
}

/* Bounds relative to an extent: left and top less its own, its right and bottom less theirs.
 * Arithmetic is modulo 2^64, which the reader inverts exactly. */
static void put_bounds(unsigned char *at, const litryn_i64 e[4], litryn_i64 left, litryn_i64 top,
                       litryn_i64 right, litryn_i64 bottom)
{
    put(at, (litryn_u64)left - (litryn_u64)e[0]);
    put(at + 8, (litryn_u64)top - (litryn_u64)e[1]);
    put(at + 16, (litryn_u64)e[2] - (litryn_u64)right);
    put(at + 24, (litryn_u64)e[3] - (litryn_u64)bottom);
}

/* The unit of line i of the page read: its regions, contributors and cells relative to its extent
 * and numbers. */
static litryn_result put_line(unsigned char *at, litryn_packet_writer *w, size_t line)
{
    const line_scan *s = (const line_scan *)w->scans.data + line;
    unsigned char *contributor = at + s->regions * LINE_REGION;
    for (size_t i = 0; i < s->regions; ++i)
    {
        litryn_inspection_region r;
        TRY(litryn_inspection_read_region(&w->inspection, s->region + i, &r));
        put_bounds(at, s->extent, r.left, r.top, r.right, r.bottom);
        put32(at + 32, NONE32);
        TRY(r.cluster == SIZE_MAX ? LITRYN_OK
                                  : put_relative(at + 32, r.cluster, s->low[NUMBER_CLUSTER]));
        TRY(put_relative(at + 36, r.first_contributor, s->contributor));
        TRY(put_relative(at + 40, r.contributor_count, 0));
        put32(at + 44, 0);
        TRY(r.edit_state != LITRYN_INSPECTION_EDIT_TARGET
                ? LITRYN_OK
                : put_relative(at + 44, r.edit_target, s->low[NUMBER_TARGET]));
        put32(at + 48, (litryn_u32)r.kind | (litryn_packet_region_flags(&r) << 8) |
                           ((litryn_u32)r.edit_state << 16));
        at += LINE_REGION;
    }
    for (size_t i = 0; i < s->contributors; ++i)
    {
        size_t component;
        TRY(litryn_inspection_read_contributor(&w->inspection, s->contributor + i, &component));
        TRY(put_relative(contributor, component, s->low[NUMBER_COMPONENT]));
        contributor += 4u;
    }
    at = contributor;
    for (size_t i = 0; i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&w->edit, s->cell + i, &k));
        TRY(put_relative(at, k.target, s->low[NUMBER_TARGET]));
        put32(at + 4, NONE32);
        TRY(k.cluster == SIZE_MAX ? LITRYN_OK
                                  : put_relative(at + 4, k.cluster, s->low[NUMBER_CLUSTER]));
        TRY(put_relative(at + 8, k.start, s->low[NUMBER_PLACE]));
        TRY(put_relative(at + 12, k.length, 0));
        TRY(put_relative(at + 16, k.navigation_group, s->low[NUMBER_GROUP]));
        put32(at + 20, (litryn_u32)litryn_packet_cell_flags(&k));
        put_bounds(at + 24, s->extent, k.left, k.top, k.right, k.bottom);
        at += LINE_CELL;
    }
    /* Then its turned cells' bends, in order: place and anchor relative to the extent's left and
     * top (modulo 2^64, as bounds are), axes as they are. */
    for (size_t i = 0; s->bends && i < s->cells; ++i)
    {
        litryn_native_edit_cell k;
        TRY(litryn_native_edit_read(&w->edit, s->cell + i, &k));
        if (k.bent)
        {
            litryn_native_edit_bend b;
            TRY(litryn_native_edit_bend_get(w->edit.index, s->cell + i, &b));
            for (size_t j = 0; j < 2; ++j)
            {
                b.place[j] = (litryn_i64)((litryn_u64)b.place[j] - (litryn_u64)s->extent[j]);
                b.anchor[j] = (litryn_i64)((litryn_u64)b.anchor[j] - (litryn_u64)s->extent[j]);
            }
            put_bend(at, &b);
            at += BEND;
        }
    }
    return LITRYN_OK;
}

/* Where the notes of each written text that has any start, at `p`: their first run's numbers, less
 * those the text's start from; `p` is NULL to count these texts (*count) alone. */
static litryn_result put_notes(opening *o, unsigned char *p, size_t *count)
{
    litryn_u64 start[NUMBERS] = {0};
    *count = 0;
    for (size_t t = 0; t < o->written; ++t)
    {
        const run_numbers *n = written_numbers(o, t, LITRYN_PAGE_FLOW_NOTES);
        if (n->last[NUMBER_FRAME] != UINT64_MAX)
        {
            ++*count;
            if (p)
            {
                TRY(put_relative(p, t, 0));
                p += 4;
                for (size_t i = 0; i < NUMBERS; ++i)
                {
                    if (i != NUMBER_CLUSTER)
                    {
                        const bool has = n->last[i] != UINT64_MAX;
                        TRY(put_relative(p, has ? n->first[i] : start[i], start[i]));
                        p += 4;
                    }
                }
            }
        }
        count_text(start, &o->texts[t]);
    }
    return LITRYN_OK;
}

/* The packet's first two units: identity and counts, then the written texts. */
static litryn_result put_texts(opening *o)
{
    litryn_packet_writer *w = o->w;
    const litryn_inspection_descriptors *d = &w->d;
    size_t notes = 0;
    TRY(put_notes(o, NULL, &notes));
    TRY(add(&w->length, notes, NOTES_ENTRY, o->cap));
    unsigned char *p = w->head.data;
    memset(p, 0, LITRYN_NATIVE_PACKET_HEAD);
    memcpy(p, PACKET_MAGIC, 8);
    const litryn_u64 h[] = {w->length,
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
                            w->cells.count,
                            d->framed ? 1u : 0u,
                            w->cells.bent,
                            o->written,
                            o->copy_frame,
                            notes};
    for (size_t i = 0; i < sizeof(h) / sizeof(*h); ++i)
    {
        put(p + 8 + i * 8, h[i]);
    }
    unsigned char *counts = p + LITRYN_NATIVE_PACKET_HEAD;
    unsigned char *tree = counts + o->written * TEXT_ENTRY;
    size_t component = 0;
    for (size_t t = 0; t < o->written; ++t, counts += TEXT_ENTRY)
    {
        const run_numbers *n = written_numbers(o, t, LITRYN_PAGE_FLOW_TEXT);
        TRY(put_text(counts, tree, d->components, component, &o->texts[t], n->first[NUMBER_FRAME]));
        tree += o->texts[t].components * COMPONENT_ENTRY;
        component += o->texts[t].components;
    }
    TRY(put_notes(o, tree, &notes));
    w->head.length = (size_t)(tree - p) + notes * NOTES_ENTRY;
    o->counted.encoded += 1 + o->written + component + notes;
    return LITRYN_OK;
}

/* The texts, what each written one's numbers start from, and room for the head's units. */
static litryn_result opening_texts(opening *o)
{
    const litryn_inspection_descriptors *d = &o->w->d;
    o->whole = (litryn_inspection_text){.lines = d->lines,
                                        .targets = d->edit_target_count,
                                        .components = d->component_count,
                                        .page = SIZE_MAX};
    o->texts = d->text_count ? d->texts : &o->whole;
    o->text_count = d->text_count ? d->text_count : 1;
    while (o->written < o->text_count && o->texts[o->written].page == SIZE_MAX)
    {
        ++o->written;
    }
    REQUIRE(o->written < SIZE_MAX / LITRYN_PAGE_FLOWS);
    TRY(litryn_vector_reserve(&o->counts, o->written * LITRYN_PAGE_FLOWS));
    for (size_t t = 0; t < o->written; ++t)
    {
        run_numbers of[LITRYN_PAGE_FLOWS] = {0};
        memset(of[LITRYN_PAGE_FLOW_NOTES].last, 0xff, sizeof(of->last));
        memcpy(of[LITRYN_PAGE_FLOW_TEXT].last, o->counted_texts, sizeof(of->last));
        of[LITRYN_PAGE_FLOW_TEXT].last[NUMBER_FRAME] = UINT64_MAX;
        TRY(litryn_vector_append(&o->counts, of, LITRYN_PAGE_FLOWS));
        count_text(o->counted_texts, &o->texts[t]);
    }
    o->next_copy = o->written;
    const litryn_u64 components = o->counted_texts[NUMBER_COMPONENT];
    REQUIRE(components <= d->component_count);
    size_t bytes = LITRYN_NATIVE_PACKET_HEAD;
    TRY(add(&bytes, o->written, TEXT_ENTRY, o->cap));
    TRY(add(&bytes, (size_t)components, COMPONENT_ENTRY, o->cap));
    o->w->length = bytes;
    /* What the texts' notes take is known once every run is read (put_texts). */
    size_t room = bytes;
    TRY(add(&room, o->written, NOTES_ENTRY, SIZE_MAX));
    return litryn_vector_reserve_exact(&o->w->head, room);
}

/* How many bytes page `page`'s units take, added to the packet's: those of its runs and lines are
 * known by how many there are of each record. */
static litryn_result page_size(opening *o, size_t page)
{
    litryn_packet_writer *w = o->w;
    const page_cursor *at = &w->cursors[page];
    const page_cursor *end = at + 1;
    TRY(add(&w->length, w->own_ends[page] - (page ? w->own_ends[page - 1] : 0), 1, o->cap));
    TRY(add(&w->length, end->line - at->line, line_entry(w->d.framed), o->cap));
    TRY(add(&w->length, end->region - at->region, LINE_REGION, o->cap));
    TRY(add(&w->length, end->contributor - at->contributor, 4u, o->cap));
    TRY(add(&w->length, end->cell - at->cell, LINE_CELL, o->cap));
    return add(&w->length, end->bent - at->bent, BEND, o->cap);
}

/* Every page's own unit and name, from the segments' extents alone, and the packet's first two. */
static litryn_result pages_open(opening *o)
{
    litryn_packet_writer *w = o->w;
    const litryn_inspection_descriptors *d = &w->d;
    TRY(opening_texts(o));
    size_t room = 0;
    TRY(add(&room, d->pages, PAGE_HEAD, SIZE_MAX));
    TRY(add(&room, d->framed ? d->rows->run_count : d->pages, RUN_ENTRY, SIZE_MAX));
    TRY(add(&room, o->text_count - o->written, TEXT_ENTRY, SIZE_MAX));
    TRY(add(&room, d->component_count - (size_t)o->counted_texts[NUMBER_COMPONENT], COMPONENT_ENTRY,
            SIZE_MAX));
    TRY(litryn_vector_reserve_exact(&w->own, room));
    w->cursors[0] = (page_cursor){0};
    for (size_t page = 0; page < d->pages; ++page)
    {
        TRY(page_extent(w, page));
        litryn_vector_clear(&o->parts);
        litryn_vector_clear(&o->ends);
        TRY(page_numbers(w, page, &o->parts, &o->ends));
        TRY(put_page_unit(o, page));
        TRY(put_name(o, page));
        TRY(page_size(o, page));
    }
    const page_cursor *last = &w->cursors[d->pages];
    REQUIRE(last->line == d->lines && last->region == d->region_count &&
            last->contributor == d->contributor_count && last->cell == w->cells.count &&
            last->bent == w->cells.bent && o->next_copy == o->text_count &&
            o->counted_texts[NUMBER_ORDER] == d->lines &&
            o->counted_texts[NUMBER_TARGET] == d->edit_target_count &&
            o->counted_texts[NUMBER_COMPONENT] == d->component_count);
    return put_texts(o);
}

static litryn_result vectors_init(opening *o)
{
    litryn_packet_writer *w = o->w;
    const litryn_allocator a = w->allocator;
#define VECTOR(vector, T) TRY(litryn_vector_init(vector, a, sizeof(T), _Alignof(T)))
    VECTOR(&w->head, unsigned char);
    VECTOR(&w->own, unsigned char);
    VECTOR(&w->names, unsigned char);
    VECTOR(&w->words, size_t);
    VECTOR(&w->numbers, litryn_packet_numbers);
    VECTOR(&w->scans, line_scan);
    VECTOR(&w->runs, litryn_packet_run);
    VECTOR(&w->lines, litryn_packet_line);
    VECTOR(&w->unit, unsigned char);
    VECTOR(&o->counts, run_numbers);
    VECTOR(&o->copies, page_copy);
    VECTOR(&o->parts, litryn_packet_part);
    VECTOR(&o->ends, size_t);
#undef VECTOR
    const size_t pages = w->d.pages;
    if (pages > SIZE_MAX / sizeof(page_cursor) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_allocate(a, (pages + 1) * sizeof(*w->cursors), _Alignof(page_cursor),
                        (void **)&w->cursors));
    TRY(litryn_allocate(a, (pages + 1) * sizeof(size_t), _Alignof(size_t), (void **)&w->own_ends));
    return litryn_allocate(a, (pages + 1) * sizeof(size_t), _Alignof(size_t),
                           (void **)&w->name_ends);
}

litryn_result litryn_packet_writer_open(litryn_allocator a, const litryn_native_inspection *v,
                                        const litryn_native_edit *edit, size_t cap,
                                        litryn_stage_count *counted, litryn_packet_writer **out)
{
    REQUIRE(out && cap);
    litryn_inspection_descriptors d;
    litryn_native_edit_view cells;
    size_t flat;
    TRY(litryn_packet_descriptors(v, edit, cap, &d, &cells, &flat));
    litryn_inspection_view view;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(v, &view, &work));
    litryn_packet_writer *w = NULL;
    TRY(litryn_allocate(a, sizeof(*w), _Alignof(litryn_packet_writer), (void **)&w));
    *w = (litryn_packet_writer){.allocator = a,
                                .d = d,
                                .cells = cells,
                                .inspection = {.inspection = v},
                                .edit = {.index = edit},
                                .region_segments = view.segment_count,
                                .page = SIZE_MAX};
    opening o = {.w = w, .cap = cap};
    litryn_result s = vectors_init(&o);
    s = s == LITRYN_OK ? pages_open(&o) : s;
    litryn_vector_destroy(&o.ends);
    litryn_vector_destroy(&o.parts);
    litryn_vector_destroy(&o.copies);
    litryn_vector_destroy(&o.counts);
    if (s != LITRYN_OK)
    {
        litryn_packet_writer_close(w);
        return s;
    }
    if (counted)
    {
        litryn_stage_count_add(counted, &o.counted);
    }
    *out = w;
    return LITRYN_OK;
}

void litryn_packet_writer_close(litryn_packet_writer *w)
{
    if (!w)
    {
        return;
    }
    const litryn_allocator a = w->allocator;
    const size_t pages = w->d.pages + 1;
    litryn_deallocate(a, w->name_ends, w->name_ends ? pages * sizeof(size_t) : 0, _Alignof(size_t));
    litryn_deallocate(a, w->own_ends, w->own_ends ? pages * sizeof(size_t) : 0, _Alignof(size_t));
    litryn_deallocate(a, w->cursors, w->cursors ? pages * sizeof(*w->cursors) : 0,
                      _Alignof(page_cursor));
    litryn_vector_destroy(&w->unit);
    litryn_vector_destroy(&w->lines);
    litryn_vector_destroy(&w->runs);
    litryn_vector_destroy(&w->scans);
    litryn_vector_destroy(&w->numbers);
    litryn_vector_destroy(&w->words);
    litryn_vector_destroy(&w->names);
    litryn_vector_destroy(&w->own);
    litryn_vector_destroy(&w->head);
    litryn_deallocate(a, w, sizeof(*w), _Alignof(litryn_packet_writer));
}

litryn_packet_writing litryn_packet_writer_get(const litryn_packet_writer *w)
{
    return (litryn_packet_writing){.length = w->length,
                                   .head = w->head.data,
                                   .texts = w->head.length - LITRYN_NATIVE_PACKET_HEAD,
                                   .pages = w->d.pages,
                                   .names = w->names.data,
                                   .name_ends = w->name_ends};
}

litryn_result litryn_packet_writer_page(litryn_packet_writer *w, size_t page,
                                        litryn_packet_page *out)
{
    REQUIRE(page < w->d.pages);
    TRY(page_read(w, page));
    const size_t from = page ? w->own_ends[page - 1] : 0;
    *out = (litryn_packet_page){.own = (const unsigned char *)w->own.data + from,
                                .own_length = w->own_ends[page] - from,
                                .runs = w->runs.data,
                                .run_count = page_runs(w, page),
                                .lines = w->lines.data,
                                .line_count = w->cursors[page + 1].line - w->cursors[page].line};
    return LITRYN_OK;
}

litryn_result litryn_packet_writer_unit(litryn_packet_writer *w, size_t page, size_t unit,
                                        const unsigned char **bytes, size_t *length)
{
    litryn_packet_page shown;
    TRY(litryn_packet_writer_page(w, page, &shown));
    if (!unit)
    {
        *bytes = shown.own;
        *length = shown.own_length;
        return LITRYN_OK;
    }
    REQUIRE(unit <= shown.run_count + shown.line_count);
    /* Run k's own is after the page's, k runs' and the lines' before it. */
    size_t k = 0;
    for (size_t end = shown.run_count; end - k > 1;)
    {
        const size_t mid = k + (end - k) / 2;
        const bool before = 1 + mid + shown.runs[mid].first <= unit;
        k = before ? mid : k;
        end = before ? end : mid;
    }
    const size_t of = unit - 1 - k; /* A line's place on the page, one past it. */
    const bool line = of > shown.runs[k].first;
    const size_t size = line ? shown.lines[of - 1].length : shown.runs[k].length;
    litryn_vector_clear(&w->unit);
    TRY(litryn_vector_reserve(&w->unit, size ? size : 1));
    TRY(line ? put_line(w->unit.data, w, of - 1) : put_run(w->unit.data, w, k));
    w->unit.length = size;
    *bytes = w->unit.data;
    *length = size;
    return LITRYN_OK;
}

/* Every unit of the page, in the bytes reserved for them. */
static litryn_result page_append(litryn_packet_writer *w, size_t page, litryn_vector *out,
                                 litryn_vector *ends)
{
    litryn_packet_page shown;
    TRY(litryn_packet_writer_page(w, page, &shown));
    TRY(litryn_vector_append(out, shown.own, shown.own_length));
    TRY(litryn_vector_append(ends, &out->length, 1));
    for (size_t k = 0; k < shown.run_count; ++k)
    {
        const litryn_packet_run *run = &shown.runs[k];
        REQUIRE(run->length <= out->capacity - out->length);
        TRY(put_run((unsigned char *)out->data + out->length, w, k));
        out->length += run->length;
        TRY(litryn_vector_append(ends, &out->length, 1));
        for (size_t i = run->first; i < run->first + run->count; ++i)
        {
            REQUIRE(shown.lines[i].length <= out->capacity - out->length);
            TRY(put_line((unsigned char *)out->data + out->length, w, i));
            out->length += shown.lines[i].length;
            TRY(litryn_vector_append(ends, &out->length, 1));
        }
    }
    return LITRYN_OK;
}

static litryn_result packet_append(litryn_packet_writer *w, litryn_vector *out, litryn_vector *ends)
{
    const page_cursor *last = &w->cursors[w->d.pages];
    TRY(litryn_vector_reserve_exact(out, w->length));
    TRY(litryn_vector_reserve_exact(ends, 2 + w->d.pages + last->run + last->line));
    const size_t head[] = {LITRYN_NATIVE_PACKET_HEAD, w->head.length};
    TRY(litryn_vector_append(ends, head, 2));
    TRY(litryn_vector_append(out, w->head.data, w->head.length));
    for (size_t page = 0; page < w->d.pages; ++page)
    {
        TRY(page_append(w, page, out, ends));
    }
    REQUIRE(out->length == w->length);
    return LITRYN_OK;
}

litryn_result litryn_packet_writer_whole(litryn_packet_writer *w, litryn_vector *out,
                                         litryn_vector *ends)
{
    REQUIRE(out && ends);
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    litryn_result s = litryn_vector_init(&bytes, w->allocator, 1, 1);
    s = s == LITRYN_OK
            ? litryn_vector_init(&offsets, w->allocator, sizeof(size_t), _Alignof(size_t))
            : s;
    s = s == LITRYN_OK ? packet_append(w, &bytes, &offsets) : s;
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

litryn_result litryn_native_inspection_segments(litryn_allocator a,
                                                const litryn_native_inspection *v,
                                                const litryn_native_edit *edit, size_t cap,
                                                litryn_vector *out, litryn_vector *ends)
{
    litryn_packet_writer *w = NULL;
    TRY(litryn_packet_writer_open(a, v, edit, cap, NULL, &w));
    const litryn_result s = litryn_packet_writer_whole(w, out, ends);
    litryn_packet_writer_close(w);
    return s;
}
