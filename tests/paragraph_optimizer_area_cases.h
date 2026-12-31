/* Footnotes' areas and the text above them (paragraph_notes.c): an area stands below everything its
 * region's text takes, also what a line's own box does not tell: the foot of a table's row, below
 * its cells' insets and its least height, and that of the footer rows repeated below it where the
 * table goes on; the foot of a row of lines beside a wrap, one of which may end above it. So in a
 * band a paragraph across it closes (paragraph_bands.c), and where notes are carried through it and
 * into the next one. What must share a column with the line that holds the mark has its room there
 * before the note's further lines. */

/* The regions the lines name: with spans, as composition made them. */
static size_t area_regions(const litryn_paragraph_flow *flow,
                           const litryn_paragraph_optimizer_view *v)
{
    return v->regions ? v->region_count : flow->region_count;
}

/* Region r's room: in a balanced frame as balanced, in a band as it closed. */
static litryn_layout_unit area_room(const litryn_paragraph_flow *flow,
                                    const litryn_paragraph_optimizer_view *v, size_t r)
{
    const litryn_paragraph_balance *b = &v->balance;
    if (r >= b->first_region && r - b->first_region < b->region_count)
        return b->extent;
    return v->regions ? v->regions[r].extent : litryn_paragraph_flow_region(flow, r).extent;
}

static bool of_note(const litryn_paragraph_flow *flow, size_t paragraph)
{
    litryn_blocks_place at = {0};
    return flow->note_count && litryn_text_notes_of(flow->notes, paragraph, &at);
}

/* Text lines [first, first + count) that the text's own keeps hold in one region, and what the last
 * of them takes below it (a drop cap deeper than its paragraph). */
typedef struct held_lines
{
    size_t first, count;
    litryn_layout_unit rest;
} held_lines;

/* What the lines [first, first + count) take of a region: with the note's mark among them, its
 * first line too, and the gap where the region has no area yet. */
static litryn_layout_unit lines_need(const litryn_paragraph_flow *flow,
                                     const litryn_paragraph_optimizer_view *v, size_t first,
                                     size_t count, bool area)
{
    litryn_layout_unit need = 0;
    bool marked = false;
    size_t i = first;
    for (; i < first + count; ++i)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v->result, i);
        need += l.flow.above + l.flow.below;
        marked |= flow->note_count &&
                  litryn_text_notes_mark(flow->notes, 0).byte >= l.selected.logical_start &&
                  litryn_text_notes_mark(flow->notes, 0).byte < l.selected.consumed_boundary;
    }
    while (marked &&
           !of_note(flow, litryn_paragraph_optimizer_line_at(v->result, i).selected.paragraph))
        ++i;
    const litryn_paragraph_flow_line note =
        litryn_paragraph_optimizer_line_at(v->result, marked ? i : 0).flow;
    return need + (marked ? note.above + note.below + (area ? 0 : flow->note_gap) : 0);
}

/* What does not hold of region r, said with it. */
#define AREA_HOLDS(expression) \
    do \
    { \
        if (!(expression)) \
        { \
            fprintf(stderr, "region %zu, %lld high, its text to %lld: not so: %s\n", r, \
                    (long long)extent, (long long)feet[r], #expression); \
            return false; \
        } \
    } while (0)

/* Whether no region after `r` is `need` high. */
static bool last_to_hold(const litryn_paragraph_flow *flow,
                         const litryn_paragraph_optimizer_view *v, size_t r,
                         litryn_layout_unit need)
{
    for (size_t k = r + 1; k < area_regions(flow, v); ++k)
        if (area_room(flow, v, k) >= need)
            return false;
    return true;
}

/* The last paragraph of the table's row that paragraph pi stands in, or of the last of those that
 * a cell of it spans, or one of them. */
static size_t rows_spanned(const litryn_paragraph_flow *flow, size_t pi)
{
    while (!(litryn_paragraph_flow_cell(flow, pi) & LITRYN_FLOW_ROW_OPENS))
        --pi;
    for (unsigned rows = 1;; ++pi)
    {
        const unsigned spanned = litryn_paragraph_flow_row_span(flow, pi);
        rows = spanned > rows ? spanned : rows;
        if ((litryn_paragraph_flow_cell(flow, pi) & LITRYN_FLOW_ROW_CLOSES) && !--rows)
            return pi;
    }
}

/* Whether region r's text ends in a table that goes on in another and whose footer rows stand
 * below it there too. */
static bool footers_again(const litryn_paragraph_flow *flow,
                          const litryn_paragraph_optimizer_view *v, size_t r)
{
    bool ends = false; /* The last line in r is a table's. */
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v->result, i);
        const unsigned char cell = litryn_paragraph_flow_cell(flow, l.selected.paragraph);
        ends = l.flow.region == r ? cell != 0 : ends && cell;
        if (ends && l.flow.region > r && (cell & LITRYN_FLOW_TABLE_CLOSES))
            return litryn_paragraph_flow_row_role(flow, l.selected.paragraph) ==
                   LITRYN_FLOW_ROW_FOOTER;
    }
    return false;
}

/* Whether the text in region r is one line, with any beside it, or a table's one row, with those
 * that its cells span. */
static bool one_placed(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                       size_t r)
{
    size_t lines = 0;
    size_t closed = SIZE_MAX;    /* The last paragraph of the rows its first line stands in, */
    litryn_layout_unit foot = 0; /* or where that ends. */
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v->result, i);
        const size_t pi = l.selected.paragraph;
        if (of_note(flow, pi))
            break;
        if (l.flow.region != r)
            continue;
        if (!lines++)
        {
            foot = l.flow.block_start + l.flow.above + l.flow.below;
            closed = litryn_paragraph_flow_cell(flow, pi) ? rows_spanned(flow, pi) : SIZE_MAX;
        }
        else if (closed == SIZE_MAX ? l.flow.block_start >= foot : pi > closed)
            return false;
    }
    return true;
}

/* Every area stands below its region's text, which ends at `feet`, and holds what its room takes:
 * the note line after it, of a mark that stands there or before, has none; the regions, where there
 * are `enough` for it, hold the whole note. Text past its region's end stands there alone, no
 * region after it being high enough for it, and so may a note. A band across columns holds no area.
 * Lines that their body's keeps hold together are not looked at, nor, where the text is overset,
 * regions it did not reach: their areas are not filled; nor what room a table's footer rows leave
 * that stand again above the area. */
static bool areas_below(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                        const litryn_layout_unit *feet, bool enough)
{
    const size_t regions = area_regions(flow, v);
    size_t text_lines = 0, reached = 0;
    bool overset = false;
    for (; text_lines < v->line_count; ++text_lines)
    {
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v->result, text_lines);
        if (of_note(flow, line.selected.paragraph))
            break;
        overset = line.flow.region >= regions;
        reached = overset ? reached : line.flow.region;
    }
    size_t next = text_lines;
    for (size_t r = 0; r < regions && !(overset && r > reached); ++r)
    {
        const litryn_layout_unit extent = area_room(flow, v, r);
        const bool across = v->bands && v->bands[r].columns > 1;
        litryn_layout_unit used = feet[r] + flow->note_gap;
        AREA_HOLDS(feet[r] <= extent ||
                   (one_placed(flow, v, r) && last_to_hold(flow, v, r, feet[r])));
        const litryn_note_area area = area_of(v, r);
        if (area.lines)
        {
            used += area.height;
            next += area.lines;
            AREA_HOLDS(!across && next <= v->line_count &&
                       (used <= extent || (!feet[r] && last_to_hold(flow, v, r, used))));
        }
        if (across || next == v->line_count)
            continue;
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v->result, next);
        const litryn_paragraph_keep keep =
            litryn_paragraph_flow_keep(flow, line.selected.paragraph);
        litryn_blocks_place place = {0};
        const size_t note = litryn_text_notes_of(flow->notes, line.selected.paragraph, &place);
        const size_t mark = litryn_text_notes_mark(flow->notes, note - 1).byte;
        size_t at = 0;
        while (litryn_paragraph_optimizer_line_at(v->result, at).selected.consumed_boundary <= mark)
            ++at;
        if (!keep.together && keep.minimum_before < 2 && keep.minimum_after < 2 &&
            litryn_paragraph_optimizer_line_at(v->result, at).flow.region <= r &&
            !footers_again(flow, v, r))
            AREA_HOLDS(used + line.flow.above + line.flow.below > extent);
    }
    const bool missed = enough && !overset && next != v->line_count;
    if (missed)
        fprintf(stderr, "%zu lines of the note stand in no region\n", v->line_count - next);
    return !missed;
}

/* The space below the table that region r's text ends with, where a paragraph across the columns
 * follows it. */
static litryn_layout_unit space_below(const litryn_paragraph_flow *flow,
                                      const litryn_paragraph_optimizer_view *v, size_t r)
{
    litryn_layout_unit space = 0;
    for (size_t i = 0; flow->table_spaces && i + 1 < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v->result, i);
        const size_t p = line.selected.paragraph;
        if (line.flow.area || line.flow.region != r)
            continue;
        const bool across =
            litryn_paragraph_optimizer_line_at(v->result, i + 1).selected.paragraph != p &&
            p + 1 < flow->span_count && flow->span_columns[p + 1] > 1;
        space = across ? flow->table_spaces[2 * p + 1] : 0;
    }
    return space;
}

/* A band of columns that a paragraph across them closes ends where its lowest text or area does, or
 * the space below its table, in which an area stands. */
static bool bands_end(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                      const litryn_layout_unit *feet)
{
    for (size_t r = 0; v->bands && r < v->region_count;)
    {
        const litryn_paragraph_band band = v->bands[r];
        const litryn_layout_unit extent = v->regions[r].extent;
        /* The frames are alike. */
        const litryn_layout_unit room = litryn_paragraph_flow_region(flow, 0).extent - band.top;
        litryn_layout_unit lowest = 0;
        size_t next = r;
        for (; next < v->region_count && v->bands[next].frame == band.frame &&
               v->bands[next].top == band.top;
             ++next)
        {
            AREA_HOLDS(v->regions[next].extent == extent);
            const litryn_note_area area = area_of(v, next);
            const litryn_layout_unit notes = area.lines ? flow->note_gap + area.height : 0;
            const litryn_layout_unit below = feet[next] + space_below(flow, v, next);
            /* Text that fills its column with the space, above its notes, leaves it. */
            const litryn_layout_unit ends[3] = {lowest, feet[next] + notes,
                                                below + notes < room ? below : 0};
            for (size_t k = 0; k < 3; ++k)
                lowest = ends[k] > lowest ? ends[k] : lowest;
        }
        if (next < v->region_count && v->bands[next].frame == band.frame)
            AREA_HOLDS(lowest == extent);
        r = next;
    }
    return true;
}

/* Text without spacing fills its columns: where a line, of no table, starts another column of the
 * same band, the one before it, and any between them, has no room for it, nor, where it is the
 * first of those `held` in one column, for them all, each with the first line of a note marked
 * there. */
static bool text_fills(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                       const litryn_layout_unit *feet, const held_lines *held)
{
    for (size_t i = 1; i < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v->result, i);
        const size_t end = line.flow.region;
        size_t r = litryn_paragraph_optimizer_line_at(v->result, i - 1).flow.region;
        if (of_note(flow, line.selected.paragraph) || end >= area_regions(flow, v))
            break;
        if (litryn_paragraph_flow_cell(flow, line.selected.paragraph) ||
            (v->bands && (v->bands[r].columns > 1 || v->bands[end].columns > 1)))
            continue;
        const bool first = held && i == held->first;
        for (; r < end; ++r)
        {
            const litryn_layout_unit extent = area_room(flow, v, r);
            litryn_layout_unit used = feet[r];
            const litryn_note_area area = area_of(v, r);
            used += area.lines ? flow->note_gap + area.height : 0;
            const litryn_layout_unit need =
                lines_need(flow, v, i, first ? held->count : 1, area.lines != 0) +
                (first ? held->rest : 0);
            AREA_HOLDS(used + need > extent);
        }
    }
    return true;
}

/* The lowest end of each region's text lines. */
static void line_feet(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                      litryn_layout_unit *feet)
{
    const size_t regions = area_regions(flow, v);
    memset(feet, 0, regions * sizeof(*feet));
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v->result, i);
        const litryn_layout_unit end = l.flow.block_start + l.flow.above + l.flow.below;
        if (l.flow.region < regions && !of_note(flow, l.selected.paragraph) &&
            end > feet[l.flow.region])
            feet[l.flow.region] = end;
    }
}

/* Those of a text whose table's cells hold a line each: a cell ends its inset below its line, its
 * row the least height below its top, and the footer rows stand again below a part of the table
 * that goes on in another region. */
static void table_feet(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                       litryn_layout_unit *feet)
{
    line_feet(flow, v, feet);
    litryn_layout_unit footers = 0;
    size_t after = SIZE_MAX; /* The region of the table's line after this one. */
    for (size_t i = v->line_count; i-- > 0;)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v->result, i);
        const size_t cell = l.selected.paragraph;
        if (!litryn_paragraph_flow_cell(flow, cell))
            continue;
        size_t row = cell;
        while (!(flow->cells[row] & LITRYN_FLOW_ROW_CLOSES))
            ++row;
        const litryn_layout_unit inset =
            l.flow.block_start + l.flow.above + l.flow.below + flow->spacing[cell].after;
        const litryn_layout_unit least = l.flow.block_start + flow->row_heights[row];
        litryn_layout_unit end = inset > least ? inset : least;
        if (litryn_paragraph_flow_row_role(flow, cell) == LITRYN_FLOW_ROW_FOOTER)
            footers += end - l.flow.block_start;
        else if (after != SIZE_MAX && after != l.flow.region)
            end += footers;
        after = l.flow.region;
        if (l.flow.region < area_regions(flow, v) && end > feet[l.flow.region])
            feet[l.flow.region] = end;
    }
}

/* A line of 'Q' stands taller both above and below its baseline than another. */
static litryn_result row_height(void *user, const litryn_line_compose_view *v, size_t line,
                                litryn_paragraph_vertical *out)
{
    const litryn_result status = region_height(user, v, line, out);
    out->below = out->above > 12 ? 20 : out->below;
    return status;
}

/* Where text line `line` starts, set without a wrap or a note in a frame of two columns, one of
 * which holds it all. */
static bool line_starts(setup *s, backend *b, spacing *p, const litryn_paragraph_flow *given,
                        size_t line, size_t *start)
{
    static const litryn_paragraph_region regions[2] = {{60, 10000}, {60, 10000}};
    litryn_paragraph_flow flow = *given;
    flow.regions = regions;
    flow.region_count = 2;
    flow.vertical = row_height;
    flow.balance = NULL;
    flow.wraps = NULL;
    flow.wrap_count = 0;
    litryn_paragraph_optimizer_request q = request(s, b, p, 60);
    q.flow = &flow;
    litryn_paragraph_optimizer_report report;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &report, &v));
    *start = litryn_paragraph_optimizer_line_at(v.result, line).selected.logical_start;
    litryn_paragraph_optimizer_destroy(report.result);
    return true;
}

/* A build that an allocation fails leaves nothing behind. */
static bool failed_allocations(const litryn_paragraph_optimizer_request *q)
{
    test_allocator_state memory = {0};
    litryn_paragraph_optimizer_report report;
    CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), q, &report) == LITRYN_OK &&
          report.result);
    const size_t sites = memory.attempts;
    litryn_paragraph_optimizer_destroy(report.result);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), q, &report) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* The region of line i. */
static size_t line_region(const litryn_paragraph_optimizer_view *v, size_t i)
{
    return litryn_paragraph_optimizer_line_at(v->result, i).flow.region;
}

/* All the text stands in regions, which are enough for it unless the line with the mark and the
 * note's first fit in none, and that one in its mark's, or below the band across that holds it; so
 * do the lines `held` in one, where that has room for them below what is carried there. */
static bool text_stands(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                        const held_lines *held)
{
    size_t text_lines = 0, mark = 0;
    bool stands = true;
    for (; text_lines < v->line_count; ++text_lines)
    {
        const litryn_paragraph_optimizer_line l =
            litryn_paragraph_optimizer_line_at(v->result, text_lines);
        if (of_note(flow, l.selected.paragraph))
            break;
        if (flow->note_count &&
            l.selected.logical_start <= litryn_text_notes_mark(flow->notes, 0).byte)
            mark = text_lines;
        stands &= l.flow.region < area_regions(flow, v);
    }
    if (flow->note_count && lines_need(flow, v, mark, 1, false) > area_room(flow, v, 0))
        return true;
    if (flow->note_count && stands && !(v->bands && v->bands[line_region(v, mark)].columns > 1))
        stands = line_region(v, text_lines) == line_region(v, mark);
    if (!stands)
        fprintf(stderr, "the text or the note's first line stands in no region\n");
    if (!stands || !held)
        return stands;
    const size_t r = line_region(v, held->first);
    litryn_layout_unit need = held->rest + lines_need(flow, v, held->first, held->count, false);
    const litryn_note_area area = area_of(v, r);
    if (area.lines && line_region(v, mark) < r)
        need += flow->note_gap + area.height;
    for (size_t i = 1; i < held->count; ++i)
        stands &= need > area_room(flow, v, r) || line_region(v, held->first + i) == r;
    if (!stands)
        fprintf(stderr, "lines %zu to %zu stand in two columns\n", held->first,
                held->first + held->count - 1);
    return stands;
}

/* The text, its last paragraph a note's body whose mark stands on text line `marked` (SIZE_MAX: it
 * has no note), set in regions of every extent from `least` to 200, those of its lines `held` (or
 * NULL) in one region: by the reference, the interactive build and the complete traversal alike,
 * and with a store's plans. */
static bool notes_below(const char *text, size_t marked, const litryn_paragraph_flow *given,
                        const held_lines *held, litryn_layout_unit least,
                        void (*feet_of)(const litryn_paragraph_flow *,
                                        const litryn_paragraph_optimizer_view *,
                                        litryn_layout_unit *))
{
    enum
    {
        REGIONS = 12,
        MADE = 48 /* Of bands. */
    };

    static const unsigned char identity[] = "notes-below";
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    const bool noted = marked != SIZE_MAX;
    size_t mark = 0;
    CHECK(!noted || line_starts(&s, &b, &p, given, marked, &mark));
    litryn_text_notes notes;
    CHECK(footnotes(&notes, &s.tv, &mark, noted));
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    for (litryn_layout_unit extent = least; extent <= 200; ++extent)
    {
        litryn_paragraph_region regions[REGIONS];
        for (size_t r = 0; r < REGIONS; ++r)
            regions[r] = (litryn_paragraph_region){60, extent};
        litryn_paragraph_flow flow = *given;
        flow.regions = regions;
        flow.region_count = REGIONS;
        flow.vertical = row_height;
        flow.notes = noted ? &notes : NULL;
        flow.note_count = noted;
        flow.note_gap = noted ? 5 : 0;
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &report, &v) && area_regions(&flow, &v) <= MADE);
        litryn_layout_unit feet[MADE];
        feet_of(&flow, &v, feet);
        if (!areas_below(&flow, &v, feet, true) || !bands_end(&flow, &v, feet) ||
            !text_stands(&flow, &v, held) ||
            (!flow.wrap_count && !flow.spacing_count && !text_fills(&flow, &v, feet, held)))
        {
            fprintf(stderr, "notes below: \"%s\", its mark on line %zu, in regions of %lld\n", text,
                    marked, (long long)extent);
            for (size_t i = 0; i < v.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(v.result, i);
                fprintf(stderr, "  line %zu of paragraph %zu: region %zu, %lld to %lld%s\n", i,
                        line.selected.paragraph, line.flow.region, (long long)line.flow.block_start,
                        (long long)(line.flow.block_start + line.flow.above + line.flow.below),
                        line.flow.area ? " of its notes" : "");
            }
            return false;
        }
        /* A trial for each height at which another line fits one of two columns, of two bands. */
        CHECK(report.balance_trials <= 4 * v.line_count);
        CHECK(differential(&q, true, false, NULL));
        CHECK(extent != least || failed_allocations(&q));
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse_verify = extent % 2 != 0;
        litryn_paragraph_optimizer_report warm;
        litryn_paragraph_optimizer_view w;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                           &warm) == LITRYN_OK &&
              warm.result && litryn_paragraph_optimizer_get(warm.result, &w) == LITRYN_OK &&
              same_placement(&w, &v) && same_areas(&w, &v));
        litryn_paragraph_optimizer_destroy(warm.result);
        litryn_paragraph_optimizer_destroy(report.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_text_notes_destroy(&notes);
    cleanup(&s);
    return true;
}

enum
{
    AREA_CELL = LITRYN_FLOW_CELL_OPENS | LITRYN_FLOW_CELL_CLOSES | LITRYN_FLOW_CELL_TOP,
    AREA_ROW = AREA_CELL | LITRYN_FLOW_ROW_OPENS | LITRYN_FLOW_ROW_CLOSES
};

static bool notes_below_rows(void)
{
    enum
    {
        ROW = 3 /* Its first cell's line; the second's follows it. */
    };

    static const char text[] = "a\\newline()a\\newline()a\n\nb\n\nc\n\nd\n\n"
                               "n\\newline()n\\newline()n\\newline()n";
    static const unsigned char cells[5] = {
        [1] = AREA_CELL | LITRYN_FLOW_ROW_OPENS | LITRYN_FLOW_TABLE_OPENS,
        [2] = AREA_CELL | LITRYN_FLOW_ROW_CLOSES | LITRYN_FLOW_TABLE_CLOSES};
    static const litryn_paragraph_keep keeps[5] = {[1] = {.with_next = 1}};
    for (litryn_layout_unit inset = 0; inset <= 36; inset += 9)
        for (litryn_layout_unit least = 0; least <= 48; least += 24)
            for (size_t marked = ROW; marked < ROW + 2; ++marked)
            {
                const litryn_paragraph_block_space spaces[5] = {[1] = {.after = inset}};
                const litryn_layout_unit heights[5] = {[2] = least};
                const litryn_paragraph_flow flow = {.spacing = spaces,
                                                    .spacing_count = 5,
                                                    .keeps = keeps,
                                                    .keep_count = 5,
                                                    .cells = cells,
                                                    .row_heights = heights,
                                                    .cell_count = 5};
                CHECK(notes_below(text, marked, &flow, NULL, 85, table_feet));
            }
    return true;
}

/* Lines on both sides of a wrap, the first of each row the taller. */
static bool notes_below_stretches(void)
{
    static const char text[] = "Q\\newline()b\\newline()c\\newline()d\\newline()e\n\n"
                               "n\\newline()n\\newline()n\\newline()n";
    static const litryn_paragraph_wrap wraps[] = {{0, 0, 70, 25, 35, false},
                                                  {1, 0, 70, 25, 35, false}};
    for (size_t marked = 0; marked < 4; ++marked)
    {
        const litryn_paragraph_flow flow = {.wraps = wraps, .wrap_count = 2};
        CHECK(notes_below(text, marked, &flow, NULL, 60, line_feet));
    }
    return true;
}

/* A drop cap deeper than its paragraph ends 20 lower for each line it lacks. */
static void cap_feet(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                     litryn_layout_unit *feet)
{
    line_feet(flow, v, feet);
    const litryn_paragraph_optimizer_paragraph p =
        litryn_paragraph_optimizer_paragraph_at(v->result, 1);
    const litryn_paragraph_optimizer_line l =
        litryn_paragraph_optimizer_line_at(v->result, p.first_line + p.line_count - 1);
    const size_t depth = flow->cap_lines[1];
    const litryn_layout_unit end =
        l.flow.block_start + l.flow.above + l.flow.below +
        (depth > p.line_count ? 20 * (litryn_layout_unit)(depth - p.line_count) : 0);
    if (l.flow.region < area_regions(flow, v) && end > feet[l.flow.region])
        feet[l.flow.region] = end;
}

/* Lines that must share a column, of the third paragraph's before them on, a short note or one
 * longer than a column marked on each of them and beside them: a heading kept with two lines of the
 * next paragraph, one kept with it that way below another, the lines `orphans` asks, a paragraph
 * kept together, also in columns too low for it, and a drop cap's lines, more of them than its
 * paragraph has or not. */
static bool notes_below_keeps(void)
{
    enum
    {
        PARAGRAPHS = 6,
        BEFORE = 2 /* The lines of the first paragraph. */
    };

    static const struct
    {
        const char *text;
        litryn_paragraph_keep keeps[PARAGRAPHS];
        unsigned char cap;
        held_lines held;
        litryn_layout_unit least;
        litryn_paragraph_block_space heading; /* Spacing around the second paragraph. */
    } cases[] = {
        {"h\n\nb\\newline()b\\newline()b\\newline()b",
         {[1] = {.with_next = 2}},
         0,
         {BEFORE, 3, 0},
         85,
         {0, 0}},
        {"h\n\nb\\newline()b\\newline()b\\newline()b",
         {[1] = {.with_next = 2}},
         0,
         {BEFORE, 3, 0},
         105,
         {9, 7}},
        {"h\n\nh\n\nb\\newline()b\\newline()b",
         {[1] = {.with_next = 1}, [2] = {.with_next = 2}},
         0,
         {BEFORE, 4, 0},
         105,
         {0, 0}},
        {"b\\newline()b\\newline()b\\newline()b\n\nc",
         {[1] = {.minimum_before = 3}},
         0,
         {BEFORE, 3, 0},
         85,
         {0, 0}},
        {"b\\newline()b\\newline()b\n\nc",
         {[1] = {.together = true}},
         0,
         {BEFORE, 3, 0},
         45,
         {0, 0}},
        {"b\\newline()b\\newline()b\\newline()b\n\nc", {{0}}, 3, {BEFORE, 3, 0}, 85, {0, 0}},
        {"b\n\nc\\newline()c", {{0}}, 3, {BEFORE, 1, 40}, 85, {0, 0}},
        {"b\\newline()b\n\nc\\newline()c", {{0}}, 3, {BEFORE, 2, 20}, 85, {0, 0}},
    };

    static const char *const notes[] = {
        "n\\newline()n", "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()"
                         "n\\newline()n\\newline()n\\newline()n"};
    static const litryn_layout_unit widths[PARAGRAPHS] = {5, 5, 5, 5, 5, 5};
    static const litryn_layout_unit pitches[PARAGRAPHS] = {20, 20, 20, 20, 20, 20};
    static const size_t ends[PARAGRAPHS] = {1, 1, 1, 1, 1, 1};
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
        for (size_t long_note = 0; long_note < 2; ++long_note)
        {
            char text[256];
            snprintf(text, sizeof(text), "a\\newline()a\n\n%s\n\n%s", cases[k].text,
                     notes[long_note]);
            const unsigned char caps[PARAGRAPHS] = {[1] = cases[k].cap};
            const litryn_paragraph_block_space spaces[PARAGRAPHS] = {[1] = cases[k].heading};
            const bool spaced = cases[k].heading.after != 0;
            size_t paragraphs = 1;
            for (const char *at = text; (at = strstr(at, "\n\n")) != NULL; at += 2)
                ++paragraphs;
            litryn_paragraph_flow flow = {.keeps = cases[k].keeps,
                                          .keep_count = paragraphs,
                                          .spacing = spaced ? spaces : NULL,
                                          .spacing_count = spaced ? paragraphs : 0};
            if (cases[k].cap)
            {
                flow.cap_lines = caps;
                flow.cap_widths = widths;
                flow.cap_pitches = pitches;
                flow.cap_ends = ends;
                flow.cap_count = paragraphs;
            }
            for (size_t marked = BEFORE - 1; marked <= BEFORE + cases[k].held.count; ++marked)
                CHECK(notes_below(text, marked, &flow, &cases[k].held, cases[k].least,
                                  cases[k].cap ? cap_feet : line_feet));
        }
    return true;
}

/* A header row and the first body row share a column, a short note or a long one marked in either
 * or in the row after them. */
static bool notes_below_kept_rows(void)
{
    static const char *const texts[] = {"a\\newline()a\n\nh\n\nr\n\nr\n\nr\n\nn\\newline()n",
                                        "a\\newline()a\n\nh\n\nr\n\nr\n\nr\n\n"
                                        "n\\newline()n\\newline()n\\newline()n\\newline()"
                                        "n\\newline()n\\newline()n\\newline()n\\newline()n"};
    static const unsigned char cells[6] = {[1] = AREA_ROW | LITRYN_FLOW_TABLE_OPENS,
                                           [2] = AREA_ROW,
                                           [3] = AREA_ROW,
                                           [4] = AREA_ROW | LITRYN_FLOW_TABLE_CLOSES};
    static const litryn_paragraph_keep keeps[6] = {[1] = {.with_next = 1}};
    static const litryn_layout_unit heights[6] = {[3] = 24};
    static const held_lines held = {2, 2, 0};
    for (size_t k = 0; k < 2; ++k)
        for (litryn_layout_unit inset = 0; inset <= 9; inset += 9)
            for (size_t marked = 1; marked < 5; ++marked)
            {
                const litryn_paragraph_block_space spaces[6] = {[1] = {.after = inset},
                                                                [2] = {.after = inset}};
                const litryn_paragraph_flow flow = {.spacing = spaces,
                                                    .spacing_count = 6,
                                                    .keeps = keeps,
                                                    .keep_count = 6,
                                                    .cells = cells,
                                                    .row_heights = heights,
                                                    .cell_count = 6};
                CHECK(notes_below(texts[k], marked, &flow, &held, 85, table_feet));
            }
    return true;
}

/* Two columns a frame, and a paragraph across them, S, that closes the band above it: balanced
 * where it holds no table, else as high as its table's rows, the footer rows repeated below the
 * part that goes on in the second column. The note is long enough to be carried into the band's
 * second column, into the band below S and into the next frame. */
static bool notes_below_bands(void)
{
    static const unsigned char starts[12] = {3, 0, 3, 0, 3, 0, 3, 0, 3, 0, 3, 0};
    static const unsigned char balance[12] = {3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1};
    static const bool right[9] = {false};

    static const char plain[] =
        "a\\newline()a\\newline()a\\newline()a\\newline()a\n\nS\n\nb\\newline()b\\newline()b\n\n"
        "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n";
    for (unsigned last = 0; last < 2; ++last)
        for (size_t marked = 0; marked < 9; ++marked)
        {
            static const unsigned across[4] = {[1] = 2};
            static const litryn_layout_unit measures[4] = {[1] = 130};
            const litryn_paragraph_flow flow = {.region_starts = starts,
                                                .balance = last ? balance : NULL,
                                                .span_columns = across,
                                                .span_right = right,
                                                .span_measures = measures,
                                                .span_count = 4};
            CHECK(notes_below(plain, marked, &flow, NULL, 45, line_feet));
        }

    /* The text ends in the paragraph across them, and a note marked above it, or in it, goes on
     * below it in columns opened there. */
    static const char last_across[] =
        "a\\newline()a\\newline()a\n\nS\n\n"
        "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n";
    for (unsigned last = 0; last < 2; ++last)
        for (size_t marked = 0; marked < 4; ++marked)
        {
            static const unsigned across[3] = {[1] = 2};
            static const litryn_layout_unit measures[3] = {[1] = 130};
            const litryn_paragraph_flow flow = {.region_starts = starts,
                                                .balance = last ? balance : NULL,
                                                .span_columns = across,
                                                .span_right = right,
                                                .span_measures = measures,
                                                .span_count = 3};
            CHECK(notes_below(last_across, marked, &flow, NULL, 45, line_feet));
        }

    /* A paragraph kept together that goes on in the second column, no column being high enough for
     * it, its lines alike or one of them taller, and a table's row below it: what the note has yet
     * to place when the text leaves the first column stands there too, and the band is as high as
     * that needs. */
    static const char *const together[] = {
        "b\\newline()b\\newline()b\\newline()b\\newline()b\\newline()b\n\nr\n\nS\n\nc\n\n"
        "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
        "b\\newline()Q\n\nr\n\nS\n\nc\n\nn\\newline()n\\newline()n"};
    for (size_t m = 0; m < 7 + 4; ++m)
    {
        const size_t marked = m % 7;
        static const litryn_paragraph_keep keeps[5] = {{.together = true},
                                                       [4] = {.minimum_before = 2}};
        static const unsigned char cells[5] = {[1] = AREA_ROW | LITRYN_FLOW_TABLE_OPENS |
                                                     LITRYN_FLOW_TABLE_CLOSES};
        static const unsigned across[5] = {[2] = 2};
        static const litryn_layout_unit measures[5] = {[2] = 130}, heights[5] = {0};
        static const litryn_paragraph_block_space spaces[5] = {{0}};
        const litryn_paragraph_flow flow = {.region_starts = starts,
                                            .span_columns = across,
                                            .span_right = right,
                                            .span_measures = measures,
                                            .span_count = 5,
                                            .spacing = spaces,
                                            .spacing_count = 5,
                                            .keeps = keeps,
                                            .keep_count = 5,
                                            .cells = cells,
                                            .row_heights = heights,
                                            .cell_count = 5};
        CHECK(notes_below(together[m / 7], marked, &flow, NULL, 65, table_feet));
    }

    /* A table of one to four rows and a footer row, the last of them kept with it: in the first
     * column with the note's first lines alone, or going on in the second; and without a note.
     * Below it no space, less than a note takes with its gap, or more. */
    enum
    {
        ROWS = 4,
        PARAGRAPHS = ROWS + 5
    };

    for (size_t given = 0; given < 3 * ROWS; ++given)
    {
        static const litryn_layout_unit below[3] = {0, 6, 48};
        const size_t rows = given % ROWS + 1;
        char text[128] = "a\n\n";
        unsigned char cells[PARAGRAPHS] = {0}, roles[PARAGRAPHS] = {0};
        litryn_paragraph_keep keeps[PARAGRAPHS] = {[0] = {0}};
        litryn_paragraph_block_space spaces[PARAGRAPHS] = {[0] = {0}};
        litryn_layout_unit heights[PARAGRAPHS] = {0}, measures[PARAGRAPHS] = {0};
        litryn_layout_unit beside[2 * PARAGRAPHS] = {0};
        unsigned across[PARAGRAPHS] = {0};
        for (size_t row = 1; row <= rows; ++row)
        {
            strcat(text, "r\n\n");
            cells[row] = AREA_ROW;
            spaces[row].after = row < rows ? 12 : 0;
        }
        strcat(text, "f\n\nS\n\nb\\newline()b\n\n"
                     "n\\newline()n\\newline()n\\newline()n\\newline()n");
        cells[1] |= LITRYN_FLOW_TABLE_OPENS;
        heights[rows] = 40;
        keeps[rows].with_next = 1;
        cells[rows + 1] = AREA_ROW | LITRYN_FLOW_TABLE_CLOSES;
        roles[rows + 1] = LITRYN_FLOW_ROW_FOOTER;
        spaces[rows + 1].after = 6;
        beside[2 * rows + 3] = below[given / ROWS];
        across[rows + 2] = 2;
        measures[rows + 2] = 130;
        const litryn_paragraph_flow flow = {.region_starts = starts,
                                            .span_columns = across,
                                            .span_right = right,
                                            .span_measures = measures,
                                            .span_count = rows + 5,
                                            .spacing = spaces,
                                            .spacing_count = rows + 5,
                                            .keeps = keeps,
                                            .keep_count = rows + 5,
                                            .cells = cells,
                                            .row_heights = heights,
                                            .row_roles = roles,
                                            .table_spaces = beside,
                                            .cell_count = rows + 5};
        for (size_t marked = 0; marked < rows + 5; ++marked)
            CHECK(notes_below(text, marked, &flow, NULL, 95, table_feet));
        CHECK(notes_below(text, SIZE_MAX, &flow, NULL, 95, table_feet));
    }
    return true;
}

enum
{
    REST_PARAGRAPHS = 7,
    REST_NOTES = 4
};

/* A text and its notes in columns, and what each column holds. */
typedef struct rest_case
{
    const char *text;
    size_t notes;                     /* How many (zero: one), the text's last paragraphs, */
    bool noteless;                    /* or none. */
    size_t marked[REST_NOTES];        /* The lines with their marks, beside each other in one. */
    litryn_layout_unit extent, later; /* Of the columns; from column `at` on, where not that, */
    size_t at, until;                 /* up to column `until` (zero: all). */
    size_t columns;                   /* All there are (zero: enough). */
    bool frames;                      /* Each column is a frame's. */
    bool balanced;                    /* Two columns a frame, the last one's balanced. */
    litryn_paragraph_keep keeps[REST_PARAGRAPHS];
    unsigned char caps[REST_PARAGRAPHS]; /* The lines of each paragraph's drop cap. */
    /* The text's last paragraphs, the cells of a table: a letter each, `h` in a header row and `f`
     * in a footer row, the rows it spans after it where they are more than one, a space between two
     * rows. */
    const char *table;
    litryn_layout_unit inset; /* Below each of the text's paragraphs. */
    litryn_layout_unit above; /* The space between two of them, which a column's top drops */
    bool padded;              /* or keeps. */
    unsigned lanes;           /* What its last paragraph is split into. */
    size_t across;            /* The paragraph set across two columns, not the first. */
    litryn_layout_unit gap;   /* Above a column's notes; zero for 5. */
    bool wrapped; /* An object in the first column, two letters to its left and right. */
    /* "lines of the text+lines of the notes" a column, `!` after notes past its end; those overset
     * last. */
    const char *holds;
    /* The paragraphs that gave way, by number, `r` after one that opens a part of its table without
     * the repeated rows, `o` after one with a line, or in a table's row, past its column's end
     * (NULL: none). */
    const char *gave;
} rest_case;

/* What given->table makes of the paragraphs before `end`: a row's cells, header rows, the row above
 * a footer row and rows that a cell spans are kept with what comes next. */
static void rest_table(const rest_case *given, size_t end, unsigned char *cells,
                       unsigned char *roles, unsigned *spans, litryn_paragraph_keep *keeps)
{
    const char *table = given->table;
    size_t cell = end;
    for (const char *at = table; *at; ++at)
        cell -= *at >= 'a';
    cells[cell] = LITRYN_FLOW_TABLE_OPENS;
    cells[end - 1] |= LITRYN_FLOW_TABLE_CLOSES;
    unsigned spanned = 0; /* How many rows from this one on a cell spans. */
    bool opens = true;
    for (const char *at = table; *at;)
    {
        const char role = *at++;
        const unsigned rows = *at >= '1' && *at <= '9' ? (unsigned)(*at++ - '0') : 1;
        const bool closes = !*at || *at == ' ';
        spanned = rows > spanned ? rows : spanned;
        cells[cell] |=
            AREA_CELL | (opens ? LITRYN_FLOW_ROW_OPENS : 0) | (closes ? LITRYN_FLOW_ROW_CLOSES : 0);
        roles[cell] = role == 'h'   ? LITRYN_FLOW_ROW_HEADER
                      : role == 'f' ? LITRYN_FLOW_ROW_FOOTER
                                    : LITRYN_FLOW_ROW_BODY;
        spans[cell] = rows;
        /* A footer row is kept with the row above it. */
        keeps[cell].with_next =
            !closes || (*at && (role == 'h' || spanned > 1 || strchr("f", at[1])));
        spanned -= closes;
        opens = closes;
        at += *at == ' ';
        ++cell;
    }
}

static bool rest_follows(const rest_case *given, size_t number, litryn_paragraph_reuse *reuse)
{
    enum
    {
        PARAGRAPHS = REST_PARAGRAPHS,
        COLUMNS = 8,
        MADE = 3 * COLUMNS /* Of bands. */
    };

    static const unsigned char identity[] = "rests-follow";
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, given->text, 0, &b, LITRYN_TYPESETTING_LTR));
    CHECK(hyphenate(&s, &l));
    const size_t paragraphs = s.tv.paragraph_count;
    const unsigned note_count = given->noteless ? 0 : given->notes ? (unsigned)given->notes : 1;
    const size_t bodies_from = paragraphs - note_count;
    CHECK(paragraphs <= PARAGRAPHS);
    litryn_paragraph_region regions[COLUMNS];
    unsigned char starts[COLUMNS], balance[COLUMNS];
    for (size_t r = 0; r < COLUMNS; ++r)
    {
        const bool later =
            given->later && r >= (given->at ? given->at : 1) && (!given->until || r < given->until);
        regions[r] = (litryn_paragraph_region){60, later ? given->later : given->extent};
        starts[r] = !r || given->frames || (given->balanced && r % 2 == 0);
        balance[r] = r % 2 == 0 ? 3 : 1;
    }
    litryn_paragraph_keep keeps[PARAGRAPHS];
    memcpy(keeps, given->keeps, sizeof(keeps));
    litryn_paragraph_flow flow = {.regions = regions,
                                  .region_count = given->columns ? given->columns : COLUMNS,
                                  .region_starts = starts,
                                  .balance = given->balanced ? balance : NULL,
                                  .vertical = row_height,
                                  .keeps = keeps,
                                  .keep_count = paragraphs};
    unsigned char cells[PARAGRAPHS] = {0};
    unsigned char roles[PARAGRAPHS] = {0};
    unsigned spans[PARAGRAPHS] = {0};
    unsigned lanes[PARAGRAPHS] = {0};
    size_t ends[PARAGRAPHS];
    litryn_layout_unit widths[PARAGRAPHS], pitches[PARAGRAPHS], measures[PARAGRAPHS];
    static const litryn_layout_unit heights[PARAGRAPHS] = {0};
    litryn_paragraph_block_space spaces[PARAGRAPHS];
    litryn_layout_unit kept_before[PARAGRAPHS];
    for (size_t i = 0; i < PARAGRAPHS; ++i)
    {
        spaces[i] = (litryn_paragraph_block_space){i && i < bodies_from ? given->above : 0,
                                                   i < bodies_from ? given->inset : 0};
        kept_before[i] = given->padded ? spaces[i].before : 0;
        ends[i] = 1;
        widths[i] = 5;
        pitches[i] = 20;
        measures[i] = 25;
    }
    static const unsigned char no_caps[PARAGRAPHS] = {0};
    if (memcmp(given->caps, no_caps, sizeof(no_caps)) != 0)
    {
        flow.cap_lines = given->caps;
        flow.cap_widths = widths;
        flow.cap_pitches = pitches;
        flow.cap_ends = ends;
        flow.cap_count = paragraphs;
    }
    if (given->table)
    {
        rest_table(given, bodies_from, cells, roles, spans, keeps);
        flow.cells = cells;
        flow.row_heights = heights;
        flow.row_roles = roles;
        flow.row_spans = spans;
        flow.cell_count = paragraphs;
    }
    if (given->inset || given->above)
    {
        flow.spacing = spaces;
        flow.spacing_count = paragraphs;
        flow.kept_before = kept_before;
    }
    if (given->lanes)
    {
        lanes[bodies_from - 1] = given->lanes;
        flow.split_lanes = lanes;
        flow.split_measures = measures;
        flow.split_count = paragraphs;
    }
    unsigned across[PARAGRAPHS] = {0};
    litryn_layout_unit across_measures[PARAGRAPHS] = {0};
    static const bool right[PARAGRAPHS] = {false};
    if (given->across)
    {
        across[given->across] = 2;
        across_measures[given->across] = 130;
        flow.span_columns = across;
        flow.span_right = right;
        flow.span_measures = across_measures;
        flow.span_count = paragraphs;
    }
    static const litryn_paragraph_wrap wrap = {0, 0, 70, 25, 35, false};
    flow.wraps = given->wrapped ? &wrap : NULL;
    flow.wrap_count = given->wrapped;
    size_t marks[REST_NOTES] = {0};
    for (size_t n = 0; n < note_count; ++n)
    {
        CHECK(line_starts(&s, &b, &p, &flow, given->marked[n], &marks[n]));
        marks[n] = n && marks[n] <= marks[n - 1] ? marks[n - 1] + 1 : marks[n];
    }
    litryn_text_notes footed;
    CHECK(footnotes(&footed, &s.tv, marks, note_count));
    if (note_count)
    {
        flow.notes = &footed;
        flow.note_count = note_count;
        flow.note_gap = given->gap ? given->gap : 5;
    }
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 60);
    q.flow = &flow;
    q.reuse = reuse;
    q.reuse_identity = reuse ? identity : NULL;
    q.reuse_identity_length = reuse ? sizeof(identity) : 0;
    litryn_paragraph_optimizer_report report;
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                       &report) == LITRYN_OK &&
          report.result && litryn_paragraph_optimizer_get(report.result, &v) == LITRYN_OK);
    const size_t made = area_regions(&flow, &v);
    CHECK(made <= MADE);
    size_t lines[MADE + 1] = {0}, held = 0;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v.result, i);
        if (!of_note(&flow, line.selected.paragraph))
            ++lines[line.flow.region < made ? line.flow.region : MADE];
    }
    char holds[64] = "";
    for (size_t r = 0; r < made; ++r)
    {
        const litryn_note_area area = area_of(&v, r);
        if (lines[r] || area.lines)
            held += (size_t)snprintf(holds + held, sizeof(holds) - held, "%s%zu+%zu%s",
                                     held ? " " : "", lines[r], area.lines,
                                     area.height > area_room(&flow, &v, r) ? "!" : "");
    }
    if (lines[MADE])
        snprintf(holds + held, sizeof(holds) - held, " and %zu", lines[MADE]);
    if (strcmp(holds, given->holds) != 0)
        fprintf(stderr, "rest %zu of a note%s: %s, not %s\n", number,
                reuse ? ", with the plans of the one before" : "", holds, given->holds);
    char gave[64] = "";
    held = 0;
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const unsigned way = litryn_paragraph_optimizer_paragraph_at(v.result, i).gave;
        if (way)
            held += (size_t)snprintf(gave + held, sizeof(gave) - held, "%s%zu%s%s", held ? " " : "",
                                     i, way & LITRYN_PARAGRAPH_GAVE_ROWS ? "r" : "",
                                     way & LITRYN_PARAGRAPH_GAVE_ROOM ? "o" : "");
    }
    const char *gives = given->gave ? given->gave : "";
    if (strcmp(gave, gives) != 0)
        fprintf(stderr, "rest %zu of a note%s: %s gave way, not %s\n", number,
                reuse ? ", with the plans of the one before" : "", gave, gives);
    CHECK(strcmp(holds, given->holds) == 0 && strcmp(gave, gives) == 0);
    CHECK(reuse || differential(&q, true, false, NULL));
    litryn_paragraph_optimizer_destroy(report.result);
    litryn_text_notes_destroy(&footed);
    cleanup(&s);
    return true;
}

/* Each case alone, and with the plans the one before it left: the same text with other keeps, or in
 * other columns, is set by its own. */
static bool rests_follow_each(const rest_case *cases, size_t count)
{
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    for (size_t k = 0; k < count; ++k)
        CHECK(rest_follows(&cases[k], k, NULL) && rest_follows(&cases[k], k, reuse));
    litryn_paragraph_reuse_destroy(reuse);
    return true;
}

/* Where the rest of a note follows the lines its mark brought: below the first line its column may
 * end at, the text's widows counted in each region alone, else where the text leaves the column,
 * there line by line where the note's own keeps gave way at its mark. Text that no region takes
 * leaves in those it looked for room in what was carried into them. */
static bool rests_follow(void)
{
    static const char heading[] = "h\n\nb\\newline()b\\newline()b\\newline()b\\newline()b\n\n"
                                  "n\\newline()n\\newline()n\\newline()n";
    static const char body[] = "b\\newline()b\\newline()b\\newline()b\\newline()b\\newline()b"
                               "\\newline()b\\newline()b\n\n"
                               "n\\newline()n\\newline()n\\newline()n\\newline()n";
    static const char kept[] = "a\\newline()a\\newline()a\n\n"
                               "n\\newline()n\\newline()n\\newline()n\\newline()n";
    /* The second line is 57 high. */
    static const char tall[] = "b\\newline()Q\\newline()b\n\n"
                               "n\\newline()n\\newline()n\\newline()n\\newline()n";
    static const char two[] = "a\n\nh\n\nb\\newline()b\\newline()b\\newline()b\n\n"
                              "n\\newline()n\\newline()n\\newline()n\\newline()n\n\n"
                              "n\\newline()n";

    static const char capped[] = "b\\newline()b\\newline()b\\newline()b\n\nn";
    static const char above[] = "a\\newline()a\\newline()a\n\nS\n\nb\n\nn\\newline()n\\newline()n";
    static const char high[] = "a\n\nS\n\nb\\newline()b\n\nQ";
    static const char headed[] = "h\n\nb\\newline()b\\newline()b\n\nn";
    static const char past[] =
        "a\n\nS\n\nb\\newline()b\n\nn\\newline()n\\newline()n\\newline()n\\newline()n"
        "\\newline()n\\newline()n\\newline()n\\newline()n";

    static const rest_case cases[] = {
        {.text = heading, .extent = 85, .holds = "1+3 3+1 2+0"},
        {.text = heading, .keeps = {{.with_next = 1}}, .extent = 85, .holds = "2+2 2+2 2+0"},
        {.text = heading, .keeps = {{.with_next = 2}}, .extent = 85, .holds = "3+1 1+3 2+0"},
        {.text = heading, .keeps = {{.with_next = 2}}, .extent = 105, .holds = "3+2 3+2"},
        {.text = heading, .keeps = {{.with_next = 1}}, .extent = 105, .holds = "2+3 4+1"},
        {.text = body, .extent = 105, .holds = "1+4 4+1 3+0"},
        {.text = body, .keeps = {{.minimum_before = 3}}, .extent = 105, .holds = "3+2 2+3 3+0"},
        {.text = body, .marked = {5}, .extent = 105, .holds = "5+0 1+4 2+1"},
        {.text = body,
         .marked = {5},
         .keeps = {{.minimum_before = 2, .minimum_after = 3}},
         .extent = 105,
         .holds = "5+0 3+2 0+3"},
        {.text = kept, .extent = 65, .holds = "1+2 0+3 2+0"},
        {.text = kept,
         .keeps = {[1] = {.minimum_before = 3, .minimum_after = 2}},
         .extent = 65,
         .holds = "1+2 0+3 2+0"},
        /* The tall line does not fit below the first, where a third line of the note does. */
        {.text = tall,
         .keeps = {{.together = true}, {.minimum_before = 2, .minimum_after = 2}},
         .extent = 110,
         .holds = "1+3 1+2 1+0"},
        {.text = tall,
         .keeps = {{.together = true}, {.minimum_before = 2, .minimum_after = 2}},
         .extent = 90,
         .columns = 1,
         .holds = "1+3 and 2"},
        {.text = tall,
         .keeps = {[1] = {.minimum_before = 2, .minimum_after = 2}},
         .extent = 65,
         .later = 45,
         .columns = 3,
         .holds = "1+2 0+1 0+2 and 2"},
        /* A widow takes none of a drop cap's lines, nor of those a heading is kept with. */
        {.text = capped,
         .marked = {3},
         .caps = {3},
         .keeps = {{.minimum_after = 2}},
         .extent = 65,
         .holds = "3+0 1+1"},
        {.text = headed,
         .marked = {3},
         .keeps = {{.with_next = 2}, {.minimum_after = 2}},
         .extent = 65,
         .holds = "3+0 1+1"},
        /* What a line's own notes ask for is not what those before it are owed. */
        {.text = two,
         .notes = 2,
         .marked = {1, 2},
         .keeps = {[1] = {.with_next = 1}, [4] = {.together = true}},
         .extent = 190,
         .holds = "1+0 2+7 3+0"},
        /* The two columns below a paragraph across them are balanced with the one line that is
         * carried there, of a note begun above; not where its own goes on below their frame. */
        {.text = above,
         .marked = {2},
         .extent = 85,
         .balanced = true,
         .across = 1,
         .gap = 25,
         .holds = "2+0 1+2 1+0 0+1 1+0"},
        {.text = high,
         .marked = {1},
         .extent = 80,
         .balanced = true,
         .across = 1,
         .holds = "1+0 1+0 2+0 0+1"},
        /* A note goes on through the second of two columns that the text above ends in the first
         * of, and past a paragraph across them, where the text finds room beside the rest. */
        {.text = past, .extent = 85, .balanced = true, .across = 1, .holds = "1+3 0+4 1+0 0+2 2+0"},
    };

    return rests_follow_each(cases, sizeof(cases) / sizeof(*cases));
}

#define NOTE_LINES_6 "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n"

/* What must share a column, and with it what its notes must have there, may need more than any
 * column has: a line with two marks, the first note long, and lines that stand as one, a note
 * marked on each. At a column's top, where none up to the next frame's or page's first holds it
 * all, it stands so, with as many of the notes' lines as fit below it. */
static bool rests_give_way(void)
{
    static const char line[] = "bb\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char below[] = "a\n\nbb\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char lines[] = "b\\newline()b\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char lines_below[] = "a\n\nb\\newline()b\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char heading[] =
        "h\n\nb\\newline()b\\newline()b\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char rows[] = "h\n\nr\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char short_rows[] = "h\n\nr\n\nn\n\nn\\newline()n";
    static const char headers[] = "h\n\nh\n\nr\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char cells[] = "h\n\nh\n\nr\n\nr\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char lanes[] =
        "bb\\newline()b\\newline()b\\newline()b\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char row[] = "aa\n\naa\n\nn\\newline()n\n\nn";
    static const char footed[] = "r\\newline()r\n\nr\\newline()r\n\nr\\newline()r\\newline()r"
                                 "\n\nr\\newline()r\n\nf\n\nn";
    static const char filled[] = "a\n\nh\\newline()h\n\nr\n\nr\n\nf\n\nn";
    static const char beside[] = "bb bb bb\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char balanced[] = "bb\n\nn\\newline()n\\newline()n\\newline()n\n\nn";
    static const char carried[] =
        "a\n\nbb\n\nn\\newline()n\\newline()n\\newline()n\n\n" NOTE_LINES_6 "\n\nn";
    static const char short_carry[] = "a\n\nb\\newline()b\n\nn\\newline()n\\newline()n\\newline()n"
                                      "\n\n" NOTE_LINES_6 "\n\nn";
    static const char long_carry[] =
        "a\n\nb\\newline()b\n\n" NOTE_LINES_6 "\n\n" NOTE_LINES_6 "\n\nn";
    static const char high_carry[] =
        "aa\n\nh\n\nbb\n\n" NOTE_LINES_6
        "\n\nn\\newline()n\\newline()n\\newline()n\n\n" NOTE_LINES_6 "\n\nn";
    /* The second line of its first note is 57 high. */
    static const char high_note[] = "h\n\nb\\newline()b\n\nn\\newline()Q\n\nn\n\nn";
    static const char high_rows[] = "h\n\nr\\newline()r\n\n" NOTE_LINES_6 "\n\nn\\newline()n";
    static const char two[] = "h\n\nb\n\nn\\newline()n\\newline()n\\newline()n\n\nn";
    static const char kept[] =
        "h\n\nb\\newline()b\\newline()b\\newline()b\\newline()b\\newline()b\n\n" NOTE_LINES_6
        "\n\nn\\newline()n\n\n" NOTE_LINES_6;
    static const char chain[] =
        "b\\newline()b\\newline()b\\newline()b\n\nb\n\nb\n\nb\\newline()b\n\n"
        "n\\newline()n\\newline()n\\newline()n\\newline()n\n\n"
        "n\\newline()n\\newline()n\n\nn\\newline()n\\newline()n";
    static const char nine[] =
        "b\\newline()b\\newline()b\\newline()b\\newline()b\\newline()b"
        "\\newline()b\\newline()b\\newline()b\n\n" NOTE_LINES_6 "\n\nn\\newline()n";

    static const rest_case cases[] = {
        {.text = line, .notes = 2, .extent = 85, .holds = "1+3 0+4 0+1"},
        {.text = below, .notes = 2, .marked = {1, 1}, .extent = 85, .holds = "1+0 1+3 0+4 0+1"},
        /* One that holds it is waited for as far as the next frame's first. */
        {.text = line, .notes = 2, .extent = 85, .later = 205, .holds = "1+8"},
        {.text = line, .notes = 2, .extent = 85, .later = 205, .at = 2, .holds = "1+8"},
        {.text = line, .notes = 2, .extent = 85, .later = 205, .frames = true, .holds = "1+8"},
        {.text = line,
         .notes = 2,
         .extent = 85,
         .later = 205,
         .at = 2,
         .frames = true,
         .holds = "1+3 0+4 0+1"},
        {.text = line, .notes = 2, .extent = 85, .later = 105, .holds = "1+3 0+5"},
        /* The first two of three paragraphs kept together would stand in the next column with two
         * lines of each note, the three in none: the notes give way where they stand. */
        {.text = chain,
         .notes = 3,
         .marked = {3, 4, 5},
         .keeps = {[1] = {.with_next = 1},
                   [2] = {.with_next = 1},
                   [3] = {.together = true},
                   [5] = {.minimum_before = 2},
                   [6] = {.minimum_before = 2}},
         .extent = 145,
         .holds = "4+3 4+3 0+5"},
        /* Its drop cap's missing lines count with a paragraph's last. */
        {.text = line, .notes = 2, .caps = {3}, .extent = 85, .holds = "1+1 0+4 0+3"},
        {.text = lines,
         .notes = 2,
         .marked = {0, 1},
         .caps = {3},
         .extent = 85,
         .holds = "2+1 0+4 0+3"},
        {.text = lines_below,
         .notes = 2,
         .marked = {1, 2},
         .caps = {[1] = 3},
         .extent = 85,
         .holds = "1+0 2+1 0+4 0+3"},
        {.text = lines,
         .notes = 2,
         .marked = {0, 1},
         .caps = {3},
         .extent = 85,
         .later = 205,
         .holds = "2+7 0+1"},
        {.text = lines,
         .notes = 2,
         .marked = {0, 1},
         .caps = {3},
         .extent = 85,
         .later = 105,
         .holds = "2+1 0+5 0+2"},
        {.text = lines,
         .notes = 2,
         .marked = {0, 1},
         .caps = {3},
         .keeps = {[1] = {.together = true}},
         .extent = 85,
         .holds = "2+1 0+4 0+3"},
        {.text = heading,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 2}},
         .extent = 85,
         .holds = "3+1 0+4 1+3"},
        /* The heading and two lines count, not the third. */
        {.text = heading,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 2}},
         .extent = 85,
         .later = 205,
         .holds = "3+7 1+1"},
        /* The space above the second line, 10, counts wherever a column's top drops or keeps it. */
        {.text = rows,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 1}},
         .above = 10,
         .extent = 85,
         .later = 190,
         .holds = "2+1 0+7"},
        {.text = rows,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 1}},
         .above = 10,
         .extent = 85,
         .later = 195,
         .holds = "2+7 0+1"},
        {.text = rows,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 1}},
         .above = 10,
         .padded = true,
         .extent = 85,
         .later = 195,
         .holds = "2+7 0+1"},
        /* None of the notes' lines fits below it. */
        {.text = heading,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 3}},
         .extent = 85,
         .holds = "4+0 0+4 0+4"},
        /* As many fit as fit, whatever the note itself keeps together. */
        {.text = line,
         .notes = 2,
         .keeps = {[1] = {.together = true}},
         .extent = 85,
         .holds = "1+3 0+4 0+1"},
        /* The line below the two asks for its own note as ever. */
        {.text = high_note,
         .notes = 3,
         .marked = {0, 1, 2},
         .keeps = {{.with_next = 1}},
         .extent = 105,
         .holds = "2+1 0+2 1+1"},
        /* So do those lines of theirs that go on to a later column. */
        {.text = kept,
         .notes = 3,
         .marked = {0, 1, 5},
         .keeps = {{.with_next = 1}, {.together = true}, [4] = {.together = true}},
         .extent = 85,
         .holds = "4+0 0+4 0+4 3+1 0+4 0+1"},
        {.text = nine,
         .notes = 2,
         .marked = {0, 1},
         .caps = {3},
         .keeps = {{.minimum_after = 2}},
         .extent = 85,
         .holds = "3+1 0+4 1+3 3+0 2+0"},
        {.text = line, .notes = 2, .table = "r", .extent = 85, .holds = "1+3 0+4 0+1"},
        {.text = rows,
         .notes = 2,
         .marked = {0, 1},
         .table = "h r",
         .extent = 85,
         .holds = "2+2 0+4 0+2"},
        {.text = headers,
         .notes = 2,
         .marked = {0, 1},
         .table = "h h r",
         .extent = 85,
         .holds = "3+1 0+4 0+3"},
        {.text = rows,
         .notes = 2,
         .marked = {0, 1},
         .table = "h r",
         .extent = 85,
         .later = 185,
         .holds = "2+7 0+1"},
        /* A row stands whole. */
        {.text = high_rows,
         .notes = 2,
         .marked = {0, 1},
         .table = "h r",
         .extent = 85,
         .later = 185,
         .holds = "3+1 0+7"},
        /* The rows are 58 high, and 45 of notes make 103, wherever they stand. */
        {.text = short_rows,
         .notes = 2,
         .marked = {0, 1},
         .table = "h r",
         .inset = 9,
         .extent = 100,
         .holds = "2+1 0+2"},
        /* A row is as high as its highest cell. */
        {.text = cells,
         .notes = 2,
         .marked = {0, 2},
         .table = "hh rr",
         .extent = 85,
         .holds = "4+2 0+4 0+2"},
        {.text = cells,
         .notes = 2,
         .marked = {0, 2},
         .table = "hh rr",
         .extent = 85,
         .later = 185,
         .holds = "4+7 0+1"},
        /* A split paragraph parts first. */
        {.text = lanes, .notes = 2, .lanes = 2, .extent = 85, .holds = "1+3 0+4 3+1"},
        /* The notes of a split paragraph in a cell are its row's to place, as any cell's. */
        {.text = row,
         .notes = 2,
         .marked = {1, 1},
         .table = "rr",
         .lanes = 2,
         .extent = 65,
         .holds = "2+2 0+1"},
        {.text = row,
         .notes = 2,
         .marked = {0, 1},
         .table = "rr",
         .lanes = 2,
         .extent = 65,
         .holds = "2+2 0+1"},
        /* A footer row first stands at a column's top, 21 high. Held back so much, the row before
         * it goes there too, and below that it is 23: more than the first two rows leave. */
        {.text = footed,
         .marked = {9},
         .table = "r r r r f",
         .above = 2,
         .inset = 1,
         .extent = 105,
         .holds = "2+0 2+0 3+0 3+1"},
        /* No column holds the header row, 43 high, with a row below it, 23: it stands alone, and no
         * part has it again. */
        {.text = filled,
         .marked = {5},
         .table = "h r r f",
         .above = 2,
         .inset = 1,
         .extent = 64,
         .holds = "1+0 2+0 1+0 2+0 0+1",
         .gave = "1 3r"},
        {.text = beside, .notes = 2, .wrapped = true, .extent = 85, .holds = "2+3 0+4 1+1"},
        {.text = balanced, .notes = 2, .balanced = true, .extent = 105, .holds = "1+2 0+3"},
        {.text = two,
         .notes = 2,
         .marked = {0, 1},
         .keeps = {{.with_next = 1}},
         .balanced = true,
         .extent = 105,
         .holds = "2+2 0+3"},
        /* Below a carried note's lines too, where a line of its own notes fits. */
        {.text = carried,
         .notes = 3,
         .marked = {0, 1, 1},
         .extent = 85,
         .holds = "1+3 1+3 0+4 0+1"},
        {.text = carried,
         .notes = 3,
         .marked = {0, 1, 1},
         .extent = 65,
         .holds = "1+2 0+2 1+2 0+3 0+2"},
        /* A carry is waited for, in a column too low for its next line and in one with room left
         * above its next, of a drop cap's four lines. */
        {.text = carried,
         .notes = 3,
         .marked = {0, 1, 1},
         .extent = 85,
         .later = 22,
         .until = 2,
         .holds = "1+3 1+3 0+4 0+1"},
        {.text = high_carry,
         .notes = 4,
         .marked = {0, 0, 2, 2},
         .keeps = {[1] = {.with_next = 1}},
         .caps = {[4] = 4},
         .extent = 105,
         .holds = "1+4 0+2 0+4 2+3 0+4"},
        {.text = short_carry,
         .notes = 3,
         .marked = {0, 1, 2},
         .caps = {[1] = 3},
         .extent = 85,
         .holds = "1+3 0+1 2+1 0+4 0+2"},
        {.text = long_carry,
         .notes = 3,
         .marked = {0, 1, 2},
         .caps = {[1] = 3},
         .extent = 125,
         .holds = "1+5 2+3 0+5"},
    };

    return rests_follow_each(cases, sizeof(cases) / sizeof(*cases));
}

/* Text that no column from where it comes on holds stands alone at a column's top and runs past
 * its end, and what is kept together that none holds parts there: a header row and the first row
 * below it, a chain of paragraphs, a drop cap's lines, rows that a cell spans. A column that holds
 * it is waited for. */
static bool too_high_for_any(void)
{
    /* The line `Q` is 57 high, the others 20. */
    static const char line[] = "b\\newline()Q\\newline()b";
    static const char chain[] = "h\n\nh\n\nh\n\nb\\newline()b";
    static const char lines[] = "b\\newline()b\\newline()b\\newline()b\\newline()b";
    static const char first[] = "b\n\nb\\newline()b\n\nb\n\nb";
    static const char second[] = "b\n\nb\n\nb\\newline()b\n\nb\n\nb";
    static const char single[] = "b\n\nb\n\nb\n\nb";
    static const char high[] = "b\\newline()b\\newline()b\n\nb\n\nb\n\nb";
    static const char noted[] = "b\n\nn\\newline()Q\\newline()n";
    static const char headed[] = "h\n\nb\\newline()b\\newline()b\\newline()b\n\n"
                                 "n\\newline()n\\newline()n";
    static const rest_case cases[] = {
        {.text = line, .noteless = true, .extent = 45, .holds = "1+0 1+0 1+0", .gave = "0o"},
        {.text = line,
         .noteless = true,
         .extent = 45,
         .later = 60,
         .at = 3,
         .until = 4,
         .holds = "1+0 1+0 1+0"},
        {.text = chain,
         .noteless = true,
         .keeps = {{.with_next = 1}, {.with_next = 1}, {.with_next = 1}},
         .extent = 45,
         .holds = "2+0 2+0 1+0",
         .gave = "1"},
        {.text = chain,
         .noteless = true,
         .keeps = {{.with_next = 1}, {.with_next = 1}, {.with_next = 1}},
         .extent = 45,
         .later = 85,
         .holds = "4+0 1+0"},
        {.text = lines,
         .noteless = true,
         .caps = {3},
         .extent = 45,
         .holds = "2+0 2+0 1+0",
         .gave = "0"},
        {.text = lines,
         .noteless = true,
         .keeps = {{.minimum_before = 3, .minimum_after = 3}},
         .extent = 45,
         .holds = "2+0 2+0 1+0"},
        /* The space between a heading and the lines it asks for counts, with its note or without.
         */
        {.text = headed,
         .noteless = true,
         .keeps = {{.with_next = 2}},
         .above = 9,
         .extent = 65,
         .holds = "2+0 3+0 3+0",
         .gave = "0"},
        {.text = headed,
         .keeps = {{.with_next = 2}},
         .above = 9,
         .extent = 65,
         .holds = "1+2 2+1 2+0",
         .gave = "0"},
        /* A header row and the first row below it part where no column holds both; */
        {.text = first,
         .noteless = true,
         .table = "h r r r",
         .extent = 45,
         .holds = "1+0 2+0 1+0 1+0",
         .gave = "0"},
        /* where it leaves no room for a row further on, that part stands without it, */
        {.text = second,
         .noteless = true,
         .table = "h r r r r",
         .extent = 45,
         .holds = "2+0 2+0 1+0 1+0",
         .gave = "2r"},
        /* or without the footer row. */
        {.text = single,
         .noteless = true,
         .table = "h r r f",
         .extent = 45,
         .holds = "2+0 2+0",
         .gave = "1r 2r"},
        /* A row, a header row and a cell across two rows, each higher than any column. */
        {.text = high,
         .noteless = true,
         .table = "r r r r",
         .extent = 45,
         .holds = "3+0 2+0 1+0",
         .gave = "0o"},
        {.text = high,
         .noteless = true,
         .table = "h r r r",
         .extent = 45,
         .holds = "3+0 2+0 1+0",
         .gave = "0o 3r"},
        {.text = high,
         .noteless = true,
         .table = "r2r r r",
         .extent = 45,
         .holds = "5+0 1+0",
         .gave = "0o 1o"},
        /* Rows that a cell spans, which a column holds, and which none does. */
        {.text = first, .noteless = true, .table = "rr2 r r", .extent = 45, .holds = "4+0 1+0"},
        {.text = second,
         .noteless = true,
         .table = "rr3 r r r",
         .extent = 45,
         .holds = "2+0 2+0 2+0",
         .gave = "1 2"},
        {.text = noted, .extent = 45, .holds = "1+1 0+1! 0+1"},
    };

    return rests_follow_each(cases, sizeof(cases) / sizeof(*cases));
}

static bool notes_below_text(void)
{
    CHECK(notes_below_rows() && notes_below_stretches() && notes_below_bands() &&
          notes_below_keeps() && notes_below_kept_rows() && rests_follow() && rests_give_way() &&
          too_high_for_any());
    puts("PASS notes below their text: a table row's insets and least height, a taller line beside "
         "a wrap, footer rows repeated, bands closed by a paragraph across them and what a mark's "
         "column must hold counted, in regions of every extent; what no column holds; reuse equals "
         "cold");
    return true;
}
