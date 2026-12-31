/* A `\\break` and a `break-before` in an open document: before each kind of block, under edits, and
 * what stays at the top of what they start. Included by test_publication_locality.c, whose sessions
 * it opens. */
#ifndef LITRYN_TEST_BREAK_CHECKS_H
#define LITRYN_TEST_BREAK_CHECKS_H

/* \\break under edits (LANGUAGE "\\break"): written between paragraphs or inside one, of each kind
 * a two-column paginate takes, alone or beside a style's own break-before, and removed, each
 * publication equal to a cold compile with its proof; the page and column counts say where the
 * next paragraph starts. */
static bool break_atoms_follow_edits(void)
{
    static const char text[] =
        "\\style(base,leading:18pt,space-before:0pt,space-after:0pt,composer:line)\n"
        "\\style(opener,base:base,break-before:page)\n"
        "\\paginate(a,width:4in,height:2in,margin:0.25in,columns:2,gutter:0.25in){"
        "\\block(base){One.}\n\n\\block(base){Two three.}\n\n\\block(base){Four.}}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
        size_t first, later, pages; /* Lines in the first page's columns, and the page count. */
    } steps[] = {
        {NULL, NULL, 3, 0, 1},
        {"\\block(base){Two", "\\break(column)\n\n\\block(base){Two", 1, 2, 1},
        {"\\break(column)", "\\break(page)", 1, 0, 2},
        {"\\break(page)", "\\break", 1, 0, 2},
        {"\\break\n\n", "", 3, 0, 1},
        {"{Two three.}", "{Two \\break(column) three.}", 2, 2, 1},
        {"\\break(column) ", "\\break(frame) ", 2, 0, 2},
        {"\\block(base){Four", "\\block(opener){Four", 2, 0, 3},
        {"\\break(frame) ", "", 2, 0, 2},
    };

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        if (steps[k].from)
        {
            const size_t at = offset_of(t.s, steps[k].from);
            CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
            CHECK(proof_equals_cold(t.s, &t.report));
        }
        size_t first = 0, later = 0, pages = 0;
        CHECK(page_columns(&t, 0, &first, &later, &pages));
        if (first != steps[k].first || later != steps[k].later || pages != steps[k].pages)
            fprintf(stderr, "break step %zu: %zu and %zu lines on the first of %zu\n", k, first,
                    later, pages);
        CHECK(first == steps[k].first && later == steps[k].later && pages == steps[k].pages);
    }
    session_close(&t);
    puts("PASS \\break under edits: a column, page and frame break between paragraphs and inside "
         "one, beside a style's break, and removed; equal to cold");
    return true;
}

/* Whether every line of a session's text but the first, "Before.", stands on page `page` in column
 * `column` of two, that first on page 0 in the first, and the pages are as many as that asks. */
static bool stands_at(session *t, size_t page, size_t column, const char *name)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK && v.page_boxes);
    size_t line = SIZE_MAX, lines = 0;
    bool stands = v.pages == page + 1;
    for (size_t i = 0; i < v.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        if (r.kind != LITRYN_INSPECTION_CELL || r.line == line)
        {
            continue;
        }
        line = r.line;
        const size_t at = r.left > v.page_boxes[r.page].paper_width / 2;
        stands = stands && r.page == (lines ? page : 0) && at == (lines ? column : 0);
        if (!stands)
        {
            fprintf(stderr,
                    "%s: line %zu on page %u of %zu, column %zu, not page %zu, column %zu\n", name,
                    lines, (unsigned)r.page, v.pages, at, lines ? page : 0, lines ? column : 0);
            return false;
        }
        ++lines;
    }
    if (!stands || lines < 3)
    {
        fprintf(stderr, "%s: %zu lines on %zu pages\n", name, lines, v.pages);
    }
    return stands && lines >= 3;
}

/* Every kind of block starts where a break before it says, and what follows it goes on below it
 * (LANGUAGE "\\break", "Breaks and sides"): a `\\break` of each kind, one in a paragraph's end, one
 * within a `\\quote`, and a `break-before` of the block round it. Each break is written into the
 * open document and taken out again, each publication equal to cold with its proof. */
static bool blocks_start_after_breaks(void)
{
    static const struct
    {
        const char *name, *source;
    } blocks[] = {
        {"a paragraph", "Far."},
        {"a heading", "\\heading{Far}"},
        {"a title", "\\title{Far}"},
        {"an author", "\\author{Far}"},
        {"a list", "\\list{\\item{Far.}}"},
        {"a numbered list", "\\list(kind: numbered){\\item{Far.}}"},
        {"a quotation", "\\quote{Far.}"},
        {"a box", "\\block(fill: black, inset: 4pt, color: white){Far.}"},
        {"lines as written", "\\verbatim{Far.}"},
        {"maths", "\\equation{x}"},
        {"numbered maths", "\\equation(numbering: \"({n})\"){x}"},
        {"a figure",
         "\\figure{\\rectangle(width: 1in, height: 0.3in, fill: black)\\caption{Far.}}"},
        {"a figure below its caption",
         "\\figure{\\caption{Far.}\\rectangle(width: 1in, height: 0.3in, fill: black)}"},
        {"a table", "\\table{\\row{Far. | B}\\row{C | D}}"},
        {"a table without lines", "\\table(stroke: none){\\row{Far. | B}\\row{C | D}}"},
        {"a table with a header row", "\\table(header-rows: 1){\\row{Far. | B}\\row{C | D}}"},
        {"a table below its caption", "\\table{\\caption{Far.}\\row{A | B}}"},
        {"a table above its caption", "\\table{\\row{A | B}\\caption{Far.}}"},
        {"a table of a cell that spans rows",
         "\\table{\\row{\\cell(row-span: 2){Far.} | B}\\row{D}}"},
        {"a table in an item", "\\list{\\item{\\table{\\row{Far. | B}\\row{C | D}}}}"},
        {"a table in a quotation", "\\quote{\\table{\\row{Far. | B}\\row{C | D}}}"},
        {"a list in a table", "\\table{\\row{\\cell{\\list{\\item{Far.}\\item{More.}}} | B}}"},
        {"a table with a note", "\\table{\\row{Far.\\footnote{Note.} | B}\\row{C | D}}"},
        {"a paragraph with a note", "Far.\\footnote{Note.}\n\nMore."},
        {"a paragraph round maths", "Far \\equation{x} more."},
        {"a paragraph round a list", "Far \\list{\\item{Item.}} more."},
        {"two paragraphs", "Far.\n\nMore."},
        {"a list of two", "\\list{\\item{Far.}\\item{More.}}"},
        {"a list in a list", "\\list{\\item{Far.\\list{\\item{Inner.}}}\\item{More.}}"},
        {"a quotation of two", "\\quote{Far.\n\nMore.}"},
        {"a box of two", "\\block(fill: black, inset: 4pt, color: white){Far.\n\nMore.}"},
        {"a heading and its contents", "\\heading{Far}\n\n\\contents"},
        {"a table and text", "\\table{\\row{Far. | B}}\n\nMore."},
        {"text and a table", "Far.\n\n\\table{\\row{C | D}}"},
    };

    static const struct
    {
        const char *before, *after; /* What is written round the block. */
        size_t page, column;
    } breaks[] = {
        {"\\break(column)\n\n", "", 0, 1},
        {"\\break(frame)\n\n", "", 1, 0},
        {"\\break(page)\n\n", "", 1, 0},
        {"\\break(left)\n\n", "", 1, 0},
        {"\\break(right)\n\n", "", 2, 0},
        {"\\break(page)\\break(column)\n\n", "", 0, 1},
        {"\\block(break-before: column){", "}", 0, 1},
        {"\\block(break-before: page){", "}", 1, 0},
        {"\\block(break-before: right){", "}", 2, 0},
        {"\\break(column)\n\n\\block(break-before: page){", "}", 0, 1},
        {"\\quote{\\break(page)\n\n", "}", 1, 0},
        {"\\quote{\\block(break-before: page){", "}}", 1, 0},
    };

    static const char open[] = "\\document(binding: left, math-font: \"STIX Two Math\")\n"
                               "\\paginate(a, width: 5in, height: 3in, margin: 0.25in, columns: 2, "
                               "gutter: 0.5in){Before.\n\n";
    litryn_live_native_policy saved;
    CHECK(give_maths_face(&saved));
    bool held = true;
    for (size_t b = 0; b < sizeof(blocks) / sizeof(*blocks); ++b)
    {
        const char *block = blocks[b].source;
        const int n = snprintf(source, CAP, "%s%s\n\nAfter.}\n", open, block);
        session t;
        CHECK(session_open(&t, source, (size_t)n, true, 0));
        CHECK(equals_cold(t.s, &t.report));
        for (size_t k = 0; k < sizeof(breaks) / sizeof(*breaks); ++k)
        {
            char broken[512], name[160];
            const size_t length = (size_t)snprintf(broken, sizeof(broken), "%s%s%s",
                                                   breaks[k].before, block, breaks[k].after);
            const size_t at = sizeof(open) - 1;
            snprintf(name, sizeof(name), "%s in %.*s", blocks[b].name,
                     (int)(length - strlen(block)), breaks[k].before);
            CHECK(session_edit(&t, at, at + strlen(block), broken));
            CHECK(proof_equals_cold(t.s, &t.report));
            held = stands_at(&t, breaks[k].page, breaks[k].column, name) && held;
            CHECK(session_edit(&t, at, at + length, block));
            CHECK(proof_equals_cold(t.s, &t.report));
            held = stands_at(&t, 0, 0, name) && held;
        }
        session_close(&t);
    }
    session_native = saved;
    CHECK(held);
    puts(
        "PASS every kind of block starts where a break before it says, and what follows it goes on "
        "below it; equal to cold");
    return true;
}

/* The space before a paragraph stays at the top of a page a break starts (LANGUAGE "Breaks and
 * sides"), whether a `\\break` or a `break-before` starts it, and for a list's first item as for a
 * paragraph; at the top of a column, which a break starts too, it goes. */
static bool space_stays_after_a_page_break(void)
{
    static const char *const texts[] = {"Far.", "\\list{\\item{Far.}}"};

    static const struct
    {
        const char *before, *option;
        bool stays;
    } breaks[] = {{"\\break(page)\n\n", "", true},
                  {"", ", break-before: page", true},
                  {"\\break(column)\n\n", "", false},
                  {"", ", break-before: column", false}};

    for (size_t k = 0; k < sizeof(texts) / sizeof(*texts); ++k)
    {
        for (size_t b = 0; b < sizeof(breaks) / sizeof(*breaks); ++b)
        {
            const int n = snprintf(source, CAP,
                                   "\\paginate(a, width: 5in, height: 3in, margin: 0.25in, "
                                   "columns: 2){Before.\n\n%s\\block(space-before: 0.5in%s){%s}}\n",
                                   breaks[b].before, breaks[b].option, texts[k]);
            session t;
            CHECK(session_open(&t, source, (size_t)n, true, 0));
            litryn_live_snapshot snap;
            litryn_inspection_view v;
            litryn_inspection_work w;
            CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snap.inspection &&
                  litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK);
            litryn_i64 tops[2] = {0}; /* Of the first word and of the last. */
            bool any = false;
            for (size_t i = 0; i < v.region_count; ++i)
            {
                litryn_inspection_region r;
                CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
                if (r.kind == LITRYN_INSPECTION_CELL)
                {
                    tops[0] = any ? tops[0] : r.top;
                    tops[1] = r.top;
                    any = true;
                }
            }
            /* `Before.` stands at the top of its own. */
            const litryn_i64 below = tops[1] - tops[0];
            const bool right = any && (breaks[b].stays ? below > 0 : below == 0);
            if (!right)
            {
                fprintf(stderr, "%s after %s%s: %lld below the top\n", texts[k], breaks[b].before,
                        breaks[b].option, (long long)below);
            }
            CHECK(right);
            session_close(&t);
        }
    }
    puts("PASS space before stays after a page break, a list's as a paragraph's");
    return true;
}

#endif
