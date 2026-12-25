/* Footnotes' areas and the text above them (paragraph_notes.c): an area stands below everything its
 * region's text takes, also what a line's own box does not tell: the foot of a table's row, below
 * its cells' insets and its least height, and that of the footer rows repeated below it where the
 * table goes on; the foot of a row of lines beside a wrap, one of which may end above it. So in a
 * band a paragraph across it closes (paragraph_bands.c), and where notes are carried through it and
 * into the next one. */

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
    return flow->note_count && flow->note_bodies[paragraph];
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

/* Every area stands below its region's text, which ends at `feet`, and holds what its room takes:
 * the note line after it, of a mark that stands there or before, has none. A band across columns
 * holds no area. Lines that their body's keeps hold together are not looked at, nor, where the text
 * is overset, regions it did not reach: their areas are not filled. */
static bool areas_below(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                        const litryn_layout_unit *feet)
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
    for (size_t r = 0, a = 0; r < regions && !(overset && r > reached); ++r)
    {
        const litryn_layout_unit extent = area_room(flow, v, r);
        const bool across = v->bands && v->bands[r].columns > 1;
        litryn_layout_unit used = feet[r] + flow->note_gap;
        AREA_HOLDS(feet[r] <= extent);
        if (a < v->area_count && area_at(v, a).region == r)
        {
            used += area_at(v, a).fill.height;
            next += area_at(v, a++).fill.lines;
            AREA_HOLDS(!across && used <= extent && next <= v->line_count);
        }
        if (across || next == v->line_count)
            continue;
        const litryn_paragraph_optimizer_line line =
            litryn_paragraph_optimizer_line_at(v->result, next);
        const litryn_paragraph_keep keep =
            litryn_paragraph_flow_keep(flow, line.selected.paragraph);
        const size_t mark = flow->note_marks[flow->note_bodies[line.selected.paragraph] - 1];
        size_t at = 0;
        while (litryn_paragraph_optimizer_line_at(v->result, at).selected.consumed_boundary <= mark)
            ++at;
        if (!keep.together && keep.minimum_before < 2 && keep.minimum_after < 2 &&
            litryn_paragraph_optimizer_line_at(v->result, at).flow.region <= r)
            AREA_HOLDS(used + line.flow.above + line.flow.below > extent);
    }
    return true;
}

/* A band of columns that a paragraph across them closes ends where its lowest text or area does. */
static bool bands_end(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                      const litryn_layout_unit *feet)
{
    for (size_t r = 0, a = 0; v->bands && r < v->region_count;)
    {
        const litryn_paragraph_band band = v->bands[r];
        const litryn_layout_unit extent = v->regions[r].extent;
        litryn_layout_unit lowest = 0;
        size_t next = r;
        for (; next < v->region_count && v->bands[next].frame == band.frame &&
               v->bands[next].top == band.top;
             ++next)
        {
            litryn_layout_unit end = feet[next];
            AREA_HOLDS(v->regions[next].extent == extent);
            if (a < v->area_count && area_at(v, a).region == next)
                end += flow->note_gap + area_at(v, a++).fill.height;
            lowest = end > lowest ? end : lowest;
        }
        if (next < v->region_count && v->bands[next].frame == band.frame)
            AREA_HOLDS(lowest == extent);
        r = next;
    }
    return true;
}

/* Text of one line height, without spacing, fills its columns: where a line without a mark, of no
 * table, starts another column of the same band, the one before it, and any between them, has no
 * room for it. */
static bool text_fills(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                       const litryn_layout_unit *feet)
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
            (flow->note_count && *flow->note_marks >= line.selected.logical_start &&
             *flow->note_marks < line.selected.consumed_boundary) ||
            (v->bands && (v->bands[r].columns > 1 || v->bands[end].columns > 1)))
            continue;
        for (size_t a = 0; r < end; ++r)
        {
            const litryn_layout_unit extent = area_room(flow, v, r);
            litryn_layout_unit used = feet[r];
            while (a < v->area_count && area_at(v, a).region < r)
                ++a;
            if (a < v->area_count && area_at(v, a).region == r)
                used += flow->note_gap + area_at(v, a).fill.height;
            AREA_HOLDS(used + line.flow.above + line.flow.below > extent);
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

/* Where text line `line` starts, set without a wrap or a note. */
static bool line_starts(setup *s, litryn_hyphenation_result *h, backend *b, spacing *p,
                        const litryn_paragraph_flow *given, size_t line, size_t *start)
{
    const litryn_paragraph_region region = {60, 10000};
    litryn_paragraph_flow flow = *given;
    flow.regions = &region;
    flow.region_count = 1;
    flow.vertical = row_height;
    flow.balance = NULL;
    flow.wraps = NULL;
    flow.wrap_count = 0;
    litryn_paragraph_optimizer_request q = request(s, h, b, p, 60);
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

/* The text, its last paragraph a note's body whose mark stands on text line `marked` (SIZE_MAX: it
 * has no note), set in regions of every extent from `least` to 200: by the reference, the
 * interactive build and the complete traversal alike, and with a store's plans. */
static bool notes_below(const char *text, size_t marked, const litryn_paragraph_flow *given,
                        litryn_layout_unit least,
                        void (*feet_of)(const litryn_paragraph_flow *,
                                        const litryn_paragraph_optimizer_view *,
                                        litryn_layout_unit *))
{
    enum
    {
        REGIONS = 8,
        MADE = 32, /* Of bands. */
        PARAGRAPHS = 9
    };

    static const unsigned char identity[] = "notes-below";
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    const size_t paragraphs = s.bv.paragraph_count;
    CHECK(paragraphs <= PARAGRAPHS);
    const bool noted = marked != SIZE_MAX;
    unsigned bodies[PARAGRAPHS] = {0};
    bodies[paragraphs - 1] = noted;
    size_t mark = 0;
    CHECK(!noted || line_starts(&s, h, &b, &p, given, marked, &mark));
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
        flow.note_bodies = noted ? bodies : NULL;
        flow.note_body_count = noted ? paragraphs : 0;
        flow.note_marks = noted ? &mark : NULL;
        flow.note_count = noted;
        flow.note_gap = noted ? 5 : 0;
        litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 60);
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &report, &v) && area_regions(&flow, &v) <= MADE);
        litryn_layout_unit feet[MADE];
        feet_of(&flow, &v, feet);
        if (!areas_below(&flow, &v, feet) || !bands_end(&flow, &v, feet) ||
            (!flow.wrap_count && !text_fills(&flow, &v, feet)))
        {
            fprintf(stderr, "notes below: \"%s\", its mark on line %zu, in regions of %lld\n", text,
                    marked, (long long)extent);
            for (size_t i = 0; i < v.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(v.result, i);
                fprintf(stderr, "  line %zu of paragraph %zu: region %zu, %lld to %lld, area %zu\n",
                        i, line.selected.paragraph, line.flow.region,
                        (long long)line.flow.block_start,
                        (long long)(line.flow.block_start + line.flow.above + line.flow.below),
                        line.flow.area);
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
              same_placement(&w, &v) && w.area_count == v.area_count);
        for (size_t a = 0; a < v.area_count; ++a)
            CHECK(area_at(&w, a).region == area_at(&v, a).region &&
                  area_at(&w, a).fill.lines == area_at(&v, a).fill.lines);
        litryn_paragraph_optimizer_destroy(warm.result);
        litryn_paragraph_optimizer_destroy(report.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_hyphenation_destroy(h);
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
                CHECK(notes_below(text, marked, &flow, 85, table_feet));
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
        CHECK(notes_below(text, marked, &flow, 60, line_feet));
    }
    return true;
}

/* Two columns a frame, and a paragraph across them, S, that closes the band above it: balanced
 * where it holds no table, else as high as its table's rows, the footer rows repeated below the
 * part that goes on in the second column. The note is long enough to be carried into the band's
 * second column, into the band below S and into the next frame. */
static bool notes_below_bands(void)
{
    static const unsigned char starts[8] = {3, 0, 3, 0, 3, 0, 3, 0};
    static const unsigned char balance[8] = {3, 1, 3, 1, 3, 1, 3, 1};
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
            CHECK(notes_below(plain, marked, &flow, 45, line_feet));
        }

    /* A table of one to four rows and a footer row, the last of them kept with it: in the first
     * column with the note's first lines alone, or going on in the second; and without a note. */
    enum
    {
        ROWS = 4,
        PARAGRAPHS = ROWS + 5
    };

    for (size_t rows = 1; rows <= ROWS; ++rows)
    {
        char text[128] = "a\n\n";
        unsigned char cells[PARAGRAPHS] = {0}, roles[PARAGRAPHS] = {0};
        litryn_paragraph_keep keeps[PARAGRAPHS] = {[0] = {0}};
        litryn_paragraph_block_space spaces[PARAGRAPHS] = {[0] = {0}};
        litryn_layout_unit heights[PARAGRAPHS] = {0}, measures[PARAGRAPHS] = {0};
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
                                            .cell_count = rows + 5};
        for (size_t marked = 0; marked < rows + 5; ++marked)
            CHECK(notes_below(text, marked, &flow, 95, table_feet));
        CHECK(notes_below(text, SIZE_MAX, &flow, 95, table_feet));
    }
    return true;
}

static bool notes_below_text(void)
{
    CHECK(notes_below_rows() && notes_below_stretches() && notes_below_bands());
    puts("PASS notes below their text: a table row's insets and least height, a taller line beside "
         "a wrap, footer rows repeated and bands closed by a paragraph across them counted, in "
         "regions of every extent; reuse equals cold");
    return true;
}
