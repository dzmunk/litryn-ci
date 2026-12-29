/* The publication packet's reader: every page's own unit, and each of its runs from its units, or
 * taken whole from the publication read before (OUTPUT, loads of changed runs). */
#include "native_packet_internal.h"
#include <string.h>

/* A run of lines as read: the first of them, and the numbers of its lines and records, which a
 * segment of each index holds. From one publication to the next each number moves as one. */
typedef struct read_run
{
    size_t line, lines;
    size_t region_segment, cell_segment; /* SIZE_MAX: it has none. */
    litryn_packet_numbers numbers;
} read_run;

/* What a reader keeps of a publication to take runs from for the next. */
struct litryn_packet_runs
{
    litryn_allocator allocator;
    litryn_vector runs; /* read_run, page after page. */
};

/* A page's run of lines, whose rows are made when every page is read. */
typedef struct placed_run
{
    litryn_line_run run;
    size_t page;
} placed_run;

/* What one copy's numbers have come to. */
typedef struct copy_numbers
{
    litryn_u64 last[NUMBERS];
} copy_numbers;

/* Segments of one index, in order: those of the publication before name their place in it. */
typedef struct segment_list
{
    litryn_vector segments, sources, from;
} segment_list;

typedef struct reading
{
    const unsigned char *bytes;
    size_t length, at;
    /* Of each run, the base's that it is; NULL: none is. */
    const size_t *taken;
    size_t taken_count;
    const litryn_packet_base *base;
    litryn_inspection_view was; /* The base's. */
    bool framed;
    size_t written;
    /* The records so far, and what the texts so far count: the next copy's numbers start there, its
     * frame past those of the copies before it. */
    size_t lines, regions, contributors, cells, bends;
    litryn_u64 counted[NUMBERS];
    /* What each number has come to, as the encoder counts them (native_packet_pages.c): of every
     * written text's lines of each flow, NUMBERS each, UINT64_MAX for a text without notes; and of
     * the clusters, which all texts count together. */
    litryn_vector last;
    litryn_u64 cluster;
    litryn_u32 text;
    /* The publication in the making. */
    litryn_vector boxes, texts, components, placed; /* placed: placed_run. */
    litryn_vector chunks; /* Line box chunks made here, a reference each. */
    segment_list region_segments, cell_segments;
    litryn_packet_runs *runs;
    /* One page's copies, and one run's records. */
    litryn_vector copies; /* copy_numbers. */
    litryn_vector r, cs, k, b;
} reading;

void litryn_packet_runs_destroy(litryn_packet_runs *k)
{
    if (k)
    {
        litryn_vector_destroy(&k->runs);
        litryn_deallocate(k->allocator, k, sizeof(*k), _Alignof(litryn_packet_runs));
    }
}

bool litryn_native_inspection_is_segmented(const void *bytes, size_t n)
{
    return bytes && n >= 8 && !memcmp(bytes, PACKET_MAGIC, 8);
}

/* base + relative as a number of the publication. */
static litryn_result number(litryn_u64 base, litryn_u32 relative, size_t *out)
{
    REQUIRE(relative != NONE32 && relative <= UINT64_MAX - base && base + relative < SIZE_MAX);
    *out = (size_t)(base + relative);
    return LITRYN_OK;
}

/* A text of page `page` (SIZE_MAX: a written one) from its counts, and its components from their
 * places in it. */
static litryn_result read_text(reading *r, const unsigned char *counts, const unsigned char *tree,
                               size_t page)
{
    const litryn_inspection_text t = {.lines = get32(counts),
                                      .targets = get32(counts + 4),
                                      .groups = get32(counts + 8),
                                      .components = get32(counts + 12),
                                      .page = page};
    const size_t first = r->components.length;
    TRY(litryn_vector_append(&r->texts, &t, 1));
    TRY(litryn_vector_reserve(&r->components, first + t.components));
    for (size_t i = 0; i < t.components; ++i, tree += COMPONENT_ENTRY)
    {
        const litryn_u32 parent = get32(tree);
        litryn_inspection_component c = {.parent = SIZE_MAX};
        REQUIRE((parent == NONE32 || parent < t.components) && get32(tree + 4) <= t.components);
        TRY(parent == NONE32 ? LITRYN_OK : number(first, parent, &c.parent));
        TRY(number(first, get32(tree + 4), &c.end));
        TRY(litryn_vector_append(&r->components, &c, 1));
    }
    count_text(r->counted, &t);
    return LITRYN_OK;
}

/* What the numbers of written text `text`'s lines of flow `flow` have come to. */
static litryn_u64 *written_last(reading *r, size_t text, size_t flow)
{
    return (litryn_u64 *)r->last.data + (text * LITRYN_PAGE_FLOWS + flow) * NUMBERS;
}

/* The written texts' unit, `size` bytes: `notes` of them have notes, which it says last. */
static litryn_result read_texts(reading *r, size_t size, size_t notes)
{
    const unsigned char *counts = r->bytes + r->at;
    const unsigned char *tree = counts + r->written * TEXT_ENTRY;
    const unsigned char *const end = counts + size - notes * NOTES_ENTRY;
    TRY(litryn_vector_reserve(&r->last, r->written * LITRYN_PAGE_FLOWS * NUMBERS));
    for (size_t t = 0; t < r->written; ++t, counts += TEXT_ENTRY)
    {
        litryn_u64 last[LITRYN_PAGE_FLOWS][NUMBERS];
        REQUIRE(get32(counts + 12) <= (size_t)(end - tree) / COMPONENT_ENTRY);
        memset(last, 0xff, sizeof(last));
        memcpy(last[LITRYN_PAGE_FLOW_TEXT], r->counted, sizeof(*last));
        last[LITRYN_PAGE_FLOW_TEXT][NUMBER_FRAME] = get32(counts + 16);
        TRY(litryn_vector_append(&r->last, last, (size_t)LITRYN_PAGE_FLOWS * NUMBERS));
        TRY(read_text(r, counts, tree, SIZE_MAX));
        tree += get32(counts + 12) * (size_t)COMPONENT_ENTRY;
    }
    REQUIRE(tree == end);
    size_t next = 0; /* The first text whose notes may come. */
    for (size_t i = 0; i < notes; ++i)
    {
        const size_t text = get32(tree);
        REQUIRE(text >= next && text < r->written);
        next = text + 1;
        tree += 4;
        const litryn_u64 *start = written_last(r, text, LITRYN_PAGE_FLOW_TEXT);
        litryn_u64 *last = written_last(r, text, LITRYN_PAGE_FLOW_NOTES);
        for (size_t k = 0; k < NUMBERS; ++k)
        {
            if (k != NUMBER_CLUSTER)
            {
                last[k] = (k == NUMBER_FRAME ? 0 : start[k]) + get32(tree);
                tree += 4;
            }
        }
    }
    r->at += size;
    return LITRYN_OK;
}

static litryn_result list_add(segment_list *l, const void *segment, const void *source, size_t from)
{
    TRY(litryn_vector_append(&l->segments, segment, 1));
    TRY(litryn_vector_append(&l->sources, source, 1));
    return litryn_vector_append(&l->from, &from, 1);
}

/* The run's records, all read into r->r, cs, k and b, checked and made its segments. */
static litryn_result run_end(reading *r, read_run *run, litryn_allocator a)
{
    const size_t contributors = r->contributors - r->cs.length;
    TRY(litryn_packet_associate(r->r.data, r->r.length, r->k.data, r->bends ? r->b.data : NULL,
                                r->k.length));
    if (r->r.length)
    {
        const litryn_native_inspection *const made = NULL;
        litryn_inspection_segment g;
        TRY(litryn_inspection_chunk_build(a, r->r.data, r->r.length, r->cs.data, contributors, &g));
        g.first_region = r->regions - r->r.length;
        g.first_contributor = contributors;
        run->region_segment = r->region_segments.segments.length;
        const litryn_result s = list_add(&r->region_segments, &g, &made, SIZE_MAX);
        if (s != LITRYN_OK)
        {
            litryn_inspection_chunk_release(g.chunk);
            return s;
        }
    }
    if (r->k.length)
    {
        const litryn_native_edit *const made = NULL;
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_chunk_build(a, r->k.data, r->b.data, r->k.length, &g));
        g.first_cell = r->cells - r->k.length;
        run->cell_segment = r->cell_segments.segments.length;
        const litryn_result s = list_add(&r->cell_segments, &g, &made, SIZE_MAX);
        if (s != LITRYN_OK)
        {
            litryn_native_edit_chunk_release(g.chunk);
            return s;
        }
    }
    litryn_vector_clear(&r->r);
    litryn_vector_clear(&r->cs);
    litryn_vector_clear(&r->k);
    litryn_vector_clear(&r->b);
    return LITRYN_OK;
}

static void get_bounds(const unsigned char *p, const litryn_i64 e[4], litryn_i64 out[4])
{
    out[0] = signed_value((litryn_u64)e[0] + get(p));
    out[1] = signed_value((litryn_u64)e[1] + get(p + 8));
    out[2] = signed_value((litryn_u64)e[2] - get(p + 16));
    out[3] = signed_value((litryn_u64)e[3] - get(p + 24));
}

/* One line's records from its unit at `u`, `left` bytes there and *used of them its own, by its
 * entry in its run's unit, the run's numbers from `low` on. */
static litryn_result read_line(reading *r, const unsigned char *entry, const litryn_u64 *low,
                               const unsigned char *u, size_t left, size_t page,
                               litryn_packet_numbers *seen, size_t *used)
{
    litryn_i64 extent[4];
    litryn_u64 base[NUMBERS];
    for (size_t i = 0; i < 4; ++i)
    {
        extent[i] = signed_value(get(entry + i * 8));
    }
    for (size_t i = NUMBER_CLUSTER; i < NUMBERS; ++i)
    {
        const litryn_u32 relative = get32(entry + 32 + (i - NUMBER_CLUSTER) * 4);
        REQUIRE(relative <= UINT64_MAX - low[i]);
        base[i] = low[i] + relative;
    }
    const litryn_u32 regions = get32(entry + 52);
    const litryn_u32 contributors = get32(entry + 56);
    const litryn_u32 cells = get32(entry + 60);
    const litryn_u32 bends = get32(entry + 64);
    const litryn_u64 bytes = (litryn_u64)regions * LINE_REGION + (litryn_u64)contributors * 4u +
                             (litryn_u64)cells * LINE_CELL + (litryn_u64)bends * BEND;
    REQUIRE(bytes <= left && bends <= cells);
    const unsigned char *contributor = u + (size_t)regions * LINE_REGION;
    litryn_u32 line;
    TRY(index_value(r->lines, &line));
    TRY(litryn_vector_reserve(&r->r, r->r.length + regions));
    TRY(litryn_vector_reserve(&r->cs, r->cs.length + contributors));
    TRY(litryn_vector_reserve(&r->k, r->k.length + cells));
    TRY(litryn_vector_reserve(&r->b, r->b.length + cells));
    size_t taken = 0; /* Contributors of the line's regions so far. */
    for (size_t i = 0; i < regions; ++i, u += LINE_REGION)
    {
        litryn_i64 bounds[4];
        get_bounds(u, extent, bounds);
        litryn_inspection_region x = {.left = bounds[0],
                                      .top = bounds[1],
                                      .right = bounds[2],
                                      .bottom = bounds[3],
                                      .cluster = SIZE_MAX,
                                      .page = (litryn_u32)page,
                                      .line = line,
                                      .contributor_count = get32(u + 40)};
        const litryn_u32 packed = get32(u + 48);
        REQUIRE(get32(u + 36) == taken && x.contributor_count <= contributors - taken &&
                litryn_packet_region_marks(packed & 255u, (packed >> 8) & 255u, packed >> 16, &x));
        TRY(index_value((litryn_u64)r->contributors + taken, &x.first_contributor));
        if (get32(u + 32) != NONE32)
        {
            TRY(number(base[NUMBER_CLUSTER], get32(u + 32), &x.cluster));
            litryn_packet_numbers_add(seen, NUMBER_CLUSTER, x.cluster, x.cluster);
        }
        if (x.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            TRY(number(base[NUMBER_TARGET], get32(u + 44), &x.edit_target));
            litryn_packet_numbers_add(seen, NUMBER_TARGET, x.edit_target, x.edit_target);
        }
        else
        {
            REQUIRE(!get32(u + 44));
        }
        taken += x.contributor_count;
        TRY(litryn_vector_append(&r->r, &x, 1));
    }
    REQUIRE(taken == contributors);
    for (size_t i = 0; i < contributors; ++i, contributor += 4u)
    {
        size_t component;
        TRY(number(base[NUMBER_COMPONENT], get32(contributor), &component));
        litryn_packet_numbers_add(seen, NUMBER_COMPONENT, component, component);
        TRY(litryn_vector_append(&r->cs, &component, 1));
    }
    u = contributor;
    const unsigned char *bend = u + (size_t)cells * LINE_CELL;
    size_t bent = 0;
    for (size_t i = 0; i < cells; ++i, u += LINE_CELL)
    {
        litryn_i64 bounds[4];
        get_bounds(u + 24, extent, bounds);
        litryn_native_edit_cell x = {.cluster = SIZE_MAX,
                                     .left = bounds[0],
                                     .top = bounds[1],
                                     .right = bounds[2],
                                     .bottom = bounds[3],
                                     .page = (litryn_u32)page,
                                     .line = line,
                                     .length = get32(u + 12)};
        litryn_native_edit_bend turned = {0};
        REQUIRE(litryn_packet_cell_marks(get32(u + 20), &x));
        TRY(number(base[NUMBER_TARGET], get32(u), &x.target));
        TRY(number(base[NUMBER_GROUP], get32(u + 16), &x.navigation_group));
        TRY(number(base[NUMBER_PLACE], get32(u + 8), &x.start));
        litryn_packet_numbers_add(seen, NUMBER_TARGET, x.target, x.target);
        litryn_packet_numbers_add(seen, NUMBER_GROUP, x.navigation_group, x.navigation_group);
        litryn_packet_numbers_add(seen, NUMBER_PLACE, x.start, x.start);
        if (get32(u + 4) != NONE32)
        {
            TRY(number(base[NUMBER_CLUSTER], get32(u + 4), &x.cluster));
            litryn_packet_numbers_add(seen, NUMBER_CLUSTER, x.cluster, x.cluster);
        }
        if (x.bent)
        {
            REQUIRE(bent < bends);
            get_bend(bend + bent++ * BEND, &turned);
            for (size_t j = 0; j < 2; ++j)
            {
                turned.place[j] = signed_value((litryn_u64)turned.place[j] + (litryn_u64)extent[j]);
                turned.anchor[j] =
                    signed_value((litryn_u64)turned.anchor[j] + (litryn_u64)extent[j]);
            }
        }
        TRY(litryn_vector_append(&r->k, &x, 1));
        TRY(litryn_vector_append(&r->b, &turned, 1));
    }
    REQUIRE(bent == bends);
    ++r->lines;
    r->regions += regions;
    r->contributors += contributors;
    r->cells += cells;
    r->bends += bends;
    *used = (size_t)bytes;
    return LITRYN_OK;
}

/* A run's line boxes as a chunk of their own, from the entries of its `lines` lines. */
static litryn_result read_boxes(reading *r, litryn_allocator a, const unsigned char *entry,
                                size_t lines, litryn_line_run *run)
{
    const litryn_page_line_boxes *chunk = NULL;
    litryn_line_box *boxes = NULL;
    TRY(litryn_page_line_boxes_create(a, lines, &chunk, &boxes));
    for (size_t i = 0; i < lines; ++i, entry += LINE_BOX_ENTRY + LINE_ENTRY)
    {
        boxes[i] = (litryn_line_box){.left = signed_value(get(entry)),
                                     .top = signed_value(get(entry + 8)),
                                     .right = signed_value(get(entry + 16)),
                                     .bottom = signed_value(get(entry + 24)),
                                     .order = i};
    }
    const litryn_result s = litryn_vector_append(&r->chunks, &chunk, 1);
    if (s != LITRYN_OK)
    {
        litryn_page_line_boxes_drop(chunk);
        return s;
    }
    REQUIRE(litryn_page_line_boxes_runs(chunk) == 1);
    *run = litryn_page_line_boxes_run(chunk, 0);
    return LITRYN_OK;
}

/* The page's copies, each one's numbers from where the texts before it end, its frame by its
 * entry. */
static litryn_result read_copies(reading *r, const unsigned char *counts, size_t copies,
                                 size_t components, size_t page)
{
    const unsigned char *tree = counts + copies * TEXT_ENTRY;
    litryn_vector_clear(&r->copies);
    for (size_t i = 0; i < copies; ++i, counts += TEXT_ENTRY)
    {
        const size_t n = get32(counts + 12);
        REQUIRE(n <= components && (get32(counts) || get32(counts + 4) || get32(counts + 8) || n));
        copy_numbers numbers;
        memcpy(numbers.last, r->counted, sizeof(numbers.last));
        numbers.last[NUMBER_FRAME] =
            (litryn_u32)((litryn_u32)numbers.last[NUMBER_FRAME] + get32(counts + 16));
        REQUIRE(get32(counts) || !get32(counts + 16));
        r->counted[NUMBER_FRAME] =
            get32(counts) ? numbers.last[NUMBER_FRAME] + 1 : r->counted[NUMBER_FRAME];
        TRY(litryn_vector_append(&r->copies, &numbers, 1));
        TRY(read_text(r, counts, tree, page));
        tree += n * COMPONENT_ENTRY;
        components -= n;
    }
    REQUIRE(!components);
    return LITRYN_OK;
}

/* The run whose units start at the cursor, on page `page`, its numbers from `low` on. */
static litryn_result read_units(reading *r, litryn_allocator a, size_t page,
                                const litryn_u64 low[NUMBERS], read_run *now, litryn_line_run *run)
{
    const size_t size = (r->framed ? LINE_BOX_ENTRY : 0u) + LINE_ENTRY;
    const unsigned char *entry = r->bytes + r->at;
    REQUIRE(now->lines <= (r->length - r->at) / size);
    r->at += now->lines * size;
    TRY(r->framed ? read_boxes(r, a, entry, now->lines, run) : LITRYN_OK);
    litryn_packet_numbers_clear(&now->numbers);
    litryn_packet_numbers_add(&now->numbers, NUMBER_ORDER, low[NUMBER_ORDER],
                              low[NUMBER_ORDER] + now->lines - 1);
    litryn_packet_numbers_add(&now->numbers, NUMBER_FRAME, low[NUMBER_FRAME], low[NUMBER_FRAME]);
    for (size_t i = 0; i < now->lines; ++i, entry += size)
    {
        size_t used = 0;
        TRY(read_line(r, entry + size - LINE_ENTRY, low, r->bytes + r->at, r->length - r->at, page,
                      &now->numbers, &used));
        r->at += used;
    }
    return run_end(r, now, a);
}

/* Run `from` of the base as one of page `page`: the same units, so the same records, every number
 * as far from where it was as the smallest is, which is now `low`. */
static litryn_result take_run(reading *r, size_t page, const litryn_u64 low[NUMBERS], size_t from,
                              read_run *now, litryn_line_run *run)
{
    REQUIRE(r->base && from < r->base->runs->runs.length);
    const read_run *was = (const read_run *)r->base->runs->runs.data + from;
    REQUIRE(was->lines == now->lines);
    litryn_u64 by[NUMBERS] = {0}; /* Modulo 2^64. */
    now->numbers = was->numbers;
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        if (litryn_packet_numbers_have(&was->numbers, k))
        {
            /* Each retained value must survive the same check as number()
             * on the run's units. The shift can wrap, the result cannot. */
            const litryn_u64 span = was->numbers.high[k] - was->numbers.low[k];
            REQUIRE(low[k] < SIZE_MAX && span < SIZE_MAX - low[k]);
            by[k] = low[k] - was->numbers.low[k];
            now->numbers.low[k] = low[k];
            now->numbers.high[k] = low[k] + span;
        }
    }
    if (r->framed)
    {
        *run = r->was.rows->runs[from];
    }
    r->lines += now->lines;
    if (was->region_segment != SIZE_MAX)
    {
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(r->base->inspection, was->region_segment, &g));
        g.page = page;
        g.first_region = r->regions;
        g.first_contributor = r->contributors;
        g.line = g.line - was->line + now->line;
        g.cluster += (size_t)by[NUMBER_CLUSTER];
        g.component += (size_t)by[NUMBER_COMPONENT];
        g.target += (size_t)by[NUMBER_TARGET];
        r->regions += g.region_count;
        r->contributors += g.contributor_count;
        now->region_segment = r->region_segments.segments.length;
        TRY(list_add(&r->region_segments, &g, &r->base->inspection, was->region_segment));
    }
    if (was->cell_segment != SIZE_MAX)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(r->base->edit, was->cell_segment, &g));
        g.page = page;
        g.first_cell = r->cells;
        g.line = g.line - was->line + now->line;
        g.cluster += (size_t)by[NUMBER_CLUSTER];
        g.target += (size_t)by[NUMBER_TARGET];
        g.navigation_group += (size_t)by[NUMBER_GROUP];
        g.start += (size_t)by[NUMBER_PLACE];
        r->cells += g.count;
        r->bends += g.extent.bent;
        now->cell_segment = r->cell_segments.segments.length;
        TRY(list_add(&r->cell_segments, &g, &r->base->edit, was->cell_segment));
    }
    return LITRYN_OK;
}

/* The run that `entry` of page `page`'s own unit is of, the page's copies the publication's texts
 * from `first_copy` on. */
static litryn_result read_page_run(reading *r, litryn_allocator a, size_t page,
                                   const unsigned char *entry, size_t first_copy)
{
    const size_t copy = get32(entry + 4);
    const size_t flow = get32(entry + 12);
    REQUIRE(copy <= r->copies.length && (!copy || !get32(entry)) &&
            flow < (r->framed ? LITRYN_PAGE_FLOWS : 1u));
    r->text += get32(entry);
    REQUIRE(copy || r->text < r->written);
    litryn_u64 *last =
        copy ? ((copy_numbers *)r->copies.data)[copy - 1].last : written_last(r, r->text, flow);
    REQUIRE(last[NUMBER_FRAME] != UINT64_MAX); /* A text without notes has no run of them. */
    /* The smallest of its numbers: modulo 2^64, as the encoder subtracted. */
    litryn_u64 low[NUMBERS] = {0};
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        low[k] = (k == NUMBER_CLUSTER ? r->cluster : last[k]) + get(entry + RUN_NUMBERS + k * 8);
    }
    REQUIRE(low[NUMBER_FRAME] < (r->framed ? NONE32 : 1u));
    placed_run placed = {.page = page};
    size_t order;
    TRY(size_value(low[NUMBER_ORDER], &order));
    const size_t index = r->runs->runs.length;
    REQUIRE(!r->taken || index < r->taken_count);
    const size_t from = r->taken ? r->taken[index] : SIZE_MAX;
    read_run now = {.line = r->lines,
                    .lines = get32(entry + 8),
                    .region_segment = SIZE_MAX,
                    .cell_segment = SIZE_MAX};
    TRY(from == SIZE_MAX ? read_units(r, a, page, low, &now, &placed.run)
                         : take_run(r, page, low, from, &now, &placed.run));
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        const bool has = litryn_packet_numbers_have(&now.numbers, k);
        REQUIRE(has ? now.numbers.low[k] == low[k] : !get(entry + RUN_NUMBERS + k * 8));
        litryn_u64 *reached = k == NUMBER_CLUSTER ? &r->cluster : &last[k];
        *reached = has ? now.numbers.high[k] : *reached;
    }
    placed.run.text = copy ? first_copy + copy - 1 : r->text;
    placed.run.order = order;
    placed.run.frame = (size_t)low[NUMBER_FRAME];
    placed.run.flow = flow;
    TRY(r->framed ? litryn_vector_append(&r->placed, &placed, 1) : LITRYN_OK);
    return litryn_vector_append(&r->runs->runs, &now, 1);
}

/* Page `page`, whose own unit starts at the cursor. */
static litryn_result read_page(reading *r, litryn_allocator a, size_t page)
{
    const unsigned char *h = r->bytes + r->at;
    const size_t left = r->length - r->at;
    litryn_page_box box;
    REQUIRE(left >= PAGE_HEAD);
    TRY(litryn_packet_get_box(h, &box));
    TRY(litryn_vector_append(&r->boxes, &box, 1));
    const size_t lines = get32(h + PAGE_BOX);
    const size_t runs = get32(h + PAGE_BOX + 4);
    const size_t copies = get32(h + PAGE_BOX + 8);
    const size_t components = get32(h + PAGE_BOX + 12);
    size_t size = PAGE_HEAD;
    TRY(add(&size, copies, TEXT_ENTRY, left));
    TRY(add(&size, components, COMPONENT_ENTRY, left));
    const unsigned char *run = h + size;
    TRY(add(&size, runs, RUN_ENTRY, left));
    REQUIRE(runs <= lines && (runs || !lines) && (r->framed || (runs <= 1 && !copies)));
    size_t counted = 0;
    for (size_t i = 0; i < runs; ++i)
    {
        const size_t n = get32(run + i * RUN_ENTRY + 8);
        REQUIRE(n && n <= lines - counted);
        counted += n;
    }
    REQUIRE(counted == lines);
    r->at += size;
    const size_t first_copy = r->texts.length;
    TRY(read_copies(r, h + PAGE_HEAD, copies, components, page));
    for (size_t i = 0; i < runs; ++i, run += RUN_ENTRY)
    {
        TRY(read_page_run(r, a, page, run, first_copy));
    }
    return LITRYN_OK;
}

/* The rows of the pages' runs, one reference the caller's. */
static litryn_result read_rows(const reading *r, litryn_allocator a, size_t pages,
                               litryn_page_rows **out)
{
    const placed_run *placed = r->placed.data;
    litryn_page_rows *rows = NULL;
    TRY(litryn_page_rows_create(a, pages, r->placed.length, &rows));
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < r->placed.length; ++i)
    {
        const litryn_line_run *run = &placed[i].run;
        s = litryn_page_rows_add(rows, placed[i].page, run, run->text, run->order, run->frame);
    }
    s = s == LITRYN_OK ? litryn_page_rows_end(rows) : s;
    if (s != LITRYN_OK)
    {
        litryn_page_rows_drop(rows);
        return s;
    }
    *out = rows;
    return LITRYN_OK;
}

/* Both indexes of the pages read, as `d` counts them. */
static litryn_result read_indexes(const reading *r, litryn_allocator a,
                                  litryn_inspection_descriptors *d, size_t cells,
                                  litryn_inspection_limits limits, litryn_native_inspection **view,
                                  litryn_native_edit **edit)
{
    d->components = r->components.data;
    d->page_boxes = r->boxes.data;
    TRY(litryn_native_inspection_assemble(
        a, d, r->region_segments.segments.data, r->region_segments.sources.data,
        r->region_segments.from.data, r->region_segments.segments.length, limits, view));
    litryn_inspection_view held;
    litryn_inspection_work w;
    TRY(litryn_native_inspection_get(*view, &held, &w));
    if (w.storage_bytes >= limits.storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_native_edit_descriptors e = {.identity = d->identity,
                                              .targets = d->edit_target_count,
                                              .pages = d->pages,
                                              .lines = d->lines,
                                              .clusters = d->clusters,
                                              .count = cells,
                                              .page_boxes = d->page_boxes,
                                              .framed = d->framed,
                                              .rows = held.rows};
    litryn_native_edit_limits l = litryn_packet_edit_limits(&limits, w.storage_bytes);
    l.without_points = l.without_movement = true;
    TRY(litryn_native_edit_assemble_pages(a, &e, r->cell_segments.segments.data,
                                          r->cell_segments.sources.data, r->cell_segments.from.data,
                                          r->cell_segments.segments.length, l, edit));
    return limits.deferred ? LITRYN_OK : litryn_native_edit_prepare(*edit, true, true);
}

static litryn_result reading_init(reading *r, litryn_allocator a)
{
    litryn_result s = LITRYN_OK;
#define VECTOR(vector, T) \
    s = s == LITRYN_OK ? litryn_vector_init(vector, a, sizeof(T), _Alignof(T)) : s
    VECTOR(&r->last, litryn_u64);
    VECTOR(&r->boxes, litryn_page_box);
    VECTOR(&r->texts, litryn_inspection_text);
    VECTOR(&r->components, litryn_inspection_component);
    VECTOR(&r->placed, placed_run);
    VECTOR(&r->chunks, const litryn_page_line_boxes *);
    VECTOR(&r->region_segments.segments, litryn_inspection_segment);
    VECTOR(&r->region_segments.sources, const litryn_native_inspection *);
    VECTOR(&r->region_segments.from, size_t);
    VECTOR(&r->cell_segments.segments, litryn_native_edit_segment);
    VECTOR(&r->cell_segments.sources, const litryn_native_edit *);
    VECTOR(&r->cell_segments.from, size_t);
    VECTOR(&r->copies, copy_numbers);
    VECTOR(&r->r, litryn_inspection_region);
    VECTOR(&r->cs, size_t);
    VECTOR(&r->k, litryn_native_edit_cell);
    VECTOR(&r->b, litryn_native_edit_bend);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, sizeof(*r->runs), _Alignof(litryn_packet_runs), (void **)&r->runs);
    }
    if (s == LITRYN_OK)
    {
        *r->runs = (litryn_packet_runs){.allocator = a};
    }
    VECTOR(&r->runs->runs, read_run);
#undef VECTOR
    return s;
}

static void segments_destroy(segment_list *l)
{
    litryn_vector_destroy(&l->segments);
    litryn_vector_destroy(&l->sources);
    litryn_vector_destroy(&l->from);
}

/* The new chunks' first references were the reading's: what was made of them holds its own. */
static void reading_destroy(reading *r)
{
    const litryn_inspection_segment *regions = r->region_segments.segments.data;
    const size_t *from = r->region_segments.from.data;
    for (size_t i = 0; i < r->region_segments.from.length; ++i)
    {
        litryn_inspection_chunk_release(from[i] == SIZE_MAX ? regions[i].chunk : NULL);
    }
    const litryn_native_edit_segment *cells = r->cell_segments.segments.data;
    from = r->cell_segments.from.data;
    for (size_t i = 0; i < r->cell_segments.from.length; ++i)
    {
        litryn_native_edit_chunk_release(from[i] == SIZE_MAX ? cells[i].chunk : NULL);
    }
    const litryn_page_line_boxes *const *chunks = r->chunks.data;
    for (size_t i = 0; i < r->chunks.length; ++i)
    {
        litryn_page_line_boxes_drop(chunks[i]);
    }
    segments_destroy(&r->region_segments);
    segments_destroy(&r->cell_segments);
    litryn_vector_destroy(&r->last);
    litryn_vector_destroy(&r->boxes);
    litryn_vector_destroy(&r->texts);
    litryn_vector_destroy(&r->components);
    litryn_vector_destroy(&r->placed);
    litryn_vector_destroy(&r->chunks);
    litryn_vector_destroy(&r->copies);
    litryn_vector_destroy(&r->r);
    litryn_vector_destroy(&r->cs);
    litryn_vector_destroy(&r->k);
    litryn_vector_destroy(&r->b);
    litryn_packet_runs_destroy(r->runs);
}

litryn_result litryn_native_inspection_read(litryn_allocator a, const void *bytes, size_t length,
                                            const litryn_packet_base *base, const size_t *taken,
                                            size_t run_count, size_t cap,
                                            litryn_inspection_limits limits,
                                            litryn_native_inspection **out,
                                            litryn_native_edit **edit, litryn_packet_runs **runs)
{
    REQUIRE(litryn_native_inspection_is_segmented(bytes, length) && out && edit && runs && cap &&
            length >= LITRYN_NATIVE_PACKET_HEAD && (!run_count || taken) &&
            (!base || (base->inspection && base->edit && base->runs)));
    const unsigned char *p = bytes;
    reading r = {.bytes = bytes,
                 .length = length,
                 .at = LITRYN_NATIVE_PACKET_HEAD,
                 .taken = taken,
                 .taken_count = run_count,
                 .base = base};
    litryn_inspection_descriptors d = {
        .identity = {get(p + 16), get(p + 24), get(p + 32), get(p + 40), get(p + 48), get(p + 56)}};
    size_t cells;
    size_t bends;
    size_t flat;
    TRY(size_value(get(p + 64), &d.pages));
    TRY(size_value(get(p + 72), &d.lines));
    TRY(size_value(get(p + 80), &d.clusters));
    TRY(size_value(get(p + 88), &d.component_count));
    TRY(size_value(get(p + 96), &d.region_count));
    TRY(size_value(get(p + 104), &d.contributor_count));
    TRY(size_value(get(p + 112), &d.edit_target_count));
    TRY(size_value(get(p + 120), &cells));
    TRY(size_value(get(p + 136), &bends));
    TRY(size_value(get(p + 144), &r.written));
    size_t notes;
    TRY(size_value(get(p + 160), &notes));
    REQUIRE(get(p + 128) <= 1 && bends <= cells);
    d.framed = r.framed = get(p + 128) != 0;
    TRY(litryn_packet_flat_length(&d, cells, bends, cap, &flat));
    /* A complete packet has the length it says; one without the units of runs taken has less. */
    REQUIRE((taken || get(p + 8) == length) && d.pages <= UINT32_MAX);
    if (base)
    {
        litryn_inspection_work w;
        TRY(litryn_native_inspection_get(base->inspection, &r.was, &w));
        REQUIRE(r.was.framed == r.framed &&
                (!r.framed || base->runs->runs.length == r.was.rows->run_count));
    }
    /* The written texts' components are the packet's but for the copies', which their pages have:
     * each text's own count says how many. An unframed packet is of one text; a framed one may
     * hold copies alone. */
    size_t texts = 0;
    size_t components = 0;
    TRY(add(&texts, r.written, TEXT_ENTRY, length - r.at));
    REQUIRE((r.framed || (r.written == 1 && !notes)) && notes <= r.written &&
            get(p + 152) < (r.framed ? NONE32 : 1u));
    for (size_t t = 0; t < r.written; ++t)
    {
        const size_t n = get32(p + r.at + t * TEXT_ENTRY + 12);
        REQUIRE(n <= d.component_count - components);
        components += n;
    }
    TRY(add(&texts, components, COMPONENT_ENTRY, length - r.at));
    TRY(add(&texts, notes, NOTES_ENTRY, length - r.at));
    litryn_native_inspection *view = NULL;
    litryn_native_edit *geometry = NULL;
    litryn_page_rows *rows = NULL;
    litryn_result s = reading_init(&r, a);
    s = s == LITRYN_OK ? read_texts(&r, texts, notes) : s;
    r.counted[NUMBER_FRAME] = get(p + 152); /* The first copy's. */
    for (size_t page = 0; s == LITRYN_OK && page < d.pages; ++page)
    {
        s = read_page(&r, a, page);
    }
    if (s == LITRYN_OK &&
        (r.at != length || (taken && r.runs->runs.length != run_count) || r.lines != d.lines ||
         r.regions != d.region_count || r.contributors != d.contributor_count || r.cells != cells ||
         r.bends != bends || r.components.length != d.component_count))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK && d.framed)
    {
        s = read_rows(&r, a, d.pages, &rows);
        d.rows = rows;
        d.texts = r.texts.data;
        d.text_count = r.texts.length;
    }
    s = s == LITRYN_OK ? read_indexes(&r, a, &d, cells, limits, &view, &geometry) : s;
    litryn_page_rows_drop(rows);
    if (s == LITRYN_OK)
    {
        *out = view;
        *edit = geometry;
        *runs = r.runs;
        r.runs = NULL;
    }
    else
    {
        litryn_native_inspection_destroy(view);
        litryn_native_edit_destroy(geometry);
    }
    reading_destroy(&r);
    return s;
}
