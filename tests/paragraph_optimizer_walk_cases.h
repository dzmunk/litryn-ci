/* What an edit's walk over the last generation may hold, move and must place again
 * (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse"), in short texts made by hand, each before a
 * change and after it: the walk sets what a build from nothing does, rows and what stands again
 * below them too, and places no more paragraphs than told. A line is 20 high, a region 140 wide
 * and 130 high, and a row's cell has an inset of 2 above its first line and one of 4 below its
 * last. */

enum
{
    CHANGE_REGIONS = 4,
    CHANGE_GRID = 30 /* A line grid's step. */
};

typedef struct text_change
{
    const char *name, *rows[2]; /* As change_text reads them. */
    size_t regions[2];
    bool columns; /* The regions are one frame's; else each is a page's. */
    litryn_paragraph_region sizes[2][CHANGE_REGIONS]; /* Zero for 140 and 130. */
    litryn_layout_unit grid;                          /* Where a line grid starts; zero for none. */
    litryn_edit_range changed[2];
    size_t count, placed;
    bool refused; /* Not walked: every paragraph is placed, by the plans that are found. */
} text_change;

/* What a text's paragraphs have beside what free_flow gives them. */
typedef struct change_marks
{
    unsigned char breaks[FREE_ALL];
    size_t starts[FREE_ALL];
    bool grid[FREE_ALL];
} change_marks;

static bool change_row(char role)
{
    return role == 'h' || role == 'b' || role == 's' || role == 'f';
}

/* A paragraph's first letter: its kind (free_kind). */
static char change_kind(char role)
{
    static const char kinds[] = "getkl-mi"; /* 'G' is a row's. */
    const char *at = strchr(kinds, role == 'j' ? 'k' : role);
    return change_row(role) ? 'G' : (char)('A' + (at ? at - kinds + 1 : 0));
}

/* The text whose paragraphs `rows` tells, two letters for each. The first is '.' for a plain one,
 * 'g' for one with a space of 10 above it, 'e' for one with a space of 20 below it, 'k' for one
 * kept with the next, 'i' for one kept with the next three lines, 't' for one kept together, 'l'
 * for one on the line grid, 'n' for one that begins a region, 'r' for one that starts no earlier
 * than in the second, 'y' and 'z' for one with a footnote of a line, of two words or none (in a
 * text whose paragraphs have one), 'x' for one with a footnote higher than a region and one of a
 * line, 'j' and 'm' for one kept with the next, with such a high one and with two of a line, or,
 * for a row of one cell of a table, 'h' of its header, 'b' of its body, 's' of the body of one with
 * a space of 10 above it and 'f' of its footer. The second is how many lines it has, or 'w' for
 * words that take three lines 130 wide and four 100 wide, or 'v' for those that take two 140 wide
 * and three 100 wide behind two marks. How many paragraphs it has. */
static size_t change_text(free_flow *f, change_marks *m, const char *rows, char text[FREE_TEXT])
{
    const size_t count = strlen(rows) / 2;
    size_t n = 0;
    *m = (change_marks){{0}, {0}, {0}};
    f->tabled = false;
    f->noted = strpbrk(rows, "yxjm") != NULL;
    for (size_t i = 0; i < count; ++i)
    {
        const char role = rows[2 * i], next = i + 1 < count ? rows[2 * i + 2] : '.';
        const char lines = rows[2 * i + 1];
        n += (size_t)snprintf(text + n, FREE_TEXT - n, "%s%c%s%s", i ? "\n\n" : "",
                              change_kind(role),
                              role == 'y'   ? " Y1"
                              : role == 'z' ? " Y0"
                              : role == 'x' ? " Y9 Y1"
                              : role == 'j' ? " Y9"
                              : role == 'm' ? " Y1 Y1"
                                            : "",
                              lines == 'w'   ? " aaaaaa bbbbbb cccccc dddddd"
                              : lines == 'v' ? " aaaaaa bbbbbb"
                                             : "");
        for (int line = '1'; lines <= '9' && line < lines; ++line)
            n += (size_t)snprintf(text + n, FREE_TEXT - n, "\\newline()x");
        m->breaks[i] = role == 'n';
        m->starts[i] = role == 'r';
        m->grid[i] = role == 'l';
        f->table[i] = (free_cell){0};
        if (!change_row(role))
            continue;
        const bool opens = !i || !change_row(rows[2 * i - 2]);
        f->tabled = true;
        f->table[i] =
            (free_cell){.cell = (unsigned char)(CELL_ROW | CELL_TOP | (opens ? TABLE_FIRST : 0) |
                                                (change_row(next) ? 0 : TABLE_LAST)),
                        .role = role == 'h'   ? LITRYN_FLOW_ROW_HEADER
                                : role == 'f' ? LITRYN_FLOW_ROW_FOOTER
                                              : LITRYN_FLOW_ROW_BODY,
                        .beside = {role == 's' ? 10 * FREE_UNIT : 0},
                        .kept = role == 'h' || next == 'f'};
    }
    return count;
}

/* `verify` has the walk compared with a build of its own also. */
static bool text_changes(const text_change *c, bool verify)
{
    free_flow f = {.keeps = true, .certified = true, .note_measure = 100};
    f.kinds[change_kind('b') - 'A'].space =
        (litryn_paragraph_block_space){2 * FREE_UNIT, 4 * FREE_UNIT};
    f.kinds[change_kind('g') - 'A'].space.before = 10 * FREE_UNIT;
    f.kinds[change_kind('e') - 'A'].space.after = 20 * FREE_UNIT;
    f.kinds[change_kind('k') - 'A'].keep.with_next = 1;
    f.kinds[change_kind('t') - 'A'].keep.together = true;
    f.kinds[change_kind('m') - 'A'].keep.with_next = 1;
    f.kinds[change_kind('i') - 'A'].keep.with_next = 3;
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    for (size_t e = 0; e < 2; ++e)
    {
        f.region_count = c->regions[e];
        for (size_t i = 0; i < f.region_count; ++i)
        {
            const litryn_paragraph_region size = c->sizes[e][i];
            f.regions[i] = (litryn_paragraph_region){size.measure ? size.measure : 140,
                                                     (size.extent ? size.extent : 130) * FREE_UNIT};
        }
        char text[FREE_TEXT], whole[FREE_WHOLE];
        change_marks marks;
        const size_t paragraphs = change_text(&f, &marks, c->rows[e], text);
        const size_t count = free_whole(&f, text, paragraphs, whole);
        const size_t edits = e ? c->count : 0;
        free_step t;
        CHECK(free_step_open(&t, whole, e, c->changed, edits, shaping));
        free_marks(&f, whole, &t.s.bv, paragraphs);
        free_paragraphs(&f, whole, NULL, count);
        litryn_paragraph_flow flow = free_request(&f, count);
        flow.break_before = marks.breaks;
        flow.break_count = count;
        flow.start_regions = marks.starts;
        flow.start_region_count = count;
        if (c->grid)
        {
            flow.grid_increment = CHANGE_GRID * FREE_UNIT;
            flow.grid_start = c->grid * FREE_UNIT;
            flow.grid_tolerance = 1;
            flow.grid_align = marks.grid;
            flow.grid_count = count;
        }
        static const unsigned char starts[CHANGE_REGIONS] = {1};
        flow.region_starts = c->columns ? starts : NULL;
        t.q.flow = &flow;
        t.splice = c->refused ? LITRYN_PARAGRAPH_SPLICE_FLOW : LITRYN_PARAGRAPH_SPLICE_TAKEN;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        t.q.reuse_verify = verify;
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, c->changed, edits, &walked, &v));
        const size_t placed = walked.work.paragraphs - walked.reuse_kept;
        const bool more = e && !verify && !c->refused && placed > c->placed;
        if (more)
            fprintf(stderr, "%s: %zu placed\n", c->name, placed);
        CHECK(!more);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected) && free_rows(&flow, &v, &expected));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    return true;
}

static bool texts_change(void)
{
    static const text_change cases[] = {
        /* The space is dropped at a region's top alone. */
        {.name = "the paragraph before one with a space above it goes",
         .rows = {".1g1.1", "g1.1"},
         .regions = {2, 2},
         .changed = {{0, 1, 0}},
         .count = 1,
         .placed = 1},
        /* The second stood at 23, its baseline at 35, then at 53. */
        {.name = "a text moves by less than its line grid's step",
         .rows = {".1l1.1", ".2l1.1"},
         .regions = {2, 2},
         .grid = 5,
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 2},
        {.name = "a text moves by its line grid's step",
         .rows = {".1.1.1l1.1", ".1g2.1l1.1"},
         .regions = {1, 1},
         .sizes = {{{0, 400}}, {{0, 400}}},
         .grid = 5,
         .changed = {{1, 2, 1}},
         .count = 1,
         .placed = 1},
        /* The fourth's baseline is at 110 in either. */
        {.name = "a text moves by its line grid's step above the grid",
         .rows = {".1.1.1l1.1", ".1g2.1l1.1"},
         .regions = {1, 1},
         .sizes = {{{0, 400}}, {{0, 400}}},
         .grid = 110,
         .changed = {{1, 2, 1}},
         .count = 1,
         .placed = 2},
        /* The gap above a region's notes stands there once, and its text and they end at its end.
         */
        {.name = "a footnote goes to the next one's region",
         .rows = {".3y1.2y1.1", ".5y1.2y1.1"},
         .regions = {3, 3},
         .sizes = {{{0, 125}, {0, 145}}, {{0, 125}, {0, 145}}},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 5},
        {.name = "the words of a footnote",
         .rows = {".1y1y1.1", ".1z1y1.1"},
         .regions = {2, 2},
         .changed = {{1, 2, 1}, {4, 5, 1}},
         .count = 2,
         .placed = 2},
        /* What stood above 130 does not above 60. */
        {.name = "a text moves into a lower region",
         .rows = {".1.1.3.1", ".6.1.3.1"},
         .regions = {3, 3},
         .sizes = {{{0, 0}, {0, 60}}, {{0, 0}, {0, 60}}},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 3},
        {.name = "a text moves into a narrower region",
         .rows = {".1.1.w.1", ".6.1.w.1"},
         .regions = {2, 2},
         .sizes = {{{0, 0}, {100, 0}}, {{0, 0}, {100, 0}}},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 4},
        /* The space below it, which its region's end cut to 10. */
        {.name = "a text goes away from its region's end",
         .rows = {".5e1.1", ".3e1.1"},
         .regions = {2, 2},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 3},
        /* A heading ends at 120, and the line it is kept with at 140. */
        {.name = "a heading goes to the next region",
         .rows = {".4k1.1.1", ".5k1.1.1"},
         .regions = {2, 2},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 4},
        {.name = "a heading goes with the lines it is kept with",
         .rows = {".4k1t1.1", ".4k1t2.1"},
         .regions = {2, 2},
         .changed = {{2, 3, 1}},
         .count = 1,
         .placed = 4},
        /* Of the second's six lines four stood there, then three do. */
        {.name = "a region is lower",
         .rows = {".4.6.1.1", ".4.6.1.1"},
         .regions = {3, 3},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 60}}},
         .placed = 1},
        /* What stands at a region's top with the lines of its notes that fit, since no region holds
         * it with all they ask: a line with two marks, and one kept with the next, a mark on each.
         */
        {.name = "the next region comes to hold a line with its notes",
         .rows = {"x1.1.1.1", "x1.1.1.1"},
         .regions = {4, 4},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 300}}},
         .placed = 4},
        {.name = "a column past the next comes to hold a line with its notes",
         .rows = {"x1.1.1.1", "x1.1.1.1"},
         .regions = {4, 4},
         .columns = true,
         .sizes = {{{0, 0}}, {{0, 0}, {0, 0}, {0, 300}}},
         .placed = 4},
        {.name = "the next region comes to hold two lines with their notes",
         .rows = {"j1y1.1.1", "j1y1.1.1"},
         .regions = {4, 4},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 300}}},
         .placed = 6},
        {.name = "a line below two that stand so",
         .rows = {"j1y1.1.1.1", "j1y1.1.2.1"},
         .regions = {4, 4},
         .changed = {{3, 4, 1}},
         .count = 1,
         .placed = 1},
        {.name = "two that stand so go to the next region",
         .rows = {"j1y1.1", ".1j1y1.1"},
         .regions = {4, 4},
         .changed = {{0, 0, 1}},
         .count = 1,
         .placed = 8},
        {.name = "two that stand so come back to the first region",
         .rows = {".1j1y1.1", "j1y1.1"},
         .regions = {4, 4},
         .changed = {{0, 1, 0}},
         .count = 1,
         .placed = 5},
        /* Two lines with eleven of notes, which no region holds, then with one, which the second
         * does: in regions of two widths their places are kept with their breaks. */
        {.name = "what stood so asks for no more than the next region holds",
         .rows = {"j1y1.1.1", "j1.1.1.1"},
         .regions = {4, 4},
         .sizes = {{{0, 60}, {100, 200}}, {{0, 60}, {100, 200}}},
         .changed = {{1, 2, 1}, {5, 6, 0}},
         .count = 2,
         .refused = true},
        {.name = "what the next region held comes to ask for more",
         .rows = {"j1.1.1.1", "j1y1.1.1"},
         .regions = {4, 4},
         .sizes = {{{0, 60}, {100, 200}}, {{0, 60}, {100, 200}}},
         .changed = {{1, 2, 1}, {5, 5, 1}},
         .count = 2,
         .refused = true},
        /* The first region has room for a line, the second's three and the third's, without their
         * notes, and with them for two lines: the second's words then take one more, wider. That
         * makes four lines, 145 with three notes, more than the next region holds, or 125. */
        {.name = "a line below what stood so loses its note",
         .rows = {"i1mvy1", "i1mv.1"},
         .regions = {3, 3},
         .sizes = {{{100, 102}, {140, 130}}, {{100, 102}, {140, 130}}},
         .changed = {{2, 3, 1}, {5, 6, 0}},
         .count = 2,
         .refused = true},
        {.name = "a paragraph may start in the first region",
         .rows = {".1r1.1", ".1.1.1"},
         .regions = {2, 2},
         .refused = true}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        CHECK(text_changes(&cases[i], false) && text_changes(&cases[i], true));
    printf("PASS a text changes\n");
    return true;
}

static bool tables_edited(void)
{
    static const text_change cases[] = {
        /* The third row ends at 98, then at 118: where the table goes on, the footer row stands
         * again from 104 on. */
        {.name = "a row moves down where the footer row stands again",
         .rows = {".1b1b1b1b1b1f1", ".2b1b1b1b1b1f1"},
         .regions = {3, 3},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 3},
        /* Then it does from 84 on. */
        {.name = "the footer row takes a line",
         .rows = {".1b1b1b1b1b1f1", ".1b1b1b1b1b1f2"},
         .regions = {3, 3},
         .changed = {{6, 7, 1}},
         .count = 1,
         .placed = 4},
        /* The rows after the two stand in their region, and lower where the header stands again. */
        {.name = "the header row takes a line that the row below it gives",
         .rows = {".1h1b2b1b1b1b1", ".1h2b1b1b1b1b1"},
         .regions = {3, 3},
         .changed = {{1, 3, 2}},
         .count = 1,
         .placed = 3},
        {.name = "a row where the header row stands again above it",
         .rows = {".1h1b1b1b1b1b1", ".1h1b1b1b1b1b1"},
         .regions = {3, 3},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 1},
        /* The fourth row stood to 124; now the footer row stands again there. */
        {.name = "a region comes after the last, in which a table opened",
         .rows = {".1b1b1b1b1b1f1", ".1b1b1b1b1b1f1"},
         .regions = {1, 2},
         .placed = 3},
        /* Three rows end at 98 in either; in the last nothing stands again below them. */
        {.name = "a table moves into the last region",
         .rows = {".6.1b1b1b1b2b1f1", ".6.6.1b1b1b1b2b1f1"},
         .regions = {3, 3},
         .changed = {{0, 0, 1}},
         .count = 1,
         .placed = 7},
        {.name = "the row that opens a table",
         .rows = {".1b1b1b1b1b1b1b1b1f1", ".1b1b1b1b1b1b1b1b1f1"},
         .regions = {4, 4},
         .changed = {{1, 2, 1}},
         .count = 1},
        {.name = "a table loses the space above it",
         .rows = {".1s1b1.1", ".1b1b1.1"},
         .regions = {2, 2},
         .changed = {{1, 2, 1}},
         .count = 1},
        /* A cell's lines have the narrowest region's measure in every region. */
        {.name = "a later region is narrower",
         .rows = {".1b1bwb1", ".1b1bwb1"},
         .regions = {3, 3},
         .sizes = {{{0, 0}, {0, 0}, {130, 0}}, {{0, 0}, {0, 0}, {100, 0}}},
         .refused = true},
        {.name = "an earlier region is wider",
         .rows = {".6b1bwb1", ".6b1bwb1"},
         .regions = {3, 3},
         .sizes = {{{100, 0}}, {{130, 0}}},
         .refused = true}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        CHECK(text_changes(&cases[i], false) && text_changes(&cases[i], true));
    printf("PASS a text with a table changes\n");
    return true;
}
