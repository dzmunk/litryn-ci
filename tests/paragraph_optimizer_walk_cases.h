/* What an edit's walk over the last generation may hold, move and must place again
 * (PARAGRAPH_OPTIMIZATION "Owned selected-plan reuse"), in short texts made by hand, each before a
 * change and after it: the walk sets what a build from nothing does, rows and what stands again
 * below them too, and places no more paragraphs than told. A line is 20 high, a region 140 wide
 * and 130 high, and a row's cell has an inset of 2 above its first line and one of 4 below its
 * last. */

enum
{
    CHANGE_REGIONS = FREE_ROOMS,
    CHANGE_GRID = 30 /* A line grid's step. */
};

typedef struct text_change
{
    const char *name, *rows[2]; /* As change_text reads them. */
    size_t regions[2];
    unsigned frames[2]; /* The regions that begin a frame, a bit each; zero where each is a page. */
    bool unmarked; /* The regions do not say so: only a text whose breaks look for it needs them. */
    bool balance[2]; /* A frame the text ends in has it balanced over its columns. */
    litryn_paragraph_region sizes[2][CHANGE_REGIONS]; /* Zero for 140 and 130. */
    litryn_layout_unit grid;                          /* Where a line grid starts; zero for none. */
    litryn_layout_unit first[2]; /* The last region's first baseline; zero for its line's own. */
    bool firsts;                 /* Every region's. */
    /* litryn_paragraph_scoring.across, where words break after every third letter: a hyphen it
     * keeps from a region's end is here only of rows that stand again, which take the same lines
     * all the same, or, where it is turned, another too. */
    unsigned char across[2];
    bool turned;
    unsigned char widows[2]; /* Of a plain paragraph. */
    litryn_edit_range changed[2];
    /* So many are placed, and so many paragraphs do not stand, of a text with such a frame. */
    size_t count, placed, told;
    bool untried; /* No trial of a balanced frame: it is as it was, or its lines fill it. */
    litryn_paragraph_splice refused; /* Not walked: every paragraph is placed, by the plans that
                                      * are found. */
} text_change;

/* What a text's paragraphs have beside what free_flow gives them. */
typedef struct change_marks
{
    unsigned char breaks[FREE_ALL];
    litryn_paragraph_start_region starts[FREE_ALL];
    size_t start_count;
    bool grid[FREE_ALL];
} change_marks;

static bool change_row(char role)
{
    return role == 'h' || role == 'b' || role == 's' || role == 'f';
}

/* A paragraph's first letter: its kind (free_kind). */
static char change_kind(char role)
{
    static const char kinds[] = "getkl-miao"; /* 'G' is a row's. */
    const char *at = strchr(kinds, role == 'j'   ? 'k'
                                   : role == 'c' ? 'a'
                                   : role == 'p' ? 't'
                                                 : role);
    return change_row(role) ? 'G' : (char)('A' + (at ? at - kinds + 1 : 0));
}

/* The text whose paragraphs `rows` tells, two letters for each. The first is '.' for a plain one,
 * 'g' for one with a space of 10 above it, 'e' for one with a space of 20 below it, 'k' for one
 * kept with the next, 'i' for one kept with the next three lines, 't' for one kept together, 'l'
 * for one on the line grid, 'n' for one that begins a region, 'r' for one that starts no earlier
 * than in the second, 'y' and 'z' for one with a footnote of a line, of two words or none (in a
 * text whose paragraphs have one), 'x' for one with a footnote higher than a region and one of a
 * line, 'q' for one with such a high one in its last line but one, 'p' for one kept together with
 * such a high one in its first line and one of a line in its last, 'j' and 'm' for one kept with
 * the next, with such a high one and with two of a line, 'a' for one across the two columns of its
 * frame, 'o' for one with a space of 10 above it and 'c' for one with a footnote of a line, or, for
 * a row of one cell of a table, 'h' of its header, 'b' of its body, 's' of the body of one with a
 * space of 10 above it and 'f' of its footer. The second is how many lines it has, or 'w' for words
 * that take three lines 130 wide and four 100 wide, or 'v' for those that take two 140 wide and
 * three 100 wide behind two marks, or 'u' for a word that takes four, broken, and three where the
 * third may not end in a hyphen. How many paragraphs it has. */
static size_t change_text(free_flow *f, change_marks *m, const char *rows, char text[FREE_TEXT])
{
    const size_t count = strlen(rows) / 2;
    size_t n = 0;
    memset(m, 0, sizeof(*m));
    f->tabled = false;
    f->noted = strpbrk(rows, "yxjmcqp") != NULL;
    f->spanned = strpbrk(rows, "aoc") != NULL;
    for (size_t i = 0; i < count; ++i)
    {
        const char role = rows[2 * i], next = i + 1 < count ? rows[2 * i + 2] : '.';
        const char lines = rows[2 * i + 1];
        n += (size_t)snprintf(text + n, FREE_TEXT - n, "%s%c%s%s", i ? "\n\n" : "",
                              change_kind(role),
                              role == 'y' || role == 'c'   ? " Y1"
                              : role == 'z'                ? " Y0"
                              : role == 'x'                ? " Y9 Y1"
                              : role == 'j' || role == 'p' ? " Y9"
                              : role == 'm'                ? " Y1 Y1"
                                                           : "",
                              lines == 'w'   ? " aaaaaa bbbbbb cccccc dddddd"
                              : lines == 'v' ? " aaaaaa bbbbbb"
                              : lines == 'u' ? " aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                                             : "");
        for (int line = '1'; lines <= '9' && line < lines; ++line)
            n += (size_t)snprintf(text + n, FREE_TEXT - n, "\\newline()x%s",
                                  role == 'q' && line == lines - 2   ? " Y9"
                                  : role == 'p' && line == lines - 1 ? " Y1"
                                                                     : "");
        m->breaks[i] = role == 'n';
        if (role == 'r')
            m->starts[m->start_count++] = (litryn_paragraph_start_region){i, 1};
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

/* Whether the walk takes no more than told, its text that of a build from nothing. `verify` has it
 * compared with a build of its own also. With `fails`, every allocation of the change's builds
 * fails in turn. */
static bool text_changes(const text_change *c, bool verify, bool fails)
{
    free_flow f = {.keeps = true, .certified = true, .note_measure = 100, .frame = c->frames[0]};
    f.kinds[change_kind('b') - 'A'].space =
        (litryn_paragraph_block_space){2 * FREE_UNIT, 4 * FREE_UNIT};
    f.kinds[change_kind('g') - 'A'].space.before = 10 * FREE_UNIT;
    f.kinds[change_kind('e') - 'A'].space.after = 20 * FREE_UNIT;
    f.kinds[change_kind('k') - 'A'].keep.with_next = 1;
    f.kinds[change_kind('t') - 'A'].keep.together = true;
    f.kinds[change_kind('m') - 'A'].keep.with_next = 1;
    f.kinds[change_kind('i') - 'A'].keep.with_next = 3;
    f.kinds[change_kind('a') - 'A'].across = f.kinds[change_kind('o') - 'A'].across = 2;
    f.kinds[change_kind('o') - 'A'].space.before = 10 * FREE_UNIT;
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    free_stood stood;
    CHECK(free_stood_init(&stood));
    bool turns = false;
    bool counted = true;
    const bool parted = strpbrk(c->rows[0], "aoc") || strpbrk(c->rows[1], "aoc");
    for (size_t e = 0; e < 2; ++e)
    {
        f.region_count = c->regions[e];
        f.kinds[0].keep.minimum_after = c->widows[e];
        for (size_t i = 0; i < f.region_count; ++i)
        {
            const litryn_paragraph_region size = c->sizes[e][i];
            f.regions[i] = (litryn_paragraph_region){size.measure ? size.measure : 140,
                                                     (size.extent ? size.extent : 130) * FREE_UNIT};
            f.starts[i] = c->frames[e] >> i & 1u;
            f.balance[i] = (unsigned char)(!c->balance[e] ? 0 : f.starts[i] ? 3 : 1);
        }
        char text[FREE_TEXT], whole[FREE_WHOLE];
        change_marks marks;
        const size_t paragraphs = change_text(&f, &marks, c->rows[e], text);
        const size_t count = free_whole(&f, text, paragraphs, whole);
        const size_t edits = e ? c->count : 0;
        free_step t;
        CHECK(free_step_open(&t, whole, e, c->across[0] || c->across[1] ? 3 : 0, c->changed, edits,
                             shaping));
        CHECK(free_marks(&f, whole, &t.s.tv, paragraphs));
        free_paragraphs(&f, whole, NULL, count);
        litryn_paragraph_flow flow = free_request(&f, count);
        flow.break_before = marks.breaks;
        flow.break_count = count;
        if (!f.spanned && marks.start_count) /* Bands are regions that none names. */
        {
            flow.start_regions = marks.starts;
            flow.start_region_count = marks.start_count;
        }
        if (c->unmarked)
            flow.region_starts = NULL;
        if (!c->balance[e])
            flow.balance = NULL;
        if (c->grid)
        {
            flow.grid_increment = CHANGE_GRID * FREE_UNIT;
            flow.grid_start = c->grid * FREE_UNIT;
            flow.grid_tolerance = 1;
            flow.grid_align = marks.grid;
            flow.grid_count = count;
        }
        unsigned char kinds[CHANGE_REGIONS] = {0};
        litryn_layout_unit lengths[CHANGE_REGIONS] = {0}, metrics[2 * FREE_ALL] = {0};
        if (c->first[e])
        {
            for (size_t i = c->firsts ? 0 : f.region_count - 1; i < f.region_count; ++i)
            {
                kinds[i] = LITRYN_FLOW_FIRST_LENGTH;
                lengths[i] = c->first[e] * FREE_UNIT;
            }
            flow.first_kinds = kinds;
            flow.first_lengths = lengths;
            flow.first_metrics = metrics;
            flow.first_count = count;
        }
        t.q.flow = &flow;
        t.q.scoring.across = c->across[e];
        t.splice = c->refused ? c->refused : LITRYN_PARAGRAPH_SPLICE_TAKEN;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        if (c->across[e])
        {
            litryn_paragraph_optimizer_report turned;
            litryn_paragraph_optimizer_view v;
            t.q.scoring.across = 0;
            CHECK(optimize(&t.q, &turned, &v));
            turns |= v.line_count != expected.line_count;
            litryn_paragraph_optimizer_destroy(turned.result);
            t.q.scoring.across = c->across[e];
        }
        t.q.reuse_verify = verify;
        t.fails = fails && e;
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, &walked, &v));
        const size_t placed = walked.work.paragraphs - walked.reuse_kept;
        const bool more = e && !verify && !c->refused && placed > c->placed;
        const bool balances = c->balance[e] || f.spanned;
        size_t told = 0;
        for (size_t k = 0; k < walked.stretches.paragraphs.count; ++k)
            told += walked.stretches.paragraphs.range[k].length;
        const bool other = e && (c->untried != (balances && !walked.balance_trials) ||
                                 ((c->balance[0] || c->balance[1] || parted) && told != c->told));
        if (more || other)
            fprintf(stderr, "%s: %zu placed, %zu told, %zu trials of a balanced frame\n", c->name,
                    placed, told, walked.balance_trials);
        counted = counted && !more && !other;
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected) && same_areas(&v, &expected) &&
              free_rows(&flow, &v, &expected));
        CHECK(!e || c->refused || free_left(&stood, &v, paragraphs, &walked.stretches));
        CHECK(free_stood_take(&stood, &v));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    CHECK(turns == c->turned);
    free_stood_destroy(&stood);
    litryn_text_notes_destroy(&f.notes);
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    return counted;
}

/* A case walked, and walked under verify; the first one's allocations fail there too. */
static bool case_changes(const text_change *c, bool first)
{
    const bool passed = text_changes(c, false, true) && text_changes(c, true, first);
    if (!passed)
        fprintf(stderr, "%s: failed\n", c->name);
    return passed;
}

/* Every case is run, so that a change of the walk shows all it changes. */
static bool cases_change(const text_change *cases, size_t count)
{
    bool passed = true;
    for (size_t i = 0; i < count; ++i)
        passed = case_changes(&cases[i], !i) && passed;
    return passed;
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
        /* The space below the third ends at 119, then at 120. */
        {.name = "the only footnote goes, whose area cut the space below a paragraph",
         .rows = {".1y1.2e1.1", ".1.1.2e1.1"},
         .regions = {2, 2},
         .sizes = {{{0, 140}}, {{0, 140}}},
         .changed = {{1, 2, 1}, {5, 6, 0}},
         .count = 2,
         .placed = 3},
        /* The later one, whose line stands with the other's, ends what that held back. */
        {.name = "a paragraph with a footnote is joined to one with another",
         .rows = {".1q3y1.1", ".1p2.1"},
         .regions = {1, 1},
         .sizes = {{{0, 400}}, {{0, 400}}},
         .changed = {{1, 3, 1}, {4, 6, 2}},
         .count = 2,
         .placed = 1},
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
         .frames = {1, 1},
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
         .placed = 6},
        {.name = "what the next region held comes to ask for more",
         .rows = {"j1.1.1.1", "j1y1.1.1"},
         .regions = {4, 4},
         .sizes = {{{0, 60}, {100, 200}}, {{0, 60}, {100, 200}}},
         .changed = {{1, 2, 1}, {5, 5, 1}},
         .count = 2,
         .placed = 7},
        /* The first region has room for a line, the second's three and the third's, without their
         * notes, and with them for two lines: the second's words then take one more, wider. That
         * makes four lines, 145 with three notes, more than the next region holds, or 125. */
        {.name = "a line below what stood so loses its note",
         .rows = {"i1mvy1", "i1mv.1"},
         .regions = {3, 3},
         .sizes = {{{100, 102}, {140, 130}}, {{100, 102}, {140, 130}}},
         .changed = {{2, 3, 1}, {5, 6, 0}},
         .count = 2,
         .placed = 6},
        {.name = "a paragraph may start in the first region",
         .rows = {".1r1.1", ".1.1.1"},
         .regions = {2, 2},
         .refused = LITRYN_PARAGRAPH_SPLICE_FLOW},
        {.name = "the last footnote goes below a word that a column's end parts",
         .rows = {".3.u.1y1", ".3.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{3, 5, 1}},
         .count = 1,
         .placed = 1},
        {.name = "words above a word that a column's end may not part",
         .rows = {".1.2.u.1.1", ".1.2.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{0, 1, 1}},
         .count = 1},
        {.name = "words below such a word",
         .rows = {".1.2.u.1.1", ".1.2.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{3, 4, 1}},
         .count = 1},
        {.name = "such a word goes up from the column's end",
         .rows = {".3.u.1.1", ".2.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 2},
        {.name = "such a word goes down over the column's end",
         .rows = {".3.u.1.1", ".4.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 3},
        {.name = "a word comes to a column's end that may not part it",
         .rows = {".2.u.1.1", ".3.u.1.1"},
         .regions = {3, 3},
         .across = {1, 1},
         .turned = true,
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 2},
        {.name = "such a word goes to the next column's end",
         .rows = {".3.u.1.1", ".3.6.u.1.1"},
         .regions = {4, 4},
         .across = {1, 1},
         .turned = true,
         .changed = {{1, 1, 1}},
         .count = 1,
         .placed = 3}};
    CHECK(cases_change(cases, sizeof(cases) / sizeof(*cases)));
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
        /* The last body row and the footer row share a column, which none is high enough for. Set
         * at one's top, the footer row's third line would end it in a hyphen; without that the
         * two would fit. */
        {.name = "a row above a table whose footer row turns a word at a column's end",
         .rows = {".1b3fu", ".2b3fu"},
         .regions = {3, 3},
         .across = {1, 1},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 7},
        /* A cell's lines have the narrowest region's measure in every region. */
        {.name = "a later region is narrower",
         .rows = {".1b1bwb1", ".1b1bwb1"},
         .regions = {3, 3},
         .sizes = {{{0, 0}, {0, 0}, {130, 0}}, {{0, 0}, {0, 0}, {100, 0}}},
         .refused = LITRYN_PARAGRAPH_SPLICE_FLOW},
        {.name = "an earlier region is wider",
         .rows = {".6b1bwb1", ".6b1bwb1"},
         .regions = {3, 3},
         .sizes = {{{100, 0}}, {{130, 0}}},
         .refused = LITRYN_PARAGRAPH_SPLICE_FLOW}};
    CHECK(cases_change(cases, sizeof(cases) / sizeof(*cases)));
    printf("PASS a text with a table changes\n");
    return true;
}

/* Regions that six lines fill. */
#define CHANGE_FULL {{0, 120}, {0, 120}, {0, 120}, {0, 120}}

/* Texts that end in a balanced frame, unless told the second of two of two columns each. */
static bool balanced_edited(void)
{
    static const text_change cases[] = {
        /* Twelve lines fill the first frame, and four stand in the second, two in each column. */
        {.name = "words before a balanced frame",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words in a balanced frame",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 1,
         .told = 4},
        {.name = "a line goes into a balanced frame",
         .rows = {".4.4.4.1.1.1.1", ".5.4.4.1.1.1.1"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 4,
         .told = 7},
        {.name = "a line comes back from a balanced frame",
         .rows = {".5.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 4,
         .told = 7},
        {.name = "a paragraph before a balanced frame that lets the text stand",
         .rows = {".3.1.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .changed = {{0, 2, 1}},
         .count = 1,
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a text comes to end in the frame before",
         .rows = {".4.4.4.1.1", ".4.4.1.1"},
         .changed = {{2, 3, 0}},
         .count = 1,
         .placed = 2,
         .told = 4},
        {.name = "a text comes to end in the next frame",
         .rows = {".4.4.1.1", ".4.4.4.1.1"},
         .changed = {{2, 2, 1}},
         .count = 1,
         .placed = 4,
         .told = 5},
        {.name = "a text comes to end where the last frame begins",
         .rows = {".4.4.4.1.1", ".4.4.4"},
         .changed = {{3, 5, 0}},
         .count = 1,
         .told = 3},
        {.name = "a frame comes to balance",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .balance = {false, true},
         .told = 4},
        /* No column holds the heading and the paragraph it is kept with, which goes on into the
         * frame: it does so again only below the heading. */
        {.name = "a frame comes to balance a paragraph that a heading is kept with",
         .rows = {".6k1t8.1", ".6k1t8.1"},
         .balance = {false, true},
         .told = 3},
        {.name = "a frame no longer balances",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .balance = {true, false},
         .told = 4},
        /* What follows its last paragraph is told of with the footnote's, the next one. */
        {.name = "a text with a footnote goes on past the frame that it ended in",
         .rows = {".1y1.1.1", ".1y1.1.1.9"},
         .changed = {{4, 5, 2}},
         .count = 1,
         .placed = 6,
         .told = 6},
        /* Twelve lines need every column whole, and balancing leaves them so. */
        {.name = "words before a full frame",
         .rows = {".4.4.4.4.4.4", ".4.4.4.4.4.4"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 1,
         .told = 1,
         .untried = true,
         .sizes = {CHANGE_FULL, CHANGE_FULL}},
        {.name = "a full frame gives a line",
         .rows = {".4.4.4.4.4.4", ".4.4.4.4.4.3"},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 2,
         .told = 3,
         .sizes = {CHANGE_FULL, CHANGE_FULL}},
        {.name = "a line goes into a full frame",
         .rows = {".4.4.4.4.4.3", ".4.4.4.4.4.4"},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 2,
         .told = 3,
         .untried = true,
         .sizes = {CHANGE_FULL, CHANGE_FULL}},
        {.name = "a full frame no longer balances",
         .rows = {".4.4.4.4.4.4", ".4.4.4.4.4.4"},
         .balance = {true, false},
         .sizes = {CHANGE_FULL, CHANGE_FULL}},
        {.name = "paragraphs come before a balanced frame that takes a line",
         .rows = {".4.4.4.1.1.1.1", ".1.1.2.4.4.1.1.1.2"},
         .changed = {{0, 1, 3}, {6, 7, 1}},
         .count = 2,
         .placed = 5,
         .told = 7},
        {.name = "paragraphs before a frame go, and it no longer balances",
         .rows = {".1.1.2.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .changed = {{0, 3, 1}},
         .count = 1,
         .placed = 5,
         .told = 5,
         .balance = {true, false}},
        /* A heading may not end the first column, with the first line below it in the second. */
        {.name = "a heading goes to a balanced frame's second column",
         .rows = {".4.4.4.1k1.1.1", ".4.4.4.1.1k1.1.1"},
         .changed = {{3, 3, 1}},
         .count = 1,
         .placed = 5,
         .told = 6},
        {.name = "words before a balanced frame with a heading",
         .rows = {".4.4.4.1.1k1.1", ".4.4.4.1.1k1.1"},
         .changed = {{1, 2, 1}},
         .count = 1,
         .placed = 1,
         .told = 1,
         .untried = true},
        /* The one it is kept with has its first line above that frame, the rest in it. */
        {.name = "words in a balanced frame that a heading's text goes on into",
         .rows = {".4.4.2k1.4.1.1", ".4.4.2k1.4.1.1"},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 2,
         .told = 4},
        {.name = "less stands above a heading that goes on to a balanced frame",
         .rows = {".4.4.3k1t2.1.1.1", ".4.4.2k1t2.1.1.1"},
         .changed = {{2, 3, 1}},
         .count = 1,
         .placed = 4,
         .told = 6},
        /* A note is as deep as what is above it lets it be. */
        {.name = "words before a balanced frame with a footnote",
         .rows = {".4.4.4.1y1.1.1", ".4.4.4.1y1.1.1"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words below a mark in a balanced frame",
         .rows = {".4.4.4.1y1.1.1", ".4.4.4.1y1.1.1"},
         .changed = {{6, 7, 1}},
         .count = 1,
         .placed = 1,
         .told = 4},
        {.name = "words of a footnote in a balanced frame",
         .rows = {".4.4.4.1y1y1.1", ".4.4.4.1z1y1.1"},
         .changed = {{4, 5, 1}, {7, 8, 1}},
         .count = 2,
         .placed = 2,
         .told = 5},
        {.name = "a footnote before a balanced frame loses a word",
         .rows = {".4y3.4.1y1.1.1", ".4z3.4.1y1.1.1"},
         .changed = {{1, 2, 1}, {7, 8, 1}},
         .count = 2,
         .placed = 2,
         .told = 2,
         .untried = true},
        /* The first line in the frame begins its paragraph in the full column above. */
        {.name = "less stands above a footnote before a balanced frame",
         .rows = {".4.4y3.1.1.1.1", ".4.3y3.1.1.1.1"},
         .changed = {{1, 2, 1}},
         .count = 1,
         .placed = 5,
         .told = 6},
        /* Nothing stands before the frame. */
        {.name = "a line more above a footnote where the text is one balanced frame",
         .rows = {".1y1.1", ".2y1.1"},
         .changed = {{0, 1, 1}},
         .count = 1,
         .placed = 3,
         .told = 3},
        {.name = "words in a frame whose footnote goes on past it",
         .rows = {".4.1x1", ".4.1x1"},
         .changed = {{2, 3, 1}},
         .count = 1,
         .told = 3},
        /* A table's rows are not balanced: they stand as they were placed, the second row at the
         * frame's top. */
        {.name = "words below a table in a frame that balances no table, a footnote above it",
         .rows = {".4.4y1b1b1.1", ".4.4y1b1b1.1"},
         .changed = {{5, 6, 1}},
         .count = 1,
         .placed = 1,
         .told = 3,
         .untried = true},
        {.name = "words of a balanced frame's only paragraph and of its footnote",
         .rows = {".4.4.4y4", ".4.4.4y4"},
         .changed = {{3, 5, 2}},
         .count = 1,
         .told = 2},
        {.name = "a balanced frame loses columns",
         .rows = {".1.1.1.1", ".1.1.1.1"},
         .frames = {1, 13},
         .unmarked = true,
         .told = 4},
        {.name = "a balanced frame gets the column before it for its last one",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .frames = {5, 11},
         .unmarked = true,
         .told = 6},
        /* No line stood there before the frame balanced, nor could the next have. */
        {.name = "a balanced frame's last column begins lower",
         .rows = {".1.1.1.1", ".1.1.1.1"},
         .frames = {1, 1},
         .first = {20, 30},
         .told = 4},
        /* The paragraph before it is looked at too: it may end there. */
        {.name = "a balanced frame is lower",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 0}, {0, 90}, {0, 90}}},
         .placed = 5,
         .told = 6},
        {.name = "a frame before a balanced one is lower",
         .rows = {".4.4.4.1.1.1.1", ".4.4.4.1.1.1.1"},
         .sizes = {{{0, 0}}, {{0, 110}, {0, 110}}},
         .placed = 4,
         .told = 7}};
    bool passed = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        text_change c = cases[i];
        c.regions[0] = c.regions[1] = 4;
        if (!c.frames[0])
            c.frames[0] = c.frames[1] = 5;
        if (!c.balance[0] && !c.balance[1])
            c.balance[0] = c.balance[1] = true;
        passed = case_changes(&c, !i) && passed;
    }
    CHECK(passed);
    printf("PASS a text with a balanced frame changes\n");
    return true;
}

/* Texts with paragraphs across both columns of their frames, two of two columns each unless told.
 * One parts the text in bands: that above it is balanced over the columns, and the next opens below
 * it. */
static bool spans_edited(void)
{
    static const text_change cases[] = {
        /* Four lines stand above the heading, two in each column. */
        {.name = "words above a paragraph across columns",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2a1.1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 3,
         .told = 3},
        {.name = "words across columns",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2a1.1.1.1"},
         .changed = {{3, 4, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words below a paragraph across columns",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2a1.1.1.1"},
         .changed = {{5, 6, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        /* Five lines need 60 where four took 40, and the sixth stands in them. */
        {.name = "a line goes in above a paragraph across columns",
         .rows = {".1.1.2a1.1.1.1", ".1.2.2a1.1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 4,
         .told = 7},
        {.name = "a line goes in above it where the shorter column has room",
         .rows = {".1.2.2a1.1.1.1", ".2.2.2a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 3,
         .told = 3},
        {.name = "a paragraph across columns takes a line",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2a2.1.1.1"},
         .changed = {{3, 4, 1}},
         .placed = 2,
         .told = 4,
         .untried = true},
        {.name = "a paragraph across columns is put in",
         .rows = {".1.1.2.1.1.1", ".1.1.2a1.1.1.1"},
         .changed = {{3, 3, 1}},
         .placed = 7,
         .told = 7},
        {.name = "the only paragraph across columns goes",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2.1.1.1"},
         .changed = {{3, 4, 0}},
         .placed = 5,
         .told = 6},
        {.name = "one of two paragraphs across columns goes",
         .rows = {".1.1.2a1.1.1a1.1.1", ".1.1.2a1.1.1.1.1"},
         .changed = {{6, 7, 0}},
         .placed = 4,
         .told = 4,
         .untried = true},
        {.name = "a second paragraph across columns below the first",
         .rows = {".1.1.2a1.1.1.1", ".1.1.2a1a1.1.1.1"},
         .changed = {{4, 4, 1}},
         .placed = 3,
         .told = 5,
         .untried = true},
        /* It goes on below the first, where it opened a band. */
        {.name = "a paragraph below one across columns comes to stand across them too",
         .rows = {".1.1.2a1.1.1", ".1.1.2a1a1.1"},
         .changed = {{4, 5, 1}},
         .placed = 2,
         .told = 2,
         .untried = true},
        {.name = "words above two paragraphs across columns",
         .rows = {".1.1.2a1a1.1.1.1", ".1.1.2a1a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 3,
         .told = 3},
        {.name = "a text comes to begin across its columns",
         .rows = {".1.1.2.1", "a1.1.1.2.1"},
         .changed = {{0, 0, 1}},
         .placed = 2,
         .told = 5,
         .untried = true},
        {.name = "words below a paragraph across columns that begins the text",
         .rows = {"a1.1.1.2.1", "a1.1.1.2.1"},
         .changed = {{2, 3, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a paragraph that a heading is kept with comes to stand across the columns",
         .rows = {".1.1k1.2.1", ".1.1k1a2.1"},
         .changed = {{3, 4, 1}},
         .placed = 6,
         .told = 5},
        /* Eleven lines need 120 above it, and none is left for it there. */
        {.name = "a paragraph across columns goes to the next frame",
         .rows = {".4.4.1a1.1.1", ".4.4.3a1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 5,
         .told = 6},
        {.name = "a paragraph across columns comes back from the next frame",
         .rows = {".4.4.3a1.1.1", ".4.4.1a1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 5,
         .told = 6},
        {.name = "a line above a paragraph across columns that begins a frame",
         .rows = {".4.4.3a1.1.1", ".4.4.4a1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 3,
         .told = 3},
        /* Twelve lines fill the first frame, and four stand in the second above the heading. */
        {.name = "words in a full frame before a paragraph across columns",
         .rows = {".4.4.4.4a1.1.1", ".4.4.4.4a1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a line goes in a full frame before a paragraph across columns",
         .rows = {".4.4.4.4a1.1.1", ".5.4.4.4a1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 4,
         .told = 7},
        {.name = "the first of two paragraphs across columns goes",
         .rows = {".1.1.2a1a1.1.1", ".1.1.2a1.1.1"},
         .changed = {{3, 4, 0}},
         .placed = 4,
         .told = 6},
        /* The columns above are full: none is left that would balance. */
        {.name = "a paragraph across columns that begins a frame takes a line",
         .rows = {".4.4.4a1.1.1", ".4.4.4a2.1.1"},
         .sizes = {CHANGE_FULL, CHANGE_FULL},
         .changed = {{3, 4, 1}},
         .placed = 1,
         .told = 3,
         .untried = true},
        /* It is no longer kept with the next, which had taken it to the next frame. */
        {.name = "a heading's paragraph comes to stand across the columns of the next frame",
         .rows = {".4.2.5k1.1.1", ".4.2.5k1a1.1"},
         .changed = {{4, 5, 1}},
         .placed = 7,
         .told = 6},
        {.name = "a line goes between balanced columns that stay as high",
         .rows = {".5.5a1.1.1.1a1.1", ".5.4a1.1.1.1a1.1"},
         .changed = {{1, 2, 1}},
         .placed = 2,
         .told = 2},
        /* The last stood below a line in the fourth column, and stands so in the fourth band. */
        {.name = "a paragraph across columns takes the place of three columns above another",
         .rows = {".6.6.6.1.4", ".4a1.1.4"},
         .changed = {{0, 3, 2}},
         .placed = 4,
         .told = 4},
        {.name = "three columns take the place of a paragraph across them above another",
         .rows = {".4a1.1.4", ".6.6.6.1.4"},
         .changed = {{0, 2, 3}},
         .placed = 5,
         .told = 5},
        /* None held it whole. */
        {.name = "the next frame comes to hold a paragraph below one across columns whole",
         .rows = {"a1t6.1", "a1t6.1"},
         .sizes = {{{0, 0}, {0, 0}, {0, 100}, {0, 100}}, {{0, 0}}},
         .placed = 3,
         .told = 3,
         .untried = true},
        /* Four lines stood above it, two in each column. */
        {.name = "a paragraph across columns is one of a column's",
         .rows = {".1.1.2a1.1.1", ".1.1.2.1.1.1"},
         .changed = {{3, 4, 1}},
         .placed = 6,
         .told = 6},
        {.name = "a paragraph above two paragraphs across columns is cut in two",
         .rows = {".4.4.4a1.1a1.1", ".4.2.2.4a1.1a1.1"},
         .changed = {{1, 2, 2}},
         .placed = 4,
         .told = 4},
        /* The space above it stands below the columns, not at the next frame's top, where it opens
         * once they fill theirs. */
        {.name = "a paragraph across columns with a space above it goes to the next frame",
         .rows = {".4.4o1.1.1", ".6.6o1.1.1"},
         .sizes = {CHANGE_FULL, CHANGE_FULL},
         .changed = {{0, 2, 2}},
         .placed = 4,
         .told = 5,
         .untried = true},
        /* A first baseline is told for a frame's columns, not for those below a heading. The
         * heading's line fills the frame before. */
        {.name = "a paragraph across columns goes from the top of the frame before its text",
         .rows = {".4.5a1.3.1", ".4.4a1.3.1"},
         .sizes = {{{0, 118}, {0, 118}, {0, 118}, {0, 118}},
                   {{0, 118}, {0, 118}, {0, 118}, {0, 118}}},
         .first = {30, 30},
         .firsts = true,
         .changed = {{1, 2, 1}},
         .placed = 5,
         .told = 5},
        {.name = "a line goes in the first of two paragraphs across columns",
         .rows = {".1a1a1.1", ".1a2a1.1"},
         .changed = {{1, 2, 1}},
         .placed = 1,
         .told = 3,
         .untried = true},
        /* The space below the third, which the end of its column cut to 10. */
        {.name = "a text below a paragraph across columns goes away from its column's end",
         .rows = {"a2.3e1.1", "a2.1e1.1"},
         .changed = {{1, 2, 1}},
         .placed = 3,
         .told = 3,
         .untried = true},
        {.name = "a paragraph with a space above it below one across columns",
         .rows = {".1.1.2a1g1.1.1", ".1.1.2a2g1.1.1"},
         .changed = {{3, 4, 1}},
         .placed = 2,
         .told = 4,
         .untried = true},
        {.name = "a paragraph on a line grid below one across columns",
         .rows = {".1.1.2a1l1.1.1", ".1.1.2a2l1.1.1"},
         .grid = 5,
         .changed = {{3, 4, 1}},
         .placed = 3,
         .told = 4,
         .untried = true},
        /* The band above holds a table's lines, and is not balanced. */
        {.name = "a line goes in a table above a paragraph across columns",
         .rows = {".1b1b1b1a1.1.1", ".1b1b2b1a1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 6,
         .told = 7,
         .untried = true},
        /* The band of the table is as high as its rows stand; nothing above it is placed again. */
        {.name = "a line goes above two paragraphs across columns with a table between them",
         .rows = {".1.2a2b1b1a1.1.1", ".1.1a2b1b1a1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 6,
         .told = 8},
        {.name = "a second column's first line begins lower above a paragraph across columns",
         .rows = {".4.4.4.4a1.1", ".4.4.4.4a1.1"},
         .first = {20, 30},
         .placed = 1,
         .told = 3},
        {.name = "a frame with a paragraph across its columns is lower",
         .rows = {".4.4.4.4a1.4.4", ".4.4.4.4a1.4.4"},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 0}, {0, 90}, {0, 90}}},
         .placed = 5,
         .told = 7},
        /* It stands as it stood, two frames above them. */
        {.name = "a paragraph across columns above a frame whose columns get another width",
         .rows = {"a1.5.5.6.6.1.1", "a1.5.5.6.6.1.1"},
         .regions = {6, 6},
         .frames = {21, 21},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 0}, {0, 0}, {0, 0}, {100, 0}, {100, 0}}},
         .placed = 4,
         .told = 4,
         .untried = true},
        {.name = "a text's last frame balances below a paragraph across its columns",
         .rows = {".4.4.4a1.1.1.1", ".4.4.4a1.1.1.1"},
         .balance = {false, true},
         .placed = 3,
         .told = 3},
        {.name = "words in a last frame that balances below a paragraph across its columns",
         .rows = {".4.4.4a1.1.1.1", ".4.4.4a1.1.1.1"},
         .balance = {true, true},
         .changed = {{5, 6, 1}},
         .placed = 3,
         .told = 3},
        {.name = "words across the columns of a last frame that balances",
         .rows = {".4.4.4a1.1.1.1", ".4.4.4a1.1.1.1"},
         .balance = {true, true},
         .changed = {{3, 4, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        /* Past the last region a line is as wide as that. */
        {.name = "words past the last region below a paragraph across columns",
         .rows = {".6.4a1.w.1", ".6.4a1.w.1"},
         .regions = {2, 2},
         .changed = {{4, 5, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a line goes in below a paragraph across columns that fills the last frame",
         .rows = {".6.6a6.1.1.1.1", ".6.6a6.2.1.1.1"},
         .sizes = {CHANGE_FULL, CHANGE_FULL},
         .changed = {{3, 4, 1}},
         .placed = 1,
         .told = 4,
         .untried = true},
        {.name = "a text below a paragraph across columns gets a frame",
         .rows = {".6.4a1.w.1", ".6.4a1.w.1"},
         .regions = {2, 4},
         .placed = 4,
         .told = 5},
        {.name = "a text below a paragraph across columns loses its frame",
         .rows = {".6.4a1.w.1", ".6.4a1.w.1"},
         .regions = {4, 2},
         .placed = 4,
         .told = 5},
        {.name = "a first paragraph across columns below a word that a column's end parts",
         .rows = {".3.u.6.1.1", ".3.u.6a1.1.1"},
         .across = {1, 1},
         .turned = true,
         .changed = {{3, 3, 1}},
         .placed = 6,
         .told = 6},
        {.name = "the only paragraph across columns goes from below such a word",
         .rows = {".3.u.6a1.1.1", ".3.u.6.1.1"},
         .across = {1, 1},
         .turned = true,
         .changed = {{3, 4, 0}},
         .placed = 4,
         .told = 5},
        {.name = "a text goes past a frame of another width",
         .rows = {".6.6a1.6.4.w.1", ".6.6a2.6.4.w.1"},
         .sizes = {{{0, 0}, {0, 0}, {100, 0}, {100, 0}}, {{0, 0}, {0, 0}, {100, 0}, {100, 0}}},
         .changed = {{2, 3, 1}},
         .placed = 4,
         .told = 5,
         .untried = true},
        {.name = "words above a footnote above a paragraph across columns",
         .rows = {".1y1.1.1a1.1.1.1", ".1y1.1.1a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 4,
         .told = 4},
        {.name = "words below a footnote's paragraph above one across columns",
         .rows = {".1y1.1.1a1.1.1.1", ".1y1.1.1a1.1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 4,
         .told = 4},
        {.name = "words above a footnote in the second of the columns above one across them",
         .rows = {".1.1.1y1a1.1.1.1", ".1.1.1y1a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 4,
         .told = 4},
        {.name = "words above a footnote that balancing takes to the second column",
         .rows = {".1.1.1y1.1a1.1.1", ".1.1.1y1.1a1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 5,
         .told = 5},
        {.name = "words across columns, a footnote in the second above",
         .rows = {".1.1.1y1a1.1.1.1", ".1.1.1y1a1.1.1.1"},
         .changed = {{4, 5, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a footnote comes above a paragraph across columns",
         .rows = {".1.1.1.1a1.1.1y1", ".1y1.1.1a1.1.1y1"},
         .changed = {{1, 2, 1}, {8, 9, 2}},
         .placed = 7,
         .told = 10},
        {.name = "a footnote above a paragraph across columns goes",
         .rows = {".1y1.1.1a1.1.1y1", ".1.1.1.1a1.1.1y1"},
         .changed = {{1, 2, 1}, {8, 10, 1}},
         .placed = 6,
         .told = 9},
        {.name = "words below a paragraph across columns, a footnote above it",
         .rows = {".1y1.1.1a1.1.1.1", ".1y1.1.1a1.1.1.1"},
         .changed = {{6, 7, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words below a paragraph across columns, a footnote below it",
         .rows = {".1.1.1.1a1.1y1.1.1", ".1.1.1.1a1.1y1.1.1"},
         .changed = {{7, 8, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a line goes in above a paragraph across columns, a footnote below it",
         .rows = {".1.1.1.1a1.1y1.1.1", ".1.2.1.1a1.1y1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 6,
         .told = 9},
        {.name = "a footnote comes below a paragraph across columns",
         .rows = {".1.1.1.1a1.1.1.1y1", ".1.1.1.1a1.1y1.1y1"},
         .changed = {{6, 7, 1}, {9, 10, 2}},
         .placed = 5,
         .told = 5,
         .untried = true},
        {.name = "a footnote goes on past a paragraph across columns",
         .rows = {".1x1.1a1.1.1.1", ".1x1.1a1.1.1.1"},
         .changed = {{2, 3, 1}},
         .placed = 1,
         .told = 1},
        {.name = "words of the paragraph whose footnote goes on past one across columns",
         .rows = {".1x1.1a1.1.1.1", ".1x1.1a1.1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        /* Five of its ten lines stand in the first of the columns below, which leave no room there
         * for two lines kept together, and reach further down than those and the row below them. */
        {.name = "a row below a paragraph that a carried footnote has go to the second column",
         .rows = {".6x1a1t2b1a1.1", ".6x1a1t2b1a1.1"},
         .regions = {6, 6},
         .frames = {21, 21},
         .changed = {{4, 5, 1}},
         .placed = 2,
         .told = 2,
         .untried = true},
        {.name = "the next frame comes to hold a line with its notes below one across columns",
         .rows = {"a1x1.1.1", "a1x1.1.1"},
         .sizes = {{{0, 0}}, {{0, 0}, {0, 0}, {0, 300}, {0, 300}}},
         .placed = 3,
         .told = 4,
         .untried = true},
        /* Set below the text above it, the one with the footnote had its last line there alone,
         * past columns that the footnote fills, and so it went on to the second column, where
         * its fourth line takes the last along to the third. */
        {.name = "a frame two further no longer holds two lines",
         .rows = {"a1.2q5.1.1", "a1.2q5.1.1"},
         .regions = {9, 9},
         .frames = {73, 73},
         .sizes =
             {{{0, 110}, {0, 110}, {0, 110}, {0, 30}, {0, 30}, {0, 30}},
              {{0, 110}, {0, 110}, {0, 110}, {0, 30}, {0, 30}, {0, 30}, {0, 35}, {0, 35}, {0, 35}}},
         .widows = {2, 2},
         .placed = 4,
         .told = 5,
         .untried = true},
        {.name = "a line goes in above a footnote that goes on past a paragraph across columns",
         .rows = {".1x1.1a1.1.1.1", ".2x1.1a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 2,
         .told = 2,
         .untried = true},
        /* Of the footnote's ten lines the second column, which holds nothing else, had six and has
         * seven. */
        {.name = "a line goes in where a footnote goes on beside, in columns that end as deep",
         .rows = {".2j1a1.1", ".3j1a1.1"},
         .sizes = {{{0, 170}, {0, 170}, {0, 170}, {0, 170}},
                   {{0, 170}, {0, 170}, {0, 170}, {0, 170}}},
         .changed = {{0, 1, 1}},
         .placed = 2,
         .told = 2},
        {.name = "words below one that a footnote goes on past",
         .rows = {".1x1.1a1.1.1.1", ".1x1.1a1.1.1.1"},
         .changed = {{5, 6, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a footnote of words across columns",
         .rows = {".1.1.1c1.1.1.1", ".1.1.1c1.1.1.1"},
         .changed = {{3, 4, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words across columns get a footnote",
         .rows = {".1.1.1a1.1.1y1", ".1.1.1c1.1.1y1"},
         .changed = {{3, 4, 1}, {7, 8, 2}},
         .placed = 6,
         .told = 6,
         .untried = true},
        {.name = "words above a paragraph across columns with a footnote",
         .rows = {".1.1.1c1.1.1.1", ".1.1.1c1.1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 3,
         .told = 3},
        {.name = "words below a paragraph across columns with a footnote",
         .rows = {".1.1.1c1.1.1.1", ".1.1.1c1.1.1.1"},
         .changed = {{5, 6, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words above two paragraphs across columns, each with a footnote",
         .rows = {".1.1.1c1c1.1.1", ".1.1.1c1c1.1.1"},
         .changed = {{1, 2, 1}},
         .placed = 3,
         .told = 3},
        {.name = "words above a paragraph across columns with a footnote that ends the text",
         .rows = {".1.1.1.1c1", ".1.1.1.1c1"},
         .changed = {{1, 2, 1}},
         .placed = 4,
         .told = 4},
        {.name = "a line goes in above such a paragraph",
         .rows = {".1.1.1.1c1", ".1.2.1.1c1"},
         .changed = {{1, 2, 1}},
         .placed = 5,
         .told = 5},
        {.name = "the last words, across columns, get a footnote",
         .rows = {".1y1.1.1a1", ".1y1.1.1c1"},
         .changed = {{4, 5, 1}, {6, 6, 1}},
         .placed = 3,
         .told = 3,
         .untried = true},
        {.name = "the last words, across columns, lose their footnote",
         .rows = {".1y1.1.1c1", ".1y1.1.1a1"},
         .changed = {{4, 5, 1}, {6, 7, 0}},
         .placed = 2,
         .told = 2,
         .untried = true},
        {.name = "a paragraph across columns is put in above a footnote",
         .rows = {".1.1.2y1.1.1", ".1.1.2a1y1.1.1"},
         .changed = {{3, 3, 1}},
         .placed = 8,
         .told = 8},
        {.name = "a paragraph across columns is put in below a footnote",
         .rows = {".1y1.2.1.1.1", ".1y1.2a1.1.1.1"},
         .changed = {{3, 3, 1}},
         .placed = 8,
         .told = 8},
        {.name = "the only paragraph across columns goes from below a footnote",
         .rows = {".1y1.2a1.1.1.1", ".1y1.2.1.1.1"},
         .changed = {{3, 4, 0}},
         .placed = 6,
         .told = 7},
        {.name = "a footnote carried to a frame that a paragraph across columns begins",
         .rows = {".5.4x1a1.1.1.1", ".5.4x1a1.1.1.1"},
         .changed = {{0, 1, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "words below a frame that a paragraph across columns begins so",
         .rows = {".5.4x1a1.1.1.1", ".5.4x1a1.1.1.1"},
         .changed = {{5, 6, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        /* More bands than the flow has columns stand above it. */
        {.name = "the first footnote, in the frame after a paragraph across columns",
         .rows = {".1.1.1.1a1.1.1.1.1.1.1.1", ".1.1.1.1a1.1.1.1.1.1.1y1"},
         .changed = {{11, 12, 2}},
         .placed = 2,
         .told = 2,
         .untried = true},
        {.name = "the last footnote goes from the frame after a paragraph across columns",
         .rows = {".1.1.1.1a1.1.1.1.1.1.1y1", ".1.1.1.1a1.1.1.1.1.1.1.1"},
         .changed = {{11, 13, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name = "a footnote no longer reaches the frame of a paragraph across columns",
         .rows = {".5.4x1a1.1.1.1", ".5.4y1a1.1.1.1"},
         .changed = {{2, 3, 1}, {7, 9, 1}},
         .placed = 9,
         .told = 8},
        {.name = "a footnote below the last of three paragraphs across columns",
         .rows = {".1.1a1.1.1a1.1.1a1.1y1", ".1.1a1.1.1a1.1.1a1.1y1"},
         .changed = {{10, 12, 2}},
         .placed = 2,
         .told = 2,
         .untried = true},
        {.name = "words between two paragraphs across columns with footnotes above and below",
         .rows = {".1y1a1.1.1.1.1a1y1.1", ".1y1a1.1.1.1.1a1y1.1"},
         .changed = {{4, 5, 1}},
         .placed = 5,
         .told = 4},
        {.name = "a footnote past the last region below a paragraph across columns",
         .rows = {".4.4a1.6.4.5y1.1", ".4.4a1.6.4.5y1.1"},
         .regions = {2, 2},
         .changed = {{6, 7, 1}},
         .placed = 1,
         .told = 1,
         .untried = true},
        {.name =
             "a text's last frame balances, with a footnote, below a paragraph across its columns",
         .rows = {".4.4.4a1.1y1.1.1", ".4.4.4a1.1y1.1.1"},
         .balance = {true, true},
         .changed = {{6, 7, 1}},
         .placed = 4,
         .told = 4}};
    bool passed = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        text_change c = cases[i];
        if (!c.regions[0])
            c.regions[0] = c.regions[1] = 4;
        for (size_t k = 0; k < 2; ++k)
            c.count += c.changed[k].end || c.changed[k].length;
        if (!c.frames[0])
            c.frames[0] = c.frames[1] = 5;
        passed = case_changes(&c, !i) && passed;
    }
    CHECK(passed);
    printf("PASS a text with paragraphs across columns changes\n");
    return true;
}
