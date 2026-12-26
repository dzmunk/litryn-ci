/* A table's rows as composition places them (LANGUAGE "\table"): the lines of a cell stand at its
 * row's top, half way down to the foot of the last row it spans, or at it, and what each row ends
 * at is told, with the footer rows that stand again below a part of the table. Every number here is
 * worked out by hand: a line is 20 high, a cell's inset 2 above its first line and 4 below its
 * last. */

enum
{
    TABLE_PARAGRAPHS = 8,
    TABLE_LINES = 12,
    TABLE_ROWS = 5,

    CELL_TOP = LITRYN_FLOW_CELL_TOP,
    CELL_CENTER = 2 << LITRYN_FLOW_CELL_ALIGN_SHIFT,
    CELL_BOTTOM = 3 << LITRYN_FLOW_CELL_ALIGN_SHIFT,
    CELL_ONE = LITRYN_FLOW_CELL_OPENS | LITRYN_FLOW_CELL_CLOSES,
    CELL_FIRST = CELL_ONE | LITRYN_FLOW_ROW_OPENS,
    CELL_LAST = CELL_ONE | LITRYN_FLOW_ROW_CLOSES,
    CELL_ROW = CELL_FIRST | CELL_LAST,
    TABLE_FIRST = LITRYN_FLOW_TABLE_OPENS,
    TABLE_LAST = LITRYN_FLOW_TABLE_CLOSES
};

typedef struct table_line
{
    size_t region;
    litryn_layout_unit top;
} table_line;

typedef struct table_case
{
    const char *name, *text; /* Its first paragraph is no cell. */
    unsigned char cells[TABLE_PARAGRAPHS], roles[TABLE_PARAGRAPHS];
    unsigned char caps[TABLE_PARAGRAPHS]; /* How many lines deep a drop cap is. */
    unsigned spans[TABLE_PARAGRAPHS];
    bool kept[TABLE_PARAGRAPHS]; /* With the row after its own. */
    litryn_layout_unit heights[TABLE_PARAGRAPHS], measures[TABLE_PARAGRAPHS];
    litryn_layout_unit extent;
    table_line lines[TABLE_LINES];

    struct
    {
        size_t region;
        litryn_layout_unit used, repeated;
    } feet[TABLE_ROWS];

    size_t foot_count;
} table_case;

/* Where every row of a view ended, its flow's paragraphs' in order; how many there are. */
static size_t rows_read(const litryn_paragraph_optimizer_view *v, const litryn_paragraph_flow *flow,
                        litryn_paragraph_row_foot *feet, size_t most)
{
    litryn_paragraph_line_reader reader = {.result = v->result};
    size_t count = 0;
    for (size_t pi = 0; pi < flow->cell_count; ++pi)
        if ((litryn_paragraph_flow_cell(flow, pi) & LITRYN_FLOW_ROW_CLOSES) && count++ < most)
            feet[count - 1] = litryn_paragraph_row_read(&reader, flow, pi);
    return count;
}

static bool table_stands(const table_case *c)
{
    static const unsigned char identity[] = "table";
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, c->text, 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    const size_t count = s.bv.paragraph_count;
    CHECK(count <= TABLE_PARAGRAPHS);
    litryn_paragraph_keep keeps[TABLE_PARAGRAPHS] = {[0] = {0}};
    litryn_paragraph_block_space spaces[TABLE_PARAGRAPHS] = {[0] = {0}};
    litryn_layout_unit widths[TABLE_PARAGRAPHS] = {0}, pitches[TABLE_PARAGRAPHS] = {0};
    size_t ends[TABLE_PARAGRAPHS] = {0};
    bool capped = false;
    for (size_t i = 0; i < count; ++i)
    {
        capped |= c->caps[i] != 0;
        widths[i] = c->caps[i] ? 5 : 0;
        pitches[i] = c->caps[i] ? 20 : 0;
        ends[i] = c->caps[i] != 0;
        if (c->cells[i])
            spaces[i] = (litryn_paragraph_block_space){.before = 2, .after = 4};
        keeps[i].with_next =
            c->kept[i] || (c->cells[i] && !(c->cells[i] & LITRYN_FLOW_ROW_CLOSES)) ? 1 : 0;
    }
    const litryn_paragraph_region regions[] = {{60, c->extent}, {60, c->extent}};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = 2,
                                        .vertical = region_height,
                                        .spacing = spaces,
                                        .spacing_count = count,
                                        .keeps = keeps,
                                        .keep_count = count,
                                        .cells = c->cells,
                                        .row_heights = c->heights,
                                        .row_roles = c->roles,
                                        .row_spans = c->spans,
                                        .cell_measures = c->measures,
                                        .cell_count = count,
                                        .cap_lines = c->caps,
                                        .cap_widths = widths,
                                        .cap_pitches = pitches,
                                        .cap_ends = ends,
                                        .cap_count = capped ? count : 0};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 60);
    q.flow = &flow;
    litryn_paragraph_optimizer_report report;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &report, &v));
    litryn_paragraph_row_foot feet[TABLE_ROWS];
    const size_t rows = rows_read(&v, &flow, feet, TABLE_ROWS);
    bool good = rows == c->foot_count;
    for (size_t i = 0; i < v.line_count; ++i)
    {
        const litryn_paragraph_flow_line at = litryn_paragraph_optimizer_line_at(v.result, i).flow;
        good = good && i < TABLE_LINES && at.region == c->lines[i].region &&
               at.block_start == c->lines[i].top;
    }
    for (size_t k = 0; good && k < rows; ++k)
        good = feet[k].region == c->feet[k].region && feet[k].used == c->feet[k].used &&
               feet[k].repeated == c->feet[k].repeated;
    if (!good)
    {
        fprintf(stderr, "a table's rows, %s:\n", c->name);
        for (size_t i = 0; i < v.line_count; ++i)
        {
            const litryn_paragraph_flow_line at =
                litryn_paragraph_optimizer_line_at(v.result, i).flow;
            fprintf(stderr, "  line %zu: region %zu, at %lld\n", i, at.region,
                    (long long)at.block_start);
        }
        for (size_t k = 0; k < rows && k < TABLE_ROWS; ++k)
            fprintf(stderr, "  row %zu: region %zu, ends at %lld, %lld repeated\n", k,
                    feet[k].region, (long long)feet[k].used, (long long)feet[k].repeated);
    }
    CHECK(good && differential(&q, true, false, NULL) && failed_allocations(&q));
    /* With the plans of the build before it, and those of that one. */
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
    q.reuse = reuse;
    q.reuse_identity = identity;
    q.reuse_identity_length = sizeof(identity);
    for (unsigned again = 0; again < 3; ++again)
    {
        q.reuse_verify = again == 1;
        litryn_paragraph_optimizer_report warm;
        litryn_paragraph_optimizer_view w;
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                           &warm) == LITRYN_OK &&
              warm.result && litryn_paragraph_optimizer_get(warm.result, &w) == LITRYN_OK &&
              same_placement(&w, &v));
        litryn_paragraph_optimizer_destroy(warm.result);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_paragraph_optimizer_destroy(report.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

static bool table_cells_stand(void)
{
    static const table_case cases[] = {
        {.name = "one row, a cell of three lines beside others at its top, center and bottom",
         .text = "p\n\na\\newline()a\\newline()a\n\nb\n\nc\n\nd\n\ne",
         .cells = {0, CELL_FIRST | CELL_TOP | TABLE_FIRST, CELL_ONE | CELL_TOP,
                   CELL_ONE | CELL_CENTER, LITRYN_FLOW_CELL_OPENS | CELL_BOTTOM,
                   LITRYN_FLOW_CELL_CLOSES | LITRYN_FLOW_ROW_CLOSES | CELL_BOTTOM | TABLE_LAST},
         .extent = 1000,
         /* The row from 20 to 86; the cell of two paragraphs ends at 72 of itself. */
         .lines = {{0, 0}, {0, 22}, {0, 42}, {0, 62}, {0, 22}, {0, 42}, {0, 36}, {0, 62}},
         .feet = {{0, 86, 0}},
         .foot_count = 1},
        {.name = "a least height, half of an odd room rounded down",
         .text = "p\n\na\n\nb\n\nc",
         .cells = {0, CELL_FIRST | CELL_CENTER | TABLE_FIRST, CELL_LAST | CELL_BOTTOM | TABLE_LAST},
         .heights = {0, 0, 101},
         .extent = 1000,
         /* The row from 20 to 121, its cells to 46 of themselves. */
         .lines = {{0, 0}, {0, 59}, {0, 97}, {0, 121}},
         .feet = {{0, 121, 0}},
         .foot_count = 1},
        {.name = "cells over two rows, centered and at the bottom, in rows higher than they are",
         .text = "p\n\ns\n\nz\n\nt\\newline()t\\newline()t\n\nu",
         .cells = {0, CELL_FIRST | CELL_BOTTOM | TABLE_FIRST, CELL_ONE | CELL_CENTER,
                   CELL_LAST | CELL_TOP, CELL_ROW | CELL_BOTTOM | TABLE_LAST},
         .spans = {0, 2, 2},
         .kept = {[3] = true},
         .extent = 1000,
         /* Rows from 20 to 86 and on to 112. */
         .lines = {{0, 0}, {0, 88}, {0, 55}, {0, 22}, {0, 42}, {0, 62}, {0, 88}},
         .feet = {{0, 86, 0}, {0, 112, 0}},
         .foot_count = 2},
        {.name = "a cell over two rows, higher than they are",
         .text = "p\n\ns\\newline()s\\newline()s\\newline()s\n\nt\n\nu",
         .cells = {0, CELL_FIRST | CELL_BOTTOM | TABLE_FIRST, CELL_LAST | CELL_BOTTOM,
                   CELL_ROW | CELL_BOTTOM | TABLE_LAST},
         .spans = {0, 2},
         .kept = {[2] = true},
         .extent = 1000,
         /* It ends at 106, the first row at 46. */
         .lines = {{0, 0}, {0, 22}, {0, 42}, {0, 62}, {0, 82}, {0, 22}, {0, 82}},
         .feet = {{0, 46, 0}, {0, 106, 0}},
         .foot_count = 2},
        {.name = "a turned cell at the bottom",
         .text = "p\n\nx\\newline()x\n\na\\newline()a\\newline()a",
         .cells = {0, CELL_FIRST | CELL_BOTTOM | TABLE_FIRST, CELL_LAST | CELL_TOP | TABLE_LAST},
         .measures = {0, 50},
         .extent = 1000,
         /* It ends its measure and its insets below 20, at 76, the row at 86. */
         .lines = {{0, 0}, {0, 32}, {0, 52}, {0, 22}, {0, 42}, {0, 62}},
         .feet = {{0, 86, 0}},
         .foot_count = 1},
        {.name = "a drop cap deeper than its text, its cell filling its region",
         .text = "p\n\nb\n\nc",
         .cells = {0, CELL_ROW | CELL_TOP | TABLE_FIRST | TABLE_LAST},
         .caps = {0, 3},
         .extent = 86,
         .lines = {{0, 0}, {0, 22}, {1, 0}},
         .feet = {{0, 86, 0}},
         .foot_count = 1},
        {.name = "the same with no room for its last inset",
         .text = "p\n\nb\n\nc",
         .cells = {0, CELL_ROW | CELL_TOP | TABLE_FIRST | TABLE_LAST},
         .caps = {0, 3},
         .extent = 85,
         /* The inset above it goes at a region's top. */
         .lines = {{0, 0}, {1, 0}, {1, 64}},
         .feet = {{1, 64, 0}},
         .foot_count = 1},
        {.name = "a tall cell with no room for its line, beside one that has",
         .text = "p\\newline()p\n\nQ\n\nb\n\nc",
         .cells = {0, CELL_FIRST | CELL_TOP | TABLE_FIRST, CELL_LAST | CELL_TOP | TABLE_LAST},
         .extent = 80,
         /* A tall line is 45 high: both open the next region, not one after it. */
         .lines = {{0, 0}, {0, 20}, {1, 0}, {1, 0}, {1, 49}},
         .feet = {{1, 49, 0}},
         .foot_count = 1},
        {.name = "one with no room in the last region, beside a turned one that has",
         .text = "p\\newline()p\n\na\n\nx\n\nb\n\nc",
         .cells = {0, CELL_FIRST | CELL_TOP | TABLE_FIRST, CELL_LAST | CELL_TOP,
                   CELL_ROW | CELL_TOP | TABLE_LAST},
         .measures = {0, 0, 3},
         .kept = {[2] = true},
         .extent = 30,
         .lines = {{0, 0}, {1, 0}, {2, 2}, {2, 2}, {2, 28}, {2, 52}},
         .feet = {{2, 26, 0}, {2, 52, 0}},
         .foot_count = 2},
        {.name = "header and footer rows, going on in another region",
         .text = "p\n\nh\n\nr\n\nr\n\nr\n\nf",
         .cells = {0, CELL_ROW | CELL_TOP | TABLE_FIRST, CELL_ROW | CELL_BOTTOM,
                   CELL_ROW | CELL_TOP, CELL_ROW | CELL_TOP, CELL_ROW | CELL_TOP | TABLE_LAST},
         .roles = {0, LITRYN_FLOW_ROW_HEADER, 0, 0, 0, LITRYN_FLOW_ROW_FOOTER},
         .kept = {[1] = true, [4] = true},
         .heights = {0, 0, 30},
         .extent = 120,
         /* The second region opens with the header row again, 26 high. */
         .lines = {{0, 0}, {0, 22}, {0, 52}, {1, 28}, {1, 54}, {1, 80}},
         .feet = {{0, 46, 0}, {0, 76, 26}, {1, 52, 0}, {1, 78, 0}, {1, 104, 0}},
         .foot_count = 5},
        {.name = "one that opens in the last region, where no footer row stands again",
         .text = "p\\newline()p\\newline()p\\newline()p\\newline()p\n\n"
                 "r\\newline()r\n\nr\n\nr\n\nr\n\nf",
         .cells = {0, CELL_ROW | CELL_TOP | TABLE_FIRST, CELL_ROW | CELL_TOP, CELL_ROW | CELL_TOP,
                   CELL_ROW | CELL_TOP, CELL_ROW | CELL_TOP | TABLE_LAST},
         .roles = {0, 0, 0, 0, 0, LITRYN_FLOW_ROW_FOOTER},
         .kept = {[4] = true},
         .extent = 120,
         /* The third row ends below 94, where one would leave the footer row no room. */
         .lines = {{0, 0},
                   {0, 20},
                   {0, 40},
                   {0, 60},
                   {0, 80},
                   {1, 0},
                   {1, 20},
                   {1, 46},
                   {1, 72},
                   {2, 2},
                   {2, 28}},
         .feet = {{1, 44, 0}, {1, 70, 0}, {1, 96, 0}, {2, 26, 0}, {2, 52, 0}},
         .foot_count = 5},
        {.name = "two tables with footer rows, kept together",
         .text = "p\n\nr\n\nf\n\nr\n\nf\n\nc",
         .cells = {0, CELL_ROW | CELL_TOP | TABLE_FIRST, CELL_ROW | CELL_TOP | TABLE_LAST,
                   CELL_ROW | CELL_TOP | TABLE_FIRST, CELL_ROW | CELL_TOP | TABLE_LAST},
         .roles = {0, 0, LITRYN_FLOW_ROW_FOOTER, 0, LITRYN_FLOW_ROW_FOOTER},
         .kept = {[1] = true, [2] = true, [3] = true},
         .extent = 120,
         /* Each learns what its footer rows take, and the group is placed again with both. */
         .lines = {{0, 0}, {1, 0}, {1, 26}, {1, 52}, {1, 78}, {2, 0}},
         .feet = {{1, 24, 0}, {1, 50, 0}, {1, 76, 0}, {1, 102, 0}},
         .foot_count = 4}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        CHECK(table_stands(&cases[i]));
    puts(
        "PASS a table's cells at their rows' top, center and bottom, over rows and turned too, and "
        "where each row ends, footer rows repeated told; reuse equals cold");
    return true;
}
