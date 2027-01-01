/* A table built in Lua (doc.table, doc.row, doc.cell, doc.fr; LANGUAGE §8, §9) is the table
 * written in source: each pair below compiles through the shipped `litryn compile`, once with the
 * table in source and once with a \command returning it, and the two PDFs and the two facts files
 * must be the same bytes. Together the pairs write every option a table, row and cell take. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

#define CHECK(x) \
    do \
    { \
        if (!(x)) \
        { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
            return false; \
        } \
    } while (0)

static const char *litryn, *root, *work;

/* ctest runs the cases in shards (--shard K/M), each its own process writing in its own folder. A
 * case is one comparison, or a group of checks that read each other's files. */
static size_t shard, shards, cases; /* shard 0: every case. */
static bool grouped;                /* In a group, all of whose comparisons are this shard's. */

/* Whether the next case is this shard's. */
static bool mine(void)
{
    return grouped || !shard || cases++ % shards == shard - 1;
}

static bool group(bool (*checks)(void))
{
    if (!mine())
    {
        return true;
    }
    grouped = true;
    const bool ok = checks();
    grouped = false;
    return ok;
}

static const char preamble[] =
    "\\let(ink: (r: 32, g: 40, b: 52))\n"
    "\\let(hairline: (paint: ink, width: 0.5pt))\n"
    "\\let(dashes: (paint: ink, width: 0.5pt, dash: [3pt, 1pt]))\n"
    "\\let(ribbon: (paint: \\linear-gradient([ink, sand]), width: 1pt, dash: [4pt, 1pt, 1pt, "
    "1pt]))\n"
    "\\let(sand: (r: 230, g: 220, b: 190))\n"
    "\\style(table-head, font-weight: 700, stroke: (top: ink, bottom: hairline))\n"
    "\\style(rowish, font-size: 9pt, fill: ink)\n"
    "\\style(boxed, stroke: hairline)\n"
    "\\style(shaded, fill: sand, stroke: (bottom: ink))\n"
    "\\let(dawn: \\linear-gradient([sand, ink], angle: 90deg))\n"
    "\\style(for: \\list(kind: numbered), numbering: \"{n:I})\")\n"
    "\\style(for: \\list(kind: numbered, level: 3), numbering: \"{p}{n:a}\")\n"
    "\\style(for: \\list(kind: bulleted, level: 2), marker: \"+\")\n"
    "\\let(press: (c: 10%, m: 80%, y: 0%, k: 5%), lab: (l: 40, a: 20, b: -30))\n"
    "\\let(gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 80%, k: 10%)))\n"
    "\\let(pale-gold: \\tint(gold, amount: 40%))\n"
    "\\style(quoted, italic: true, start-indent: 12mm)\n"
    "\\style(toc, font-size: 9pt)\n"
    "\\style(note-mark, font-weight: 700)\n"
    "\\style(small-note, font-size: 8pt)\n"
    "\\style(plain-figure, for: \\figure, numbering: arabic)\n"
    "\\artwork(chart){\\rectangle(x: 0mm, y: 0mm, width: 20mm, height: 6mm, fill: ink)}\n"
    "\\artwork(photo){\\image(\"river.png\", width: 1mm)}\n"
    "\\artwork(patch, inputs: (tone: ink, size: 4mm)){\\rectangle(x: 0mm, y: 0mm, width: size, "
    "height: 3mm, fill: tone)}\n";

/* Text filling columns, so a table spanning them has prose on both sides. */
#define TEXT "TEXT"
/* A paragraph longer than a three-inch page. */
#define TEXT_WORDS \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more. " \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more. " \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more. " \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more. " \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more. " \
    "Words of prose to fill a short page and more. Words of prose to fill a short page and more."

typedef struct pair
{
    const char *name;
    const char *source; /* The table as written. */
    const char *lua;    /* The same table, as a Lua expression. */
    const char *before, *after, *paginate;
} pair;

static const pair pairs[] = {
    /* A row's and a cell's own box options over their styles' boxes, a gradient and a built-in
     * colour by name. */
    {"over-styles",
     "\\table{\n\\row(style: shaded, stroke: hairline){a | b}\n\\row{\\cell(style: shaded, fill: "
     "dawn, "
     "stroke: none){c} | \\cell(style: boxed, fill: black){d}}\n}",
     "doc.table{body = {doc.row{style = 'shaded', stroke = 'hairline', body = {'a', 'b'}}, "
     "doc.row{body = {doc.cell{style = 'shaded', fill = 'dawn', stroke = 'none', body = 'c'}, "
     "doc.cell{style = 'boxed', fill = 'black', body = 'd'}}}}}",
     NULL, NULL, NULL},
    /* A whole line by name, its dash and its gradient's stops with it. */
    {"named-lines",
     "\\table(stroke: ribbon, row-rule: dashes){\n\\row(stroke: dashes){a | b}\n"
     "\\row{\\cell(stroke: (top: ribbon)){c} | d}\n}",
     "doc.table{stroke = 'ribbon', row_rule = 'dashes', body = {doc.row{stroke = 'dashes', body = "
     "{'a', 'b'}}, doc.row{body = {doc.cell{stroke = {top = 'ribbon'}, body = 'c'}, 'd'}}}}",
     NULL, NULL, NULL},
    /* RGB colours written out wherever a paint stands, as records and by their digits: a fill,
     * every other row's fill, a line's paint, a whole line and an edge's line (LANGUAGE §9). */
    {"rgb",
     "\\table(fill: (r: 250, g: 245, b: 230), alternate-fill: (r: 230, g: 240, b: 250), stroke: "
     "(top: (r: 200, g: 0, b: 0), bottom: (paint: (r: 0, g: 90, b: 160), width: 1.5pt)), "
     "row-rule: (r: 120, g: 120, b: 120), column-rule: (paint: (r: 0, g: 128, b: 0), width: "
     "0.5pt)){\n\\row(stroke: (bottom: (r: 10, g: 20, b: 30))){a | b}\n\\row{\\cell(fill: (r: 255, "
     "g: 0, b: 255), stroke: (paint: (r: 0, g: 0, b: 0), width: 2pt)){c} | d}\n\\row{e | f}\n}",
     "doc.table{fill = {r = 250, g = 245, b = 230}, alternate_fill = {r = 230, g = 240, b = 250}, "
     "stroke = {top = {r = 200, g = 0, b = 0}, bottom = {paint = {r = 0, g = 90, b = 160}, width "
     "= 1.5 * pt}}, row_rule = '#787878', column_rule = {paint = {r = 0, g = "
     "128, b = 0}, width = 0.5 * pt}, body = {doc.row{stroke = {bottom = {r = 10, g = 20, b = "
     "30}}, body = {'a', 'b'}}, doc.row{body = {doc.cell{fill = {r = 255, g = 0, b = 255}, stroke "
     "= {paint = {r = 0, g = 0, b = 0}, width = 2 * pt}, body = 'c'}, 'd'}}, doc.row{body = {'e', "
     "'f'}}}}",
     NULL, NULL, NULL},
    /* A cell of two paragraphs, and one holding a block scope. */
    {"blocks",
     "\\table{\n\\row{\\cell{one\n\ntwo} | \\cell{\\block(composer: line, align: end){three}}}\n}",
     "doc.table{body = {doc.row{body = {doc.cell{body = 'one\\n\\ntwo'}, doc.cell{body = "
     "doc.block{composer = 'line', align = 'end', body = 'three'}}}}}}",
     NULL, NULL, NULL},
    {"booktabs",
     "\\table(tides, column-widths: [16mm, 1fr, 1fr], header-rows: 1, header-style: table-head){\n"
     "\\row{Time | Height | Note}\n"
     "\\row{06:12 | 2.4 m | High water}\n"
     "\\row(stroke: (bottom: ink)){\\cell(span: 2){Calm all morning} | 0.3 m}\n"
     "\\caption{Readings at the outer wall.}\n"
     "}",
     "doc.table{id = 'tides', column_widths = {16 * mm, doc.fr(1), doc.fr(1)}, header_rows = 1, "
     "header_style = 'table-head', body = {doc.row{body = {'Time', 'Height', 'Note'}}, "
     "doc.row{body = {'06:12', '2.4 m', 'High water'}}, doc.row{stroke = {bottom = 'ink'}, body = "
     "{doc.cell{span = 2, body = 'Calm all morning'}, '0.3 m'}}, doc.caption{body = 'Readings at "
     "the outer wall.'}}}",
     NULL, NULL, NULL},
    /* Its x and y nudge, its rules, caption and cells moved with it. */
    {"nudged",
     "\\table(x: 3mm, y: -1mm, row-rule: hairline){\n\\row{a | b}\n\\row{c | d}\n\\caption{Moved "
     "whole.}\n}",
     "doc.table{x = 3 * mm, y = -1 * mm, row_rule = 'hairline', body = {doc.row{body = {'a', "
     "'b'}}, doc.row{body = {'c', 'd'}}, doc.caption{body = 'Moved whole.'}}}",
     NULL, NULL, NULL},
    {"empty",
     "\\table{\n"
     "\\row{a | | c}\n"
     "\\row{ | e | }\n"
     "}",
     "doc.table{body = {doc.row{body = {'a', '', 'c'}}, doc.row{body = {'', 'e', ' '}}}}", NULL,
     NULL, NULL},
    {"fills",
     "\\table(fill: sand, stroke: ink, corner: 2pt, cell-inset: (top: 3pt, left: 6pt), "
     "alternate-fill: sand, row-rule: hairline, column-rule: (paint: ink, width: 0.25pt, dash: "
     "[2pt, 1pt])){\n"
     "\\row{a | b}\n"
     "\\row(fill: none){c | d}\n"
     "\\row(min-height: 20mm){e | f}\n"
     "}",
     "doc.table{fill = 'sand', stroke = 'ink', corner = 2 * pt, cell_inset = {top = 3 * pt, left = "
     "6 * pt}, alternate_fill = 'sand', row_rule = 'hairline', column_rule = {paint = 'ink', width "
     "= 0.25 * pt, dash = {2 * pt, 1 * pt}}, body = {doc.row{body = {'a', 'b'}}, doc.row{fill = "
     "'none', body = {'c', 'd'}}, doc.row{min_height = 20 * mm, body = {'e', 'f'}}}}",
     NULL, NULL, NULL},
    {"cells",
     "\\table(width: 80%, align: center, column-widths: [30%, 20mm, 1.5fr, 1fr]){\n"
     "\\row{\\cell(fill: sand, stroke: (top: ink, left: (paint: ink, width: 2pt)), inset: 5pt, "
     "vertical-align: bottom){one} | \\cell(corner: (top-left: 3pt), stroke: ink){two} | "
     "\\cell(row-span: 2, vertical-align: center){three} | four}\n"
     "\\row{\\cell(span: 2){wide} | five}\n"
     "}",
     "doc.table{width = doc.percent(80), align = 'center', column_widths = {doc.percent(30), 20 * "
     "mm, doc.fr(1.5), doc.fr(1)}, body = {doc.row{body = {doc.cell{fill = 'sand', stroke = {top = "
     "'ink', left = {paint = 'ink', width = 2 * pt}}, inset = 5 * pt, vertical_align = 'bottom', "
     "body = 'one'}, doc.cell{corner = {top_left = 3 * pt}, stroke = 'ink', body = 'two'}, "
     "doc.cell{row_span = 2, vertical_align = 'center', body = 'three'}, 'four'}}, doc.row{body = "
     "{doc.cell{span = 2, body = 'wide'}, 'five'}}}}",
     NULL, NULL, NULL},
    {"refs",
     "\\table(tides, start: 4){\n"
     "\\caption{Above the rows.}\n"
     "\\row{a | b}\n"
     "}",
     "doc.table{id = 'tides', start = 4, body = {doc.caption{body = 'Above the rows.'}, "
     "doc.row{body = {'a', 'b'}}}}",
     "\\contents(\\table, page-numbers: true)\n\nSee \\ref(tides) and \\ref(tides, show: number).",
     "After \\ref(tides, show: title).", NULL},
    {"numbering",
     "\\table(numbering: roman, style: boxed){\n"
     "\\row{a | b}\n"
     "\\caption{Roman.}\n"
     "}",
     "doc.table{numbering = 'roman', style = 'boxed', body = {doc.row{body = {'a', 'b'}}, "
     "doc.caption{body = 'Roman.'}}}",
     NULL, NULL, NULL},
    {"format",
     "\\table(numbering: \"Plate {n}\"){\n"
     "\\row{a | b}\n"
     "\\caption{Fmt.}\n"
     "}",
     "doc.table{numbering = 'Plate {n}', body = {doc.row{body = {'a', 'b'}}, doc.caption{body "
     "= 'Fmt.'}}}",
     NULL, NULL, NULL},
    {"styled",
     "\\table(header-rows: 1, header-style: table-head){\n"
     "\\row{h | \\cell{i}}\n"
     "\\row(style: rowish){a | \\cell(style: boxed){b}}\n"
     "\\row{\\cell{c} | d}\n"
     "}",
     "doc.table{header_rows = 1, header_style = 'table-head', body = {doc.row{body = {'h', "
     "doc.cell{body = 'i'}}}, doc.row{style = 'rowish', body = {'a', doc.cell{style = 'boxed', "
     "body = 'b'}}}, doc.row{body = {doc.cell{body = 'c'}, 'd'}}}}",
     NULL, NULL, NULL},
    {"turned",
     "\\table(column-widths: [12mm, 12mm, 1fr]){\n"
     "\\row(min-height: 24mm){\\cell(rotation: 90deg){North pier} | \\cell(rotation: "
     "270deg){Outer wall} | \\cell(rotation: 180deg){Upside}}\n"
     "\\row{a | b | c}\n"
     "}",
     "doc.table{column_widths = {12 * mm, 12 * mm, doc.fr(1)}, body = {doc.row{min_height = 24 "
     "* mm, body = {doc.cell{rotation = 90, body = 'North pier'}, doc.cell{rotation = 270, "
     "body = 'Outer wall'}, doc.cell{rotation = 180, body = 'Upside'}}}, doc.row{body = {'a', "
     "'b', 'c'}}}}",
     NULL, NULL, NULL},
    {"anchor",
     "\\table(t2, anchor: above){\n"
     "\\row{a | b}\n"
     "}",
     "doc.table{anchor = 'above', id = 't2', body = {doc.row{body = {'a', 'b'}}}}", NULL, NULL,
     NULL},
    {"markup",
     "\\table{\n"
     "\\row{\\strong{bold} text | \\emph{it} | \\link(\"https://example.org\"){link}}\n"
     "\\row{\\cell{\\list{\n"
     "\\item{one}\n"
     "\\item{two}\n"
     "}} | x | y}\n"
     "}",
     "doc.table{body = {doc.row{body = {doc.content{doc.strong{body = 'bold'}, ' text'}, "
     "doc.emph{body = 'it'}, doc.link{target = 'https://example.org', body = 'link'}}}, "
     "doc.row{body = {doc.cell{body = doc.list{body = {doc.item{body = 'one'}, doc.item{body = "
     "'two'}}}}, 'x', 'y'}}}}",
     NULL, NULL, NULL},
    {"spanall",
     "\\table(span: all, header-rows: 1){\n"
     "\\row{a | b}\n"
     "\\row{c | d}\n"
     "}",
     "doc.table{span = 'all', header_rows = 1, body = {doc.row{body = {'a', 'b'}}, "
     "doc.row{body = {'c', 'd'}}}}",
     "TEXT", "TEXT", "s, columns: 2, gutter: 6mm"},
    {"span2",
     "\\table(span: 2){\n"
     "\\row{a | b}\n"
     "}",
     "doc.table{span = 2, body = {doc.row{body = {'a', 'b'}}}}",
     "Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. "
     "Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. "
     "Words. Words. Words. Words. Words. Words.",
     "Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. "
     "Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. Words. "
     "Words. Words. Words. Words. Words. Words.",
     "s, columns: 3, gutter: 4mm"},
    {"edges",
     "\\table(width: 100mm, stroke: (top: (paint: ink, width: 2pt, dash: [3pt, 1pt], cap: "
     "round), bottom: none, left: (paint: ink, join: bevel, position: inside))){\n"
     "\\row{\\cell(corner: (top-left: 1pt, top-right: 2pt, bottom-right: 3pt, bottom-left: "
     "4pt), inset: (top: 1pt, right: 2pt, bottom: 3pt, left: 4pt), stroke: none){a} | b}\n"
     "}",
     "doc.table{width = 100 * mm, stroke = {top = {paint = 'ink', width = 2 * pt, dash = {3 * "
     "pt, 1 * pt}, cap = 'round'}, bottom = 'none', left = {paint = 'ink', join = 'bevel', "
     "position = 'inside'}}, body = {doc.row{body = {doc.cell{corner = {top_left = 1 * pt, "
     "top_right = 2 * pt, bottom_right = 3 * pt, bottom_left = 4 * pt}, inset = {top = 1 * pt, "
     "right = 2 * pt, bottom = 3 * pt, left = 4 * pt}, stroke = 'none', body = 'a'}, 'b'}}}}",
     NULL, NULL, NULL},
};

static bool write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(text, 1, strlen(text), f) == strlen(text) && !fclose(f));
    return true;
}

static bool read_file(const char *path, char **out, size_t *length)
{
    FILE *f = fopen(path, "rb");
    CHECK(f);
    CHECK(!fseek(f, 0, SEEK_END));
    const long size = ftell(f);
    CHECK(size >= 0 && !fseek(f, 0, SEEK_SET));
    *out = malloc((size_t)size + 1);
    CHECK(*out);
    *length = fread(*out, 1, (size_t)size, f);
    CHECK(*length == (size_t)size && !fclose(f));
    return true;
}

/* Compile work/name.litryn to work/name.ext; the exit status. */
static int compile(const char *name, const char *ext)
{
    char command[4096];
    snprintf(command, sizeof(command),
             "\"%s\" compile \"%s/%s.litryn\" -o \"%s/%s.%s\" --font-dir "
             "\"%s/dependencies/fonts/tinos\" "
             "--math-font \"%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf\" "
             "--evaluate >/dev/null 2>&1",
             litryn, work, name, work, name, ext, root, root);
    return litryn_platform_shell(command);
}

/* Compile work/name.litryn for its problems alone, written to work/name.err; the exit status. */
static int check_problems(const char *name)
{
    char command[4096];
    snprintf(command, sizeof(command),
             "\"%s\" compile \"%s/%s.litryn\" --check --font-dir \"%s/dependencies/fonts/tinos\" "
             "--evaluate >/dev/null 2>\"%s/%s.err\"",
             litryn, work, name, root, work, name);
    return litryn_platform_shell(command);
}

static bool same_file(const char *a, const char *b)
{
    char path[1024];
    char *x = NULL, *y = NULL;
    size_t m = 0, n = 0;
    snprintf(path, sizeof(path), "%s/%s", work, a);
    CHECK(read_file(path, &x, &m));
    snprintf(path, sizeof(path), "%s/%s", work, b);
    const bool read = read_file(path, &y, &n);
    const bool same = read && m == n && !memcmp(x, y, m);
    free(x);
    free(y);
    return same;
}

/* One document of a pair: the preamble, a command `gen` returning `lua` (or a placeholder), and a
 * paginate holding `before`, `body` and `after`. */
/* Declarations a test adds after the preamble, none unless set. */
static const char *declarations = "";

static bool document(const char *name, const char *lua, const char *before, const char *body,
                     const char *after, const char *paginate, int expected)
{
    static char filler[2048], text[1 << 16];
    if (!filler[0])
    {
        for (size_t i = 0; i < 30; ++i)
        {
            strcat(filler, "Some words of prose to fill the column. ");
        }
    }
    const int n = snprintf(text, sizeof(text),
                           "%s%s\\command(gen, returns: blocks){ return %s }\n"
                           "\\command(forwarding, takes: inline, returns: blocks){ return %s }\n"
                           "\\command(holding, takes: blocks, returns: blocks){ return %s }\n"
                           "\\command(gen-inline){ return %s }\n"
                           "\\command(forward-inline, takes: inline){ return %s }\n"
                           "\\paginate(%s){\n%s\n\n%s\n\n%s\n}\n",
                           preamble, declarations, lua, lua, lua, lua, lua, paginate,
                           strcmp(before, TEXT) ? before : filler, body,
                           strcmp(after, TEXT) ? after : filler);
    CHECK(n > 0 && (size_t)n < sizeof(text));
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.litryn", work, name);
    CHECK(write_text(path, text));
    const int pdf = compile(name, "pdf"), facts = compile(name, "ltf");
    if (pdf != expected || facts != expected)
    {
        fprintf(stderr, "%s: exit %d and %d, expected %d\n", name, pdf, facts, expected);
    }
    CHECK(pdf == expected && facts == expected);
    return true;
}

static bool compare(const char *name, const char *source_body, const char *lua_body,
                    const char *lua, const char *before, const char *after, const char *paginate,
                    int expected)
{
    if (!mine())
    {
        return true;
    }
    char s[256], l[256], a[300], b[300];
    snprintf(s, sizeof(s), "generated-table-%s-source", name);
    snprintf(l, sizeof(l), "generated-table-%s-lua", name);
    CHECK(document(s, "doc.text('unused')", before, source_body, after, paginate, expected));
    CHECK(document(l, lua, before, lua_body, after, paginate, expected));
    if (expected)
    {
        return true; /* Refused alike; neither writes output. */
    }
    for (size_t k = 0; k < 2; ++k)
    {
        snprintf(a, sizeof(a), "%s.%s", s, k ? "ltf" : "pdf");
        snprintf(b, sizeof(b), "%s.%s", l, k ? "ltf" : "pdf");
        if (!same_file(a, b))
        {
            fprintf(stderr, "%s: the %s differ\n", name, k ? "facts" : "PDFs");
            return false;
        }
    }
    printf("PASS %s: PDF and facts byte-identical\n", name);
    return true;
}

/* A table broken across three pages, its header and footer rows repeated on each. */
static bool long_table(void)
{
    static char source[1 << 14], lua[1 << 15];
    size_t s = (size_t)snprintf(source, sizeof(source),
                                "\\table(header-rows: 1, footer-rows: 1){\n\\row{Head | Two}\n");
    size_t l = (size_t)snprintf(lua, sizeof(lua),
                                "doc.table{header_rows = 1, footer_rows = 1, body = {doc.row{body "
                                "= {'Head', 'Two'}}, ");
    for (int i = 0; i < 60; ++i)
    {
        char words[16] = "";
        for (int k = 0; k < i % 5; ++k)
        {
            strcat(words, "x ");
        }
        s += (size_t)snprintf(source + s, sizeof(source) - s, "\\row{r%d | %sy}\n", i, words);
        l += (size_t)snprintf(lua + l, sizeof(lua) - l, "doc.row{body = {'r%d', '%sy'}}, ", i,
                              words);
    }
    snprintf(source + s, sizeof(source) - s, "\\row{Foot | End}\n}");
    snprintf(lua + l, sizeof(lua) - l, "doc.row{body = {'Foot', 'End'}}}}");
    return compare("long", source, "\\gen", lua, "Before.", "After.", "s", 0);
}

/* Tables of any number of columns (LANGUAGE §8): one of 300 columns, a cell of its first row
 * spanning 70 of them, and one whose first cell spans its 300 rows. */
static bool wide_tables(void)
{
    static char source[1 << 14];
    size_t s =
        (size_t)snprintf(source, sizeof(source),
                         "\\table(cell-inset: 0pt, style: tiny){\n\\row{\\cell(span: 70){W}");
    for (int k = 70; k < 300; ++k)
    {
        s += (size_t)snprintf(source + s, sizeof(source) - s, " | %s", k % 10 ? "" : "x");
    }
    s += (size_t)snprintf(source + s, sizeof(source) - s, "}\n\\row{");
    for (int k = 0; k < 300; ++k)
    {
        s += (size_t)snprintf(source + s, sizeof(source) - s, "%sc", k ? " | " : "");
    }
    s += (size_t)snprintf(source + s, sizeof(source) - s,
                          "}\n}\n\n\\table(cell-inset: 0pt, style: tiny){\n\\row{\\cell(row-span: "
                          "300){R} | b}\n");
    for (int k = 1; k < 300; ++k)
    {
        s += (size_t)snprintf(source + s, sizeof(source) - s, "\\row{c}\n");
    }
    s += (size_t)snprintf(source + s, sizeof(source) - s, "}");
    CHECK(s < sizeof(source));
    declarations = "\\style(tiny, font-size: 2pt, leading: 2.4pt)\n";
    const bool same = compare(
        "wide", source, "\\gen",
        "(function() local first, second, rows = {doc.cell{span = 70, body = 'W'}}, {}, "
        "{doc.row{body = {doc.cell{row_span = 300, body = 'R'}, 'b'}}} for k = 70, 299 do "
        "first[#first + 1] = k % 10 == 0 and 'x' or '' end for k = 1, 300 do second[k] = 'c' end "
        "for k = 2, 300 do rows[k] = doc.row{body = {'c'}} end return doc.content{"
        "doc.table{cell_inset = 0 * pt, style = 'tiny', body = {doc.row{body = first}, "
        "doc.row{body = "
        "second}}}, doc.table{cell_inset = 0 * pt, style = 'tiny', body = rows}} end)()",
        "Before.", "After.", "s, size: a3", 0);
    declarations = "";
    return same;
}

/* Generated captions sit as their twins in source do (LANGUAGE §8): one line by its figure's or
 * table's `align`, two lines as a paragraph, and one whose `for: \caption` style gives an `align`
 * by that. Control: a generated figure of another `align` sets its caption elsewhere. */
static bool generated_captions(void)
{
    static const char figures[] =
        "\\figure(align: end){\\group(width: 20mm, height: 6mm){\\chart}\n\\caption{Ebb.}}\n\n"
        "\\figure{\\caption{Above it.}\n\\group(width: 20mm, height: 6mm){\\chart}}\n\n"
        "\\figure{\\group(width: 20mm, height: 6mm){\\chart}\n\\caption{" TEXT_WORDS "}}\n\n"
        "\\table(align: start, width: 60mm){\\row{a | b}\n\\caption{Flood.}}";
#define CAPTIONED(first) \
    "doc.content{doc.figure{align = '" first "', body = {doc.group{width = 20 * mm, height = 6 " \
    "* mm, body = doc.place{'chart'}}, doc.caption{body = 'Ebb.'}}}, doc.figure{body = " \
    "{doc.caption{body = 'Above it.'}, doc.group{width = 20 * mm, height = 6 * mm, body = " \
    "doc.place{'chart'}}}}, doc.figure{body = {doc.group{width = 20 * mm, height = 6 * mm, body " \
    "= doc.place{'chart'}}, doc.caption{body = '" TEXT_WORDS "'}}}, doc.table{align = 'start', " \
    "width = 60 * mm, body = {doc.row{body = {'a', 'b'}}, doc.caption{body = 'Flood.'}}}}"

    CHECK(compare("captions", figures, "\\gen", CAPTIONED("end"), "Before.", "After.", "s", 0));
    CHECK(document("generated-table-captions-start", CAPTIONED("start"), "Before.", "\\gen",
                   "After.", "s", 0));
    CHECK(!same_file("generated-table-captions-source.pdf", "generated-table-captions-start.pdf"));
    declarations = "\\style(flush, for: \\caption, align: end)\n";
    const bool styled =
        compare("captions-styled", figures, "\\gen", CAPTIONED("end"), "Before.", "After.", "s", 0);
    declarations = "";
    CHECK(styled);
    CHECK(!same_file("generated-table-captions-source.pdf",
                     "generated-table-captions-styled-source.pdf"));
#undef CAPTIONED
    return true;
}

/* A line record writing no paint is the default line's black (LANGUAGE §5): on a frame, a block
 * and a table, its edges, a row's rule and a named line, in source and in Lua, as the same record
 * written with `paint: black`. Control: with `paint: none` the pages differ. */
static bool paintless_lines(void)
{
#define LINED(paint) \
    "\\let(bold: (" paint "width: 2pt))\n\\page(q, width: 60mm, height: 40mm){\\frame(f, x: 5mm, " \
    "y: 5mm, width: 40mm, height: 20mm, stroke: (" paint "width: 2pt)){Words.}}\n"
#define RULED(paint) \
    "\\block(stroke: (" paint "width: 3pt)){Boxed.}\n\n\\table(stroke: (top: (" paint \
    "width: 2pt), bottom: bold), row-rule: (" paint "dash: 2pt)){\n\\row{a | b}\n" \
    "\\row{\\cell(stroke: (" paint "width: 2pt)){c} | d}\n}"

    declarations = LINED("");
    const bool drawn =
        compare("paintless", RULED(""), "\\block(stroke: (width: 3pt)){Boxed.}\n\n\\gen",
                "doc.table{stroke = {top = {width = 2 * pt}, bottom = 'bold'}, row_rule = {dash = "
                "2 * pt}, body = {doc.row{body = {'a', 'b'}}, doc.row{body = {doc.cell{stroke = "
                "{width = 2 * pt}, body = 'c'}, 'd'}}}}",
                "Before.", "After.", "s", 0);
    declarations = LINED("paint: black, ");
    const bool black = document("generated-table-paintless-black", "doc.text('unused')", "Before.",
                                RULED("paint: black, "), "After.", "s", 0);
    declarations = LINED("paint: none, ");
    const bool none = document("generated-table-paintless-none", "doc.text('unused')", "Before.",
                               RULED("paint: none, "), "After.", "s", 0);
    declarations = "";
    CHECK(drawn && black && none);
    CHECK(same_file("generated-table-paintless-source.pdf", "generated-table-paintless-black.pdf"));
    CHECK(!same_file("generated-table-paintless-source.pdf", "generated-table-paintless-none.pdf"));
#undef LINED
#undef RULED
    return true;
}

/* Names and counts have no ceiling in Lua either (DEVELOPMENT "No artificial limits"): a library
 * of a 90-byte qualifier whose Lua names its own 100-byte style, colour and artwork, an artwork
 * placed with 80 inputs, and a table of 300 columns each given its width, built in Lua, print as
 * the same document written in source; a control naming another colour differs. */
static bool unbounded_lua(void)
{
    char qualifier[91], style[101], colour[101], art[101];
    memset(qualifier, 'q', 90);
    qualifier[90] = 0;
    memset(style, 's', 100);
    style[100] = 0;
    memset(colour, 'c', 100);
    colour[100] = 0;
    memset(art, 'a', 100);
    art[100] = 0;
    static char inputs[2048], given_source[2048], given_lua[2048];
    size_t i = 0, gs = 0, gl = 0;
    for (int k = 0; k < 80; ++k)
    {
        i += (size_t)snprintf(inputs + i, sizeof(inputs) - i, "%sw%d: %dmm", k ? ", " : "", k,
                              k % 7 + 1);
        gs += (size_t)snprintf(given_source + gs, sizeof(given_source) - gs, ", w%d: %dmm", k,
                               k % 5 + 2);
        gl += (size_t)snprintf(given_lua + gl, sizeof(given_lua) - gl, ", w%d = %d * mm", k,
                               k % 5 + 2);
    }
    CHECK(i < sizeof(inputs) && gs < sizeof(given_source) && gl < sizeof(given_lua));
    static char library[1 << 14];
    CHECK(snprintf(library, sizeof(library),
                   "\\let(%s: (r: 200, g: 0, b: 0))\n"
                   "\\style(%s, font-weight: 700)\n"
                   "\\artwork(%s, inputs: (%s)){\\rectangle(x: 0mm, y: 0mm, width: w79, height: "
                   "w3, fill: %s)}\n"
                   "\\command(mark){ return doc.content{doc.color{color = '%s', body = 'a'}, ' ', "
                   "doc.format{style = '%s', body = 'b'}} }\n"
                   "\\command(stamp, returns: visual){ return doc.place{'%s', x = 5 * mm%s} }\n",
                   colour, style, art, inputs, colour, colour, style, art,
                   given_lua) < (int)sizeof(library));
    char path[1024];
    snprintf(path, sizeof(path), "%s/house-long.litryn", work);
    CHECK(write_text(path, library));
    static char widths_source[4096], widths_lua[4096], cells[4096], cells_lua[4096];
    size_t ws = 0, wl = 0, cs = 0, cl = 0;
    for (int k = 0; k < 300; ++k)
    {
        ws += (size_t)snprintf(widths_source + ws, sizeof(widths_source) - ws, "%s%s",
                               k ? ", " : "", k % 2 ? "1fr" : "2pt");
        wl += (size_t)snprintf(widths_lua + wl, sizeof(widths_lua) - wl, "%s%s", k ? ", " : "",
                               k % 2 ? "doc.fr(1)" : "2 * pt");
        cs += (size_t)snprintf(cells + cs, sizeof(cells) - cs, "%sc", k ? " | " : "");
        cl += (size_t)snprintf(cells_lua + cl, sizeof(cells_lua) - cl, "%s'c'", k ? ", " : "");
    }
    CHECK(ws < sizeof(widths_source) && wl < sizeof(widths_lua) && cs < sizeof(cells) &&
          cl < sizeof(cells_lua));
    static const char *const names[] = {"unbounded-lua-source", "unbounded-lua-lua",
                                        "unbounded-lua-control"};
    for (size_t d = 0; d < 3; ++d)
    {
        static char body[1 << 15], text[1 << 16];
        if (d == 1)
        {
            snprintf(body, sizeof(body),
                     "\\%s.mark\n\n\\wide\n}\n\\page(p, width: 4in, height: 4in){\n  "
                     "\\%s.stamp",
                     qualifier, qualifier);
        }
        else
        {
            char named[256] = "ink"; /* The control's colour, the document's own. */
            if (!d)
            {
                snprintf(named, sizeof(named), "%s.%s", qualifier, colour);
            }
            snprintf(body, sizeof(body),
                     "\\color(%s){a} \\format(%s.%s){b}\n\n\\table(cell-inset: 0pt, style: "
                     "tiny, column-widths: [%s]){\n\\row{%s}\n}\n}\n\\page(p, width: 4in, "
                     "height: 4in){\n  \\group{\\%s.%s(x: 5mm%s)}",
                     named, qualifier, style, widths_source, cells, qualifier, art, given_source);
        }
        CHECK(snprintf(text, sizeof(text),
                       "\\use(%s, file: \"house-long.litryn\")\n"
                       "\\let(ink: (r: 0, g: 0, b: 0))\n"
                       "\\style(tiny, font-size: 2pt, leading: 2.4pt)\n"
                       "\\command(wide, returns: blocks){ return doc.table{cell_inset = 0 * pt, "
                       "style = 'tiny', column_widths = {%s}, body = {doc.row{body = {%s}}}} }\n"
                       "\\paginate(s, size: a3){\n%s\n}\n",
                       qualifier, widths_lua, cells_lua, body) < (int)sizeof(text));
        snprintf(path, sizeof(path), "%s/%s.litryn", work, names[d]);
        CHECK(write_text(path, text));
        if (compile(names[d], "pdf") != 0)
        {
            fprintf(stderr, "%s does not compile\n", names[d]);
            return false;
        }
    }
    CHECK(same_file("unbounded-lua-source.pdf", "unbounded-lua-lua.pdf"));
    CHECK(!same_file("unbounded-lua-source.pdf", "unbounded-lua-control.pdf"));
    puts("PASS Lua names a library's own long names and builds 80 inputs and 300 column widths "
         "as source writes them");
    return true;
}

/* Written and generated tables in one story, in both orders: numbers, references and the state
 * a table's rows are built in carry across. */
static bool mixed_tables(void)
{
    static const char w1[] = "\\table(m1){\n\\row{a | b}\n\\caption{Written.}\n}";
    static const char w2[] = "\\table(m2){\n\\row{c | d}\n\\caption{Generated.}\n}";
    static const char w3[] = "\\table(m3, header-rows: 1, header-style: table-head){\n\\row{e | "
                             "f}\n\\row{g | h}\n\\caption{Written again.}\n}";
    char source[1024], lua_body[1024];
    snprintf(source, sizeof(source), "%s\n\n%s\n\n%s", w1, w2, w3);
    snprintf(lua_body, sizeof(lua_body), "%s\n\n\\gen\n\n%s", w1, w3);
    CHECK(compare("mixed", source, lua_body,
                  "doc.table{id = 'm2', body = {doc.row{body = {'c', 'd'}}, doc.caption{body = "
                  "'Generated.'}}}",
                  "", "See \\ref(m1), \\ref(m2), \\ref(m3).", "s", 0));
    snprintf(source, sizeof(source), "%s\n\n%s\n\n%s", w3, w1, w2);
    snprintf(lua_body, sizeof(lua_body), "\\gen\n\n%s\n\n%s", w1, w2);
    return compare("mixed-first", source, lua_body,
                   "doc.table{id = 'm3', header_rows = 1, header_style = 'table-head', body = "
                   "{doc.row{body = {'e', 'f'}}, doc.row{body = {'g', 'h'}}, doc.caption{body = "
                   "'Written again.'}}}",
                   "", "See \\ref(m1), \\ref(m3).", "s", 0);
}

/* Colour and list inputs (LANGUAGE §12 "Inputs") print as source naming the same colours: a
 * `\let` CMYK colour, a spot, an RGB colour written out and a built-in, in the document and through
 * a library whose Lua names its own colour of the same name beside the caller's. */
static bool colour_inputs(void)
{
    static const char library[] =
        "\\let(ink: (r: 200, g: 0, b: 0))\n"
        "\\command(swatch, inputs: (tone: color, dash: list)){\n"
        "  return doc.content{doc.color{color = tone, body = 'a'}, ' ', doc.color{color = 'ink', "
        "body = doc.show(dash[1])}}\n"
        "}\n";

    static const struct
    {
        const char *name, *body;
        int compare; /* 0: the reference; 1: equal to it; -1: differs from it (a control). */
    } documents[] = {
        {"colour-inputs-source",
         "\\color(press){a} \\color(gold){b} \\color(sand){c} \\color(registration){d}\n\n"
         "\\color(ink){a} \\color(house.ink){1pt}",
         0},
        {"colour-inputs-lua",
         "\\tinted(tone: press){a} \\tinted(tone: gold){b} \\tinted(tone: (r: 230, g: 220, b: "
         "190)){c} \\tinted(tone: registration){d}\n\n\\house.swatch(tone: ink, dash: [1pt])",
         1},
        {"colour-inputs-swapped",
         "\\color(press){a} \\color(gold){b} \\color(sand){c} \\color(registration){d}\n\n"
         "\\color(house.ink){a} \\color(ink){1pt}",
         -1},
    };

    char path[1024];
    snprintf(path, sizeof(path), "%s/house-inputs.litryn", work);
    CHECK(write_text(path, library));
    for (size_t i = 0; i < sizeof(documents) / sizeof(documents[0]); ++i)
    {
        static char text[1 << 14];
        CHECK(snprintf(text, sizeof(text),
                       "%s\\use(house, file: \"house-inputs.litryn\")\n"
                       "\\command(tinted, inputs: (tone: color), takes: inline){ doc.color{color "
                       "= tone, body = doc.forward(body)} }\n"
                       "\\paginate(s){\n%s\n}\n",
                       preamble, documents[i].body) > 0);
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        CHECK(compile(documents[i].name, "pdf") == 0);
        if (documents[i].compare)
        {
            char a[256], b[256];
            snprintf(a, sizeof(a), "%s.pdf", documents[0].name);
            snprintf(b, sizeof(b), "%s.pdf", documents[i].name);
            if (same_file(a, b) != (documents[i].compare > 0))
            {
                fprintf(stderr, "%s: the PDFs %s\n", documents[i].name,
                        documents[i].compare > 0 ? "differ" : "agree");
                return false;
            }
        }
    }
    puts("PASS colour inputs print as the colours source names, a library's beside the caller's");
    return true;
}

/* A library's outlines (LANGUAGE §12 "Names"): drawn, joining a boolean, clipping a group,
 * shaping a frame and carrying text along it by `house.name`, each prints as the document's own
 * outline of the same declaration does, and a swapped pair (a control) does not. */
static bool library_outlines(void)
{
    static const char outlines[] =
        "\\let(lens: \\ellipse(width: 20mm, height: 12mm),\n"
        "  card: \\rectangle(width: 18mm, height: 14mm, corner: 3mm),\n"
        "  leaf: \\intersect{\n"
        "    \\ellipse(width: 16mm, height: 16mm)\n"
        "    \\ellipse(x: 8mm, width: 16mm, height: 16mm)\n"
        "  },\n"
        "  star: \\path{\\move(x: 0mm, y: -6mm) \\to(x: 5mm, y: 6mm) \\to(x: -5mm, y: 6mm) "
        "\\close})\n";
    /* %1$s names lens, %2$s card, %3$s leaf and %4$s star. */
    static const char *const page[] = {
        "\\page(p, size: a6){\n  \\",
        "(x: 10mm, y: 10mm, fill: (r: 200, g: 0, b: 0))\n  \\",
        "(x: 40mm, y: 10mm, fill: (r: 0, g: 0, b: 200), stroke: (paint: black, width: 1pt, "
        "position: inside))\n  \\",
        "(x: 10mm, y: 40mm, fill: (r: 0, g: 120, b: 0), stroke: (paint: black, width: 1pt, "
        "position: outside))\n  \\",
        "(x: 60mm, y: 50mm, fill: black)\n  \\union(x: 10mm, y: 70mm, fill: (r: 90, g: 90, b: "
        "90)){\n    \\",
        "\n    \\",
        "(x: 10mm)\n  }\n  \\group(x: 40mm, y: 70mm, clip: ",
        "){\n    \\rectangle(x: 0mm, y: 0mm, width: 30mm, height: 30mm, fill: (r: 200, g: 100, b: "
        "0))\n  }\n  \\frame(f, x: 10mm, y: 110mm, shape: ",
        "){x}\n  \\frame(g, x: 30mm, y: 140mm, along: ",
        "){Al}\n}\n"};
    /* Which name each gap of `page` writes: 0 lens, 1 card, 2 leaf, 3 star. */
    static const unsigned gaps[] = {0, 1, 2, 3, 0, 1, 2, 0, 3};

    static const struct
    {
        const char *name, *prefix;
        bool library, swapped;
    } documents[] = {
        {"outlines-own", "", false, false},
        {"outlines-library", "house.", true, false},
        {"outlines-swapped", "house.", true, true},
    };

    static const char *const names[] = {"lens", "card", "leaf", "star"};
    char path[1024];
    snprintf(path, sizeof(path), "%s/house-outlines.litryn", work);
    CHECK(write_text(path, outlines));
    for (size_t i = 0; i < sizeof(documents) / sizeof(documents[0]); ++i)
    {
        static char text[1 << 13];
        size_t used = (size_t)snprintf(
            text, sizeof(text), "%s",
            documents[i].library ? "\\use(house, file: \"house-outlines.litryn\")\n" : outlines);
        for (size_t k = 0; k < sizeof(page) / sizeof(page[0]); ++k)
        {
            CHECK(used < sizeof(text));
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%s", page[k]);
            if (k < sizeof(gaps) / sizeof(gaps[0]))
            {
                /* The control draws the card where the lens stands, and the lens there. */
                const unsigned g = documents[i].swapped && gaps[k] < 2 ? 1u - gaps[k] : gaps[k];
                used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%s",
                                         documents[i].prefix, names[g]);
            }
        }
        CHECK(used < sizeof(text));
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        CHECK(compile(documents[i].name, "pdf") == 0);
    }
    CHECK(same_file("outlines-own.pdf", "outlines-library.pdf"));
    CHECK(!same_file("outlines-own.pdf", "outlines-swapped.pdf"));
    puts("PASS a library's outlines print as the document's own of the same declarations");
    return true;
}

/* An artwork's colour and paint inputs (LANGUAGE §3) print as the artwork written with the
 * values each use gives (a rectangle's, a drawn outline's, a line's and a path's fill and stroke):
 * a CMYK name, a spot, RGB records and a gradient, on a designed page and through a decoration's
 * call; a control swapping two uses' colours differs. */
static bool artwork_paint_inputs(void)
{
    static const char values[] =
        "\\let(sand: (r: 200, g: 180, b: 150), rust: (c: 0%, m: 60%, y: 80%, k: 20%),\n"
        "  gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 90%, k: 10%)),\n"
        "  badge: \\ellipse(width: 8mm, height: 8mm))\n";
    /* %1$s the use's fill, %2$s its stroke paint, then its x. */
    static const char drawn[] =
        "  \\rectangle(x: 0mm, y: 0mm, width: 12mm, height: 12mm, fill: %s, stroke: %s)\n"
        "  \\line(x: 0mm, y: 16mm, to: (x: 30mm, y: 0mm), stroke: %s)\n"
        "  \\badge(x: 14mm, y: 0mm, fill: %s, stroke: (paint: %s, width: 2pt))\n"
        "  \\path(x: 0mm, y: 20mm, stroke: %s){\\move(x: 0mm, y: 0mm) \\to(x: 10mm, y: 5mm)}\n";

    static const struct
    {
        const char *name;
        bool inputs, swapped;
    } documents[] = {
        {"paint-inputs", true, false},
        {"paint-literal", false, false},
        {"paint-swapped", false, true},
    };

    /* Each use's fill, stroke and the line's stroke (the fill input), and where it stands. */
    static const char *const fills[] = {"sand", "rust", "gold", "(r: 0, g: 90, b: 160)"};
    static const char *const strokes[] = {"black", "(r: 0, g: 90, b: 160)", "rust", "gold"};
    for (size_t i = 0; i < sizeof(documents) / sizeof(documents[0]); ++i)
    {
        static char text[1 << 13];
        size_t used = (size_t)snprintf(text, sizeof(text), "%s", values);
        if (documents[i].inputs)
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "\\artwork(tag, inputs: (tone: sand, edge: color)){\n");
            used += (size_t)snprintf(text + used, sizeof(text) - used, drawn, "tone", "edge",
                                     "tone", "tone", "edge", "edge");
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "}\n\\artwork(band, inputs: (tone: paint)){\n  \\rectangle("
                                     "x: 10mm, y: 120mm, width: 40mm, height: 6mm, fill: tone)\n"
                                     "}\n\\page(p, size: a6){\n");
            for (size_t k = 0; k < 4; ++k)
            {
                /* The first use leaves its fill at the default. */
                used += (size_t)snprintf(text + used, sizeof(text) - used,
                                         "  \\tag(x: %zumm, y: 20mm, %s%s%sedge: %s)\n",
                                         10 + 22 * (k % 2), k ? "tone: " : "", k ? fills[k] : "",
                                         k ? ", " : "", strokes[k]);
            }
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "}\n\\paginate(r, size: a6, decorations: [\\band(tone: "
                                     "\\linear-gradient([sand, white]))]){Text.}\n");
        }
        else
        {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "\\page(p, size: a6){\n");
            for (size_t k = 0; k < 4; ++k)
            {
                const size_t f = documents[i].swapped && k < 2 ? 1 - k : k;
                used += (size_t)snprintf(text + used, sizeof(text) - used,
                                         "\\group(x: %zumm, y: 20mm){\n", 10 + 22 * (k % 2));
                used += (size_t)snprintf(text + used, sizeof(text) - used, drawn, fills[f],
                                         strokes[k], fills[f], fills[f], strokes[k], strokes[k]);
                used += (size_t)snprintf(text + used, sizeof(text) - used, "}\n");
            }
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "}\n\\artwork(band){\n  \\rectangle(x: 10mm, y: 120mm, width: "
                                     "40mm, height: 6mm, fill: \\linear-gradient([sand, "
                                     "white]))\n}\n\\paginate(r, size: a6, "
                                     "decorations: [band]){Text.}\n");
        }
        CHECK(used < sizeof(text));
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        CHECK(compile(documents[i].name, "pdf") == 0);
    }
    CHECK(same_file("paint-inputs.pdf", "paint-literal.pdf"));
    CHECK(!same_file("paint-inputs.pdf", "paint-swapped.pdf"));
    puts("PASS an artwork's colour and paint inputs print as the values each use gives");
    return true;
}

/* Lua-valued calls in options (LANGUAGE §9): a margin, a frame's place and size and a number
 * computed by Lua, one with a root helper, print as the values written out; another differs. */
static bool lua_valued_options(void)
{
    static const char commands[] =
        "\\lua{ function share(count) return (90 - (count - 1) * 4) / count end }\n"
        "\\command(inset, inputs: (steps: 1), subject: steps, returns: length){ 10 * mm + steps * "
        "2 * mm }\n"
        "\\command(column, inputs: (count: 2), subject: count, returns: length){ share(count) * mm "
        "}\n"
        "\\command(half, returns: number){ 1 / 2 }\n"
        "\\command(turn, inputs: (a: 0deg), subject: a, returns: angle){ a * 2 }\n"
        "\\command(shade, returns: percentage){ doc.percent(80) }\n";
    /* %s the frame's x, its width and height factor, the group's rotation and opacity, and the
     * margin. */
    static const char body[] =
        "\\story(t, through: [f]){A frame whose measure Lua computes.}\n"
        "\\page(p, size: a6){\\group(x: 0mm, y: 0mm, rotation: %s, opacity: %s){"
        "\\frame(f, x: %s, y: 20mm, width: %s, height: %s * 60mm)}}\n"
        "\\paginate(r, size: a6, margin: %s){Text in a computed margin.}\n";

    static const struct
    {
        const char *name, *rotation, *opacity, *x, *width, *height, *margin;
        bool lua;
    } documents[] = {
        {"lua-options", "\\turn(2deg)", "\\shade", "\\inset(3)", "\\column(2)", "\\half",
         "\\inset(1)", true},
        {"lua-options-literal", "4deg", "80%", "16mm", "43mm", "0.5", "12mm", false},
        {"lua-options-changed", "4deg", "80%", "16mm", "43mm", "0.5", "13mm", false},
        {"lua-options-turned", "5deg", "80%", "16mm", "43mm", "0.5", "12mm", false},
        {"lua-options-shaded", "4deg", "81%", "16mm", "43mm", "0.5", "12mm", false},
    };

    for (size_t i = 0; i < sizeof(documents) / sizeof(*documents); ++i)
    {
        char text[2048], path[1024];
        const int used = snprintf(text, sizeof(text), "%s", documents[i].lua ? commands : "");
        CHECK(used >= 0 && snprintf(text + used, sizeof(text) - (size_t)used, body,
                                    documents[i].rotation, documents[i].opacity, documents[i].x,
                                    documents[i].width, documents[i].height,
                                    documents[i].margin) < (int)(sizeof(text) - (size_t)used));
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        CHECK(compile(documents[i].name, "pdf") == 0);
    }
    CHECK(same_file("lua-options.pdf", "lua-options-literal.pdf"));
    CHECK(!same_file("lua-options.pdf", "lua-options-changed.pdf"));
    CHECK(!same_file("lua-options.pdf", "lua-options-turned.pdf"));
    CHECK(!same_file("lua-options.pdf", "lua-options-shaded.pdf"));
    puts("PASS Lua-valued options (lengths, a number, an angle, a percentage) print as the values "
         "written out");
    return true;
}

/* Lua results of every other kind (LANGUAGE §9 "Results"): a colour, a paint, a list, a string, a
 * word and a Boolean from Lua stand in a colour or paint field, a `\\let` and an artwork's inputs
 * as the values written out there do, PDF byte-identical; a list written out by Lua, a result of
 * another kind than declared and a failing script are refused at the call. */
static bool lua_value_results(void)
{
    static const char shared[] =
        "\\let(rust: (r: 180, g: 80, b: 40), sea: (r: 30, g: 90, b: 140), beat: [2pt, 1pt], "
        "tide: \\linear-gradient([rust, sea]))\n"
        "\\artwork(tag, inputs: (words: \"Tag\", cap: \\choice([butt, round]), shown: false, tone: "
        "black, marks: [1pt, 1pt])){\n"
        "  \\line(x: 0mm, y: 0mm, to: (x: 20mm, y: 0mm), stroke: (paint: tone, width: 3pt, cap: "
        "cap, dash: marks))\n"
        "  \\rectangle(x: 0mm, y: 4mm, width: 20mm, height: 6mm, fill: tone)\n"
        "  \\frame(x: 0mm, y: 12mm, width: 30mm, height: 10mm){\\words}\n"
        "}\n";
    static const char commands[] =
        "\\command(ink, inputs: (deep: false), subject: deep, returns: color){ deep and 'sea' or "
        "{r = 20, g = 30, b = 50} }\n"
        "\\command(wash, returns: paint){ 'tide' }\n"
        "\\command(pattern, returns: list){ 'beat' }\n"
        "\\command(legend, inputs: (n: 2), subject: n, returns: string){ 'Port ' .. n }\n"
        "\\command(side, returns: symbol){ 'round' }\n"
        "\\command(flag, returns: boolean){ true }\n";
    /* %s the first fill, the second, the stroke's paint, the third fill, and the tag's words, cap,
     * flag, tone and marks. */
    static const char body[] =
        "\\page(p, size: a6){\n"
        "  \\rectangle(x: 10mm, y: 10mm, width: 20mm, height: 10mm, fill: %s)\n"
        "  \\rectangle(x: 10mm, y: 25mm, width: 20mm, height: 10mm, fill: %s, stroke: (paint: %s, "
        "width: 2pt, dash: beat))\n"
        "  \\rectangle(x: 10mm, y: 40mm, width: 20mm, height: 10mm, fill: %s)\n"
        "  \\tag(x: 40mm, y: 10mm, words: %s, cap: %s, shown: %s, tone: %s, marks: %s)\n"
        "}\n";

    static const struct
    {
        const char *name, *first, *second, *paint, *third, *label, *cap, *shown, *tone, *marks;
        bool lua;
    } documents[] = {
        {"lua-results", "\\ink", "\\ink(true)", "\\wash", "\\wash", "\\legend(4)", "\\side",
         "\\flag", "\\ink(true)", "\\pattern", true},
        {"lua-results-literal", "(r: 20, g: 30, b: 50)", "sea", "tide", "tide", "\"Port 4\"",
         "round", "true", "sea", "beat", false},
        {"lua-results-digits", "#141E32", "#1e5a8c", "tide", "tide", "\"Port 4\"", "round", "true",
         "#1e5a8c", "beat", false},
        {"lua-results-other", "(r: 20, g: 30, b: 51)", "sea", "tide", "tide", "\"Port 4\"", "round",
         "true", "sea", "beat", false},
        {"lua-results-label", "(r: 20, g: 30, b: 50)", "sea", "tide", "tide", "\"Port 5\"", "round",
         "true", "sea", "beat", false},
    };

    for (size_t i = 0; i < sizeof(documents) / sizeof(*documents); ++i)
    {
        char text[4096], path[1024];
        const int used =
            snprintf(text, sizeof(text), "%s%s", shared, documents[i].lua ? commands : "");
        CHECK(used >= 0 &&
              snprintf(text + used, sizeof(text) - (size_t)used, body, documents[i].first,
                       documents[i].second, documents[i].paint, documents[i].third,
                       documents[i].label, documents[i].cap, documents[i].shown, documents[i].tone,
                       documents[i].marks) < (int)(sizeof(text) - (size_t)used));
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        const int status = compile(documents[i].name, "pdf");
        if (status != 0)
        {
            fprintf(stderr, "%s: exit %d\n", documents[i].name, status);
            return false;
        }
    }
    CHECK(same_file("lua-results.pdf", "lua-results-literal.pdf"));
    CHECK(same_file("lua-results.pdf", "lua-results-digits.pdf"));
    CHECK(!same_file("lua-results.pdf", "lua-results-other.pdf"));
    CHECK(!same_file("lua-results.pdf", "lua-results-label.pdf"));

    /* Refused at the call, line 2 column 30: a list Lua writes out (3274), a value of another kind
     * than declared (3037), and a script error (3199). */
    static const struct
    {
        const char *command, *said;
    } refused[] = {
        {"\\command(pick, returns: list){ {2 * pt, 1 * pt} }\n",
         "Lua gives a list or a record by the name"},
        {"\\command(pick, returns: color){ 5 }\n", "does not give what belongs here"},
        {"\\command(pick, returns: color){ error('stop') }\n", "stopped with an error"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        char name[64], text[1024], path[1024];
        snprintf(name, sizeof(name), "lua-results-refused-%zu", i);
        snprintf(text, sizeof(text),
                 "%s\\page(p, size: a6){\\rectangle(width: 2mm, height: 2mm, fill: \\pick)}\n"
                 "\\let(chosen: \\pick)\n",
                 refused[i].command);
        snprintf(path, sizeof(path), "%s/%s.litryn", work, name);
        CHECK(write_text(path, text));
        const int status = check_problems(name);
        char *said = NULL;
        size_t length = 0;
        snprintf(path, sizeof(path), "%s/%s.err", work, name);
        CHECK(read_file(path, &said, &length));
        said[length] = 0;
        char at[128];
        snprintf(at, sizeof(at), "%s.litryn:3:14:", name);
        const bool located = strstr(said, at) != NULL && strstr(said, refused[i].said) != NULL;
        if (status == 0 || status == -1 || !located)
        {
            fprintf(stderr, "refused result %zu: exit %d: %s\n", i, status, said);
            free(said);
            return false;
        }
        free(said);
    }
    puts("PASS Lua results of every other kind (colour, paint, list, string, word, Boolean) print "
         "as the values written out; refusals at the call");
    return true;
}

/* Lua-valued calls read after the graph (LANGUAGE §9 "Results"): a length from Lua in a text
 * command's option, a Lua command's argument, a style's property and a block's paragraph option
 * prints as the value written out. */
static bool lua_calls_after_graph(void)
{
    static const char commands[] =
        "\\command(step, inputs: (n: 0), subject: n, returns: length){ 11 * pt + n * pt }\n";
    static const char shared[] =
        "\\command(note, inputs: (size: 11pt), takes: inline){ return doc.format({font_size = "
        "size, body = body}) }\n";
    /* %s the style's size, the format's, the note's and the space before a block. */
    static const char body[] =
        "\\style(lead, font-size: %s)\n"
        "\\paginate{\n"
        "\\block(lead){Lead text.}\n\n"
        "A \\format(font-size: %s){sized} word.\n\n"
        "A \\note(size: %s){noted} word.\n\n"
        "\\block(space-before: %s){Spaced lines of text, long enough to break once or twice in the "
        "measure of this page, so the spacing shows.}\n"
        "}\n";

    static const struct
    {
        const char *name, *style, *format, *note, *spacing;
        bool lua;
    } documents[] = {
        {"lua-after", "\\step(3)", "\\step(1)", "\\step(5)", "\\step(9)", true},
        {"lua-after-literal", "14pt", "12pt", "16pt", "20pt", false},
        {"lua-after-other", "14pt", "12pt", "17pt", "20pt", false},
    };

    for (size_t i = 0; i < sizeof(documents) / sizeof(*documents); ++i)
    {
        char text[4096], path[1024];
        const int used =
            snprintf(text, sizeof(text), "%s%s", documents[i].lua ? commands : "", shared);
        CHECK(used >= 0 && snprintf(text + used, sizeof(text) - (size_t)used, body,
                                    documents[i].style, documents[i].format, documents[i].note,
                                    documents[i].spacing) < (int)(sizeof(text) - (size_t)used));
        snprintf(path, sizeof(path), "%s/%s.litryn", work, documents[i].name);
        CHECK(write_text(path, text));
        const int status = compile(documents[i].name, "pdf");
        if (status != 0)
        {
            fprintf(stderr, "%s: exit %d\n", documents[i].name, status);
            return false;
        }
    }
    CHECK(same_file("lua-after.pdf", "lua-after-literal.pdf"));
    CHECK(!same_file("lua-after.pdf", "lua-after-other.pdf"));
    puts("PASS Lua-valued calls read after the graph (an option, a Lua command's argument, a "
         "style) print as the values written out");
    return true;
}

/* Every built-in text command of LANGUAGE §3 (Writing, Fields) has its doc constructor
 * (§9a), each compared with its source form here: the
 * script writes "Complete." only when none is missing, and its PDF is the one that text written in
 * source gives. */
static bool every_text_command(void)
{
    static const char *const commands[] = {
        "heading",  "emph",        "strong",    "strike",  "underline", "color",    "format",
        "block",    "quote",       "list",      "item",    "link",      "ref",      "verb",
        "verbatim", "equation",    "figure",    "caption", "table",     "row",      "cell",
        "contents", "space",       "newline",   "tab",     "nobreak",   "footnote", "endnote",
        "endnotes", "page_number", "page_count"};
    char lua[2048] = "local missing = '' for _, n in ipairs({";
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i)
    {
        strcat(lua, i ? ", '" : "'");
        strcat(lua, commands[i]);
        strcat(lua, "'");
    }
    strcat(lua, "}) do if doc[n] == nil then missing = missing .. ' ' .. n end end "
                "return doc.text(missing == '' and 'Complete.' or 'Missing:' .. missing)");
    char text[4096];
    char path[1024];
    snprintf(text, sizeof(text), "\\command(check){ %s }\n\\paginate{\n\\check\n}\n", lua);
    snprintf(path, sizeof(path), "%s/generated-every-command-lua.litryn", work);
    CHECK(write_text(path, text));
    snprintf(text, sizeof(text), "\\command(check){ %s }\n\\paginate{\nComplete.\n}\n", lua);
    snprintf(path, sizeof(path), "%s/generated-every-command-source.litryn", work);
    CHECK(write_text(path, text));
    CHECK(compile("generated-every-command-lua", "pdf") == 0 &&
          compile("generated-every-command-source", "pdf") == 0);
    CHECK(same_file("generated-every-command-lua.pdf", "generated-every-command-source.pdf"));
    puts("PASS every built-in text command has its doc constructor");
    return true;
}

static bool copy_file(const char *from, const char *to)
{
    char *bytes = NULL;
    size_t length = 0;
    CHECK(read_file(from, &bytes, &length));
    FILE *f = fopen(to, "wb");
    const bool written = f && fwrite(bytes, 1, length, f) == length && !fclose(f);
    free(bytes);
    CHECK(written);
    return true;
}

/* A `returns: visual` command's call is drawn as the visual its Lua builds, which is exactly its
 * source spelling (LANGUAGE §9): each visual constructor against the same visual written in a
 * page, PDF and facts byte-identical, in a page, a group and an artwork; refusals at the call. */
static bool visual_constructors(void)
{
    static const char preamble_visual[] =
        "\\let(rust: (r: 180, g: 80, b: 40), ink: (r: 20, g: 30, b: 50), lens: \\ellipse(width: "
        "20mm, height: 12mm))\n"
        "\\artwork(veil){\\ellipse(x: 0mm, y: 0mm, width: 20mm, height: 20mm, fill: black)}\n"
        "\\artwork(dot, inputs: (tint: color)){\\rectangle(x: 0mm, y: 0mm, width: 4mm, height: "
        "4mm, fill: tint)}\n";

    static const struct
    {
        const char *name, *source, *lua;
    } visuals[] = {
        {"rectangle",
         "\\rectangle(x: 10mm, y: 12mm, width: 30mm, height: 15mm, corner: 2mm, fill: rust, "
         "stroke: (paint: ink, width: 1pt, dash: [2pt, 1pt]))",
         "doc.rectangle{x = 10 * mm, y = 12 * mm, width = 30 * mm, height = 15 * mm, corner = 2 * "
         "mm, fill = 'rust', stroke = {paint = 'ink', width = 1 * pt, dash = {2 * pt, 1 * pt}}}"},
        {"ellipse",
         "\\ellipse(x: 5mm, y: 5mm, width: 20mm, height: 10mm, fill: (r: 1, g: 2, b: 3))",
         "doc.ellipse{x = 5 * mm, y = 5 * mm, width = 20 * mm, height = 10 * mm, fill = {r = 1, g "
         "= 2, b = 3}}"},
        {"line",
         "\\line(x: 5mm, y: 40mm, to: (x: 50mm, y: -5mm), stroke: (paint: rust, end: arrow))",
         "doc.line{x = 5 * mm, y = 40 * mm, to = {x = 50 * mm, y = -5 * mm}, stroke = {paint = "
         "'rust', ['end'] = 'arrow'}}"},
        {"path",
         "\\path(x: 5mm, y: 30mm, fill: rust){\\move(x: 0mm, y: 0mm) \\to(x: 20mm, y: 10mm) "
         "\\to(x: 40mm, y: 0mm, via: (x: 30mm, y: 20mm)) \\close()}",
         "doc.path{x = 5 * mm, y = 30 * mm, fill = 'rust', body = {doc.move{x = 0 * mm, y = 0 * "
         "mm}, doc.to{x = 20 * mm, y = 10 * mm}, doc.to{x = 40 * mm, y = 0 * mm, via = {x = 30 * "
         "mm, y = 20 * mm}}, doc.close()}}"},
        {"group",
         "\\group(x: 10mm, y: 10mm, rotation: 8deg, opacity: 60%){\\rectangle(x: 0mm, y: 0mm, "
         "width: 10mm, height: 10mm, fill: rust) \\ellipse(x: 12mm, y: 0mm, width: 10mm, height: "
         "10mm, fill: ink)}",
         "doc.group{x = 10 * mm, y = 10 * mm, rotation = turn, opacity = doc.percent(60), body = "
         "{doc.rectangle{x = 0 * mm, y = 0 * mm, width = 10 * mm, height = 10 * mm, fill = "
         "'rust'}, doc.ellipse{x = 12 * mm, y = 0 * mm, width = 10 * mm, height = 10 * mm, fill = "
         "'ink'}}}"},
        /* An angle from a Lua number, `doc.deg(n)`, as `ndeg` written. */
        {"degrees",
         "\\group(x: 10mm, y: 10mm, rotation: 12.5deg){\\rectangle(x: 0mm, y: 0mm, width: 10mm, "
         "height: 4mm, fill: rust)}",
         "doc.group{x = 10 * mm, y = 10 * mm, rotation = doc.deg(25) / 2, body = "
         "doc.rectangle{x = 0 * mm, y = 0 * mm, width = 10 * mm, height = 4 * mm, fill = 'rust'}}"},
        /* doc.place: an artwork's use, where it stands alone. */
        {"place", "\\veil(x: 5mm, y: 6mm)", "doc.place{'veil', x = 5 * mm, y = 6 * mm}"},
        /* With its artwork's input, read as a written use's (one sizing a leaf leaves a picture
         * in text no natural size, as written; the wrap test below gives one). */
        {"place-inputs", "\\dot(x: 5mm, y: 6mm, tint: rust)",
         "doc.place{'dot', x = 5 * mm, y = 6 * mm, tint = 'rust'}"},
        {"union",
         "\\union(fill: rust){\\rectangle(x: 5mm, y: 5mm, width: 20mm, height: 20mm) "
         "\\ellipse(x: 15mm, y: 15mm, width: 20mm, height: 20mm)}",
         "doc.union{fill = 'rust', body = {doc.rectangle{x = 5 * mm, y = 5 * mm, width = 20 * mm, "
         "height = 20 * mm}, doc.ellipse{x = 15 * mm, y = 15 * mm, width = 20 * mm, height = 20 * "
         "mm}}}"},
        {"intersect",
         "\\intersect(fill: ink){\\rectangle(x: 5mm, y: 5mm, width: 20mm, height: 20mm) "
         "\\ellipse(x: 15mm, y: 15mm, width: 20mm, height: 20mm)}",
         "doc.intersect{fill = 'ink', body = {doc.rectangle{x = 5 * mm, y = 5 * mm, width = 20 * "
         "mm, height = 20 * mm}, doc.ellipse{x = 15 * mm, y = 15 * mm, width = 20 * mm, height = "
         "20 * mm}}}"},
        {"subtract",
         "\\subtract(fill: rust){\\rectangle(x: 5mm, y: 5mm, width: 20mm, height: 20mm) "
         "\\ellipse(x: 15mm, y: 15mm, width: 20mm, height: 20mm)}",
         "doc.subtract{fill = 'rust', body = {doc.rectangle{x = 5 * mm, y = 5 * mm, width = 20 * "
         "mm, height = 20 * mm}, doc.ellipse{x = 15 * mm, y = 15 * mm, width = 20 * mm, height = "
         "20 * mm}}}"},
        {"image", "\\image(\"river.png\", x: 5mm, y: 5mm, width: 40mm)",
         "doc.image{file = 'river.png', x = 5 * mm, y = 5 * mm, width = 40 * mm}"},
        /* A group masked by a document artwork, and one clipped by a document outline. */
        {"mask",
         "\\group(x: 5mm, y: 5mm, mask: veil){\\rectangle(x: 0mm, y: 0mm, width: 30mm, height: "
         "30mm, fill: rust)}",
         "doc.group{x = 5 * mm, y = 5 * mm, mask = 'veil', body = doc.rectangle{x = 0 * mm, y = 0 "
         "* mm, width = 30 * mm, height = 30 * mm, fill = 'rust'}}"},
        {"clip",
         "\\group(x: 5mm, y: 5mm, clip: lens){\\rectangle(x: 0mm, y: 0mm, width: 30mm, height: "
         "30mm, fill: rust)}",
         "doc.group{x = 5 * mm, y = 5 * mm, clip = 'lens', body = doc.rectangle{x = 0 * mm, y = 0 "
         "* mm, width = 30 * mm, height = 30 * mm, fill = 'rust'}}"},
        /* Objects with names, and a line between two of them: a name is a string, and so is a
         * point of its box; the name of a use is one of its options. */
        {"tied",
         "\\group(x: 5mm, y: 5mm, arrange: row, gap: 12mm){\\rectangle(read, width: 20mm, height: "
         "10mm, stroke: ink) \\veil(id: spot) \\line(from: read.right, to: spot, stroke: (paint: "
         "rust, end: arrow))}",
         "doc.group{x = 5 * mm, y = 5 * mm, arrange = 'row', gap = 12 * mm, body = "
         "{doc.rectangle{id = 'read', width = 20 * mm, height = 10 * mm, stroke = 'ink'}, "
         "doc.place{'veil', id = 'spot'}, doc.line{from = 'read.right', to = 'spot', stroke = "
         "{paint = 'rust', ['end'] = 'arrow'}}}}"},
        /* An exact length no decimal spells: a third of a millimetre. */
        {"third", "\\rectangle(x: 1mm / 3, y: 1mm, width: 5mm, height: 5mm, fill: rust)",
         "doc.rectangle{x = 1 * mm / 3, y = 1 * mm, width = 5 * mm, height = 5 * mm, fill = "
         "'rust'}"},
    };

    char path[1024], png[1024];
    snprintf(png, sizeof(png), "%s/examples/resources/river.png", root);
    snprintf(path, sizeof(path), "%s/river.png", work);
    CHECK(copy_file(png, path));
    for (size_t i = 0; i < sizeof(visuals) / sizeof(*visuals); ++i)
    {
        /* In a page, in a group, and in an artwork placed on the page; and in text, as a
         * figure's picture and in that picture's group, against an artwork holding the visual
         * in a group, used there (its PDF: the facts name the artwork). */
        static const char *const sites[][2] = {
            {"\\page(p, width: 4in, height: 4in){\n  ", "\n}\n"},
            {"\\page(p, width: 4in, height: 4in){\n  \\group(x: 3mm, opacity: 90%){", "}\n}\n"},
            {"\\artwork(card){",
             "}\n\\page(p, width: 4in, height: 4in){\n  \\card(x: 4mm, y: 6mm)\n}\n"},
            {"\\artwork(card){\\group{",
             "}}\n\\paginate(width: 4in, height: 4in){Lead \\card tail.}\n"},
            {"\\artwork(card){\\group{", "}}\n\\paginate(width: 4in, height: "
                                         "4in){Lead.\n\n\\figure{\\card \\caption{Plate}}}\n"},
            {"\\artwork(card){\\group{",
             "}}\n\\paginate(width: 4in, height: 4in){Lead.\n\n\\figure{\\group(width: 1.5in, "
             "height: 1.5in){\\card}\\caption{Plate}}}\n"}};
        /* The call stands where the use does. */
        static const char *const called[][2] = {
            {"\\page(p, width: 4in, height: 4in){\n  ", "\\drawn()\n}\n"},
            {"\\page(p, width: 4in, height: 4in){\n  \\group(x: 3mm, opacity: 90%){",
             "\\drawn()}\n}\n"},
            {"\\artwork(card){",
             "\\drawn()}\n\\page(p, width: 4in, height: 4in){\n  \\card(x: 4mm, "
             "y: 6mm)\n}\n"},
            {"\\paginate(width: 4in, height: 4in){Lead ", "\\drawn() tail.}\n"},
            {"\\paginate(width: 4in, height: 4in){Lead.\n\n\\figure{",
             "\\drawn() \\caption{Plate}}}\n"},
            {"\\paginate(width: 4in, height: 4in){Lead.\n\n\\figure{\\group(width: 1.5in, "
             "height: 1.5in){",
             "\\drawn()}\\caption{Plate}}}\n"}};
        for (size_t k = 0; k < 6; ++k)
        {
            char text[8192], source[256], lua[256];
            snprintf(source, sizeof(source), "generated-visual-%s-%zu-source", visuals[i].name, k);
            snprintf(lua, sizeof(lua), "generated-visual-%s-%zu-lua", visuals[i].name, k);
            int used = snprintf(text, sizeof(text), "%s", preamble_visual);
            CHECK(used > 0 && snprintf(text + used, sizeof(text) - (size_t)used, "%s%s%s",
                                       sites[k][0], visuals[i].source, sites[k][1]) > 0);
            snprintf(path, sizeof(path), "%s/%s.litryn", work, source);
            CHECK(write_text(path, text));
            used = snprintf(text, sizeof(text),
                            "%s\\command(drawn, inputs: (turn: 8deg), returns: visual){\n  return "
                            "%s\n}\n",
                            preamble_visual, visuals[i].lua);
            CHECK(used > 0 && snprintf(text + used, sizeof(text) - (size_t)used, "%s%s",
                                       called[k][0], called[k][1]) > 0);
            snprintf(path, sizeof(path), "%s/%s.litryn", work, lua);
            CHECK(write_text(path, text));
            for (size_t f = 0; f < (k < 3 ? 2u : 1u); ++f)
            {
                const char *ext = f ? "ltf" : "pdf";
                const int a = compile(source, ext), b = compile(lua, ext);
                char x[300], y[300];
                snprintf(x, sizeof(x), "%s.%s", source, ext);
                snprintf(y, sizeof(y), "%s.%s", lua, ext);
                if (a || b || !same_file(x, y))
                {
                    fprintf(stderr, "visual %s at site %zu: %s exits %d and %d, or differs\n",
                            visuals[i].name, k, ext, a, b);
                    return false;
                }
            }
        }
    }
    /* Refused at the call: a result that is no visual (3270), a segment alone, an option the
     * visual lacks (the reader's own refusal), a failing script, a bad name, and doc.place without
     * an input its artwork requires. */
    static const char *const refused[] = {
        "\\command(drawn, returns: visual){ return 5 }\n\\page(p, width: 4in, height: 4in){\n  "
        "\\drawn()\n}\n",
        "\\command(drawn, returns: visual){ return doc.to{x = 1 * mm, y = 0 * mm} }\n\\page(p, "
        "width: 4in, height: 4in){\n  \\drawn()\n}\n",
        "\\command(drawn, returns: visual){ return doc.rectangle{x = 1 * mm, y = 1 * mm, width = 1 "
        "* mm, height = 1 * mm, frobs = 2} }\n\\page(p, width: 4in, height: 4in){\n  "
        "\\drawn()\n}\n",
        "\\command(drawn, returns: visual){ error('stop') }\n\\page(p, width: 4in, height: "
        "4in){\n  \\drawn()\n}\n",
        "\\command(drawn, returns: visual){ return doc.rectangle{x = 1 * mm, y = 1 * mm, width = 1 "
        "* mm, height = 1 * mm, fill = 'not a name'} }\n\\page(p, width: 4in, height: 4in){\n  "
        "\\drawn()\n}\n",
        "\\command(drawn, returns: visual){ return doc.place{'dot', x = 1 * mm} }\n\\page(p, "
        "width: 4in, height: 4in){\n  \\drawn()\n}\n\\artwork(dot, inputs: (tint: color)){"
        "\\rectangle(width: 1mm, height: 1mm, fill: tint)}\n",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        char name[64];
        snprintf(name, sizeof(name), "generated-visual-refused-%zu", i);
        snprintf(path, sizeof(path), "%s/%s.litryn", work, name);
        CHECK(write_text(path, refused[i]));
        const int status = check_problems(name);
        /* Located at the call, `\drawn()`: line 3 of the page. */
        char *said = NULL;
        size_t length = 0;
        snprintf(path, sizeof(path), "%s/%s.err", work, name);
        CHECK(read_file(path, &said, &length));
        said[length] = 0;
        char at[128];
        snprintf(at, sizeof(at), "%s.litryn:3:3:", name);
        const bool located = strstr(said, at) != NULL;
        const bool coded =
            (i != 0 || strstr(said, "returns one shape, image or group") != NULL) &&
            (i != 5 || strstr(said, "this artwork has an input with no default") != NULL);
        if (status == 0 || status == -1 || !located || !coded)
        {
            fprintf(stderr, "refused visual %zu: exit %d: %s\n", i, status, said);
            free(said);
            return false;
        }
        free(said);
    }
    /* Every visual command of LANGUAGE §3 but \\frame has its constructor. */
    static const char check[] =
        "\\command(check){ local missing = '' for _, n in ipairs({'rectangle', 'ellipse', 'line', "
        "'path', 'image', 'group', 'union', 'intersect', 'subtract', 'move', 'to', 'close'}) do if "
        "doc[n] == nil then missing = missing .. ' ' .. n end end return doc.text(missing == '' "
        "and 'Complete.' or 'Missing:' .. missing) }\n";
    char text[2048];
    snprintf(text, sizeof(text), "%s\\paginate{\n\\check\n}\n", check);
    snprintf(path, sizeof(path), "%s/generated-every-visual-lua.litryn", work);
    CHECK(write_text(path, text));
    snprintf(text, sizeof(text), "%s\\paginate{\nComplete.\n}\n", check);
    snprintf(path, sizeof(path), "%s/generated-every-visual-source.litryn", work);
    CHECK(write_text(path, text));
    CHECK(compile("generated-every-visual-lua", "pdf") == 0 &&
          compile("generated-every-visual-source", "pdf") == 0);
    CHECK(same_file("generated-every-visual-lua.pdf", "generated-every-visual-source.pdf"));
    /* A doc.place's wrap and inputs push a frame's text as the same use written in a group does,
     * and the wrap moves it. */
    static const char wrapped[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n\\artwork(dot, inputs: (tint: color, size: 4mm)){"
        "\\rectangle(width: size, height: size, fill: tint)}\n\\command(drawn, returns: visual){ "
        "return doc.place{'dot', x = 20 * mm, y = 15 * mm, tint = 'rust', size = 12 * mm, wrap = "
        "'bounds', wrap_gap = 2 * mm} }\n\\story(t, through: [f]){Text long enough to wrap around "
        "the dot placed in the frame, more words follow here so that several lines meet it, and "
        "still more words after those lines to fill the frame further down.}\n\\page(p, width: "
        "4in, height: 4in){\n  \\frame(f, x: 10mm, y: 10mm, width: 60mm, height: 60mm)\n  %s\n}\n";
    static const char *const wrap_sites[][2] = {
        {"generated-place-wrap-lua", "\\drawn()"},
        {"generated-place-wrap-source",
         "\\group{\\dot(size: 12mm, tint: rust, wrap: bounds, wrap-gap: 2mm, x: 20mm, y: 15mm)}"},
        {"generated-place-wrap-none", "\\group{\\dot(size: 12mm, tint: rust, x: 20mm, y: 15mm)}"}};
    for (size_t i = 0; i < 3; ++i)
    {
        char page[2048];
        snprintf(page, sizeof(page), wrapped, wrap_sites[i][1]);
        snprintf(path, sizeof(path), "%s/%s.litryn", work, wrap_sites[i][0]);
        CHECK(write_text(path, page));
        CHECK(compile(wrap_sites[i][0], "pdf") == 0);
    }
    CHECK(same_file("generated-place-wrap-lua.pdf", "generated-place-wrap-source.pdf"));
    CHECK(!same_file("generated-place-wrap-lua.pdf", "generated-place-wrap-none.pdf"));
    /* A library's doc.place giving an input a colour of the library's own (`tint = 'sea'`) draws
     * the use written with that colour qualified, `tint: house.sea`. */
    snprintf(path, sizeof(path), "%s/generated-place-house.litryn", work);
    CHECK(write_text(path,
                     "\\let(sea: (r: 46, g: 207, b: 230))\n\\command(stamp, returns: visual){ "
                     "return doc.place{'dot', x = 5 * mm, y = 6 * mm, tint = 'sea'} }\n"));
    static const char housed[] =
        "\\use(house, file: \"generated-place-house.litryn\")\n\\artwork(dot, inputs: (tint: "
        "color)){\\rectangle(x: 0mm, y: 0mm, width: 4mm, height: 4mm, fill: tint)}\n\\page(p, "
        "width: 4in, height: 4in){\n  %s\n}\n";
    static const char *const house_sites[][2] = {
        {"generated-place-library-lua", "\\house.stamp"},
        {"generated-place-library-source", "\\group{\\dot(x: 5mm, y: 6mm, tint: house.sea)}"},
        {"generated-place-library-black",
         "\\group{\\dot(x: 5mm, y: 6mm, tint: (r: 0, g: 0, b: 0))}"}};
    for (size_t i = 0; i < 3; ++i)
    {
        char page[1024];
        snprintf(page, sizeof(page), housed, house_sites[i][1]);
        snprintf(path, sizeof(path), "%s/%s.litryn", work, house_sites[i][0]);
        CHECK(write_text(path, page));
        CHECK(compile(house_sites[i][0], "pdf") == 0);
    }
    CHECK(same_file("generated-place-library-lua.pdf", "generated-place-library-source.pdf"));
    CHECK(!same_file("generated-place-library-lua.pdf", "generated-place-library-black.pdf"));
    puts("PASS every visual constructor draws its source spelling, in a page, a group and an "
         "artwork, a doc.place with its artwork's inputs (a library's colour qualified) and wrap "
         "too; "
         "refusals stand at the call");
    return true;
}

/* doc.figure (LANGUAGE §8, §9) is \\figure: its picture a doc.image, doc.group or doc.place
 * visual, read as its source spelling is; its caption above or below as written; its options
 * \\figure's. Each against the same figure written in source, PDF and facts byte-identical;
 * refusals at the call. */
static bool figure_constructors(void)
{
    static const struct
    {
        const char *name, *source, *lua, *before, *after, *paginate;
    } figures[] = {
        /* A bare image at its natural size, by one length, and its caption either side. */
        {"no-picture", "\\figure{}", "doc.figure{}", NULL, NULL, NULL},
        {"only-caption", "\\figure(plate){\\caption{On the river.}}",
         "doc.figure{id = 'plate', doc.caption{body = 'On the river.'}}", NULL, "See \\ref(plate).",
         NULL},
        {"natural", "\\figure{\\image(\"river.png\")}", "doc.figure{doc.image{file = 'river.png'}}",
         NULL, NULL, NULL},
        {"width",
         "\\figure(fig-w){\\image(\"river.png\", width: 30mm, alt: \"The river\")\\caption{Below "
         "it.}}",
         "doc.figure{id = 'fig-w', body = {doc.image{file = 'river.png', width = 30 * mm, alt = "
         "'The river'}, doc.caption{body = 'Below it.'}}}",
         NULL, "See \\ref(fig-w).", NULL},
        {"height-above", "\\figure{\\caption{Above it.}\\image(\"river.png\", height: 20mm)}",
         "doc.figure{doc.caption{body = 'Above it.'}, doc.image{file = 'river.png', height = 20 * "
         "mm}}",
         NULL, NULL, NULL},
        /* A group's box, fitting, alignment and clip; a kind counted apart and listed. */
        {"boxed",
         "\\figure(plate-1, kind: plate, align: center){\\group(width: 40mm, height: 20mm, fit: "
         "cover, content-align: top-left, clip: bounds, alt: \"Cropped\"){\\image(\"river.png\")}"
         "\\caption{A plate.}}",
         "doc.figure{id = 'plate-1', kind = 'plate', align = 'center', body = {doc.group{width = "
         "40 * mm, height = 20 * mm, fit = 'cover', content_align = 'top-left', clip = 'bounds', "
         "alt = 'Cropped', body = doc.image{file = 'river.png'}}, doc.caption{body = 'A "
         "plate.'}}}",
         "\\contents(\\figure(kind: plate))",
         "See \\ref(plate-1) and \\ref(plate-1, show: number).", NULL},
        {"group-natural",
         "\\figure(start: 4, numbering: \"Fig. {n}\"){\\group(alt: \"G\"){\\image(\"river.png\")}"
         "\\caption{Fourth.}}",
         "doc.figure{start = 4, numbering = 'Fig. {n}', body = {doc.group{alt = 'G', body = "
         "doc.image{file = 'river.png'}}, doc.caption{body = 'Fourth.'}}}",
         NULL, NULL, NULL},
        /* An artwork's use, alone and in a group's box; edges and spans. */
        {"use", "\\figure(anchor: bottom, align: end){\\chart(alt: \"Bars\")}",
         "doc.figure{anchor = 'bottom', align = 'end', body = doc.place{'chart', alt = 'Bars'}}",
         TEXT, NULL, NULL},
        {"use-group",
         "\\figure(span: all, style: plain-figure){\\group(width: 60mm, height: "
         "12mm, alt: \"Wide\"){\\chart}\\caption{Across.}}",
         "doc.figure{span = 'all', style = 'plain-figure', body = "
         "{doc.group{width = 60 * mm, height = 12 * mm, alt = 'Wide', body = doc.place{'chart'}}, "
         "doc.caption{body = 'Across.'}}}",
         TEXT, TEXT, "s, columns: 2"},
        {"span-two", "\\figure(span: 2){\\group(width: 50mm, height: 10mm){\\chart}}",
         "doc.figure{span = 2, body = doc.group{width = 50 * mm, height = 10 * mm, body = "
         "doc.place{'chart'}}}",
         TEXT, NULL, "s, columns: 3"},
        /* What Lua made is drawn by the graph read again after it ran: a shape, spelled otherwise
         * in the source twin, a group's shape, and a file no \\image of the document names. */
        {"shape", "\\figure{\\rectangle(width: 8mm, height: 5mm, fill: ink)\\caption{Drawn.}}",
         "doc.figure{doc.rectangle{width = 8 * mm, height = 5 * mm, fill = 'ink'}, "
         "doc.caption{body = 'Drawn.'}}",
         NULL, NULL, NULL},
        {"group-shape",
         "\\figure{\\group(width: 12mm, height: 8mm){\\ellipse(width: 6mm, height: 4mm, fill: "
         "ink)}}",
         "doc.figure{doc.group{width = 12 * mm, height = 8 * mm, body = doc.ellipse{width = 6 * "
         "mm, "
         "height = 4 * mm, fill = 'ink'}}}",
         NULL, NULL, NULL},
        /* A group its options compose, drawn whole as its source twin is (LANGUAGE §5). */
        {"group-composed",
         "\\figure{\\group(width: 12mm, height: 8mm, opacity: 50%, rotation: 90deg){\\ellipse("
         "width: 6mm, height: 4mm, fill: ink)}}",
         "doc.figure{doc.group{width = 12 * mm, height = 8 * mm, opacity = doc.percent(50), "
         "rotation = doc.deg(90), body = doc.ellipse{width = 6 * mm, height = 4 * mm, fill = "
         "'ink'}}}",
         NULL, NULL, NULL},
        /* Nudged from where its anchor places it (LANGUAGE §5). */
        {"nudged", "\\figure(x: -2mm, y: 3mm){\\chart(alt: \"Bars\")}",
         "doc.figure{x = -2 * mm, y = 3 * mm, body = doc.place{'chart', alt = 'Bars'}}", NULL, NULL,
         NULL},
        /* A captioned figure's nudge moves its caption's lines with its picture, either side. */
        {"nudged-caption", "\\figure(x: 4mm, y: -1mm){\\chart\\caption{Moved with it.}}",
         "doc.figure{x = 4 * mm, y = -1 * mm, body = {doc.place{'chart'}, doc.caption{body = "
         "'Moved with it.'}}}",
         NULL, NULL, NULL},
        {"nudged-caption-above",
         "\\figure(y: 2mm){\\caption{Above, moved.}\\image(\"river.png\", width: 20mm)}",
         "doc.figure{y = 2 * mm, body = {doc.caption{body = 'Above, moved.'}, doc.image{file = "
         "'river.png', width = 20 * mm}}}",
         NULL, NULL, NULL},
        {"lua-file", "\\figure{\\image(\"plate.png\", width: 30mm)\\caption{Only Lua names it.}}",
         "doc.figure{doc.image{file = 'plate.png', width = 30 * mm}, doc.caption{body = 'Only Lua "
         "names it.'}}",
         NULL, NULL, NULL},
    };

    for (size_t i = 0; i < sizeof(figures) / sizeof(*figures); ++i)
    {
        char name[64];
        snprintf(name, sizeof(name), "figure-%s", figures[i].name);
        CHECK(compare(name, figures[i].source, "\\gen", figures[i].lua,
                      figures[i].before ? figures[i].before : "Before.",
                      figures[i].after ? figures[i].after : "After.",
                      figures[i].paginate ? figures[i].paginate : "s", 0));
    }
    return true;
}

/* A figure Lua makes, refused at the call: two captions, two pictures, a shape a figure would have
 * to move, a caption beside a margin note, an anchor in its line, an image file the project lacks,
 * an unknown style and a key \\figure lacks. */
static bool figures_refused(void)
{
    char path[1024];
    static const char *const refused[] = {
        "doc.figure{doc.caption{body = 'x'}, doc.caption{body = 'y'}}",
        "doc.figure{doc.image{file = 'river.png'}, doc.image{file = 'river.png'}}",
        "doc.figure{doc.rectangle{x = 0 * mm, y = 0 * mm, width = 5 * mm, height = 5 * mm}}",
        "doc.figure{anchor = 'outside', body = {doc.place{'chart'}, doc.caption{body = 'x'}}}",
        "doc.figure{anchor = 'inline', body = doc.place{'chart'}}",
        "doc.figure{doc.image{file = 'elsewhere.png'}}",
        "doc.figure{style = 'nowhere', body = doc.place{'chart'}}",
        "doc.figure{file = 'river.png', width = 10 * mm, height = 10 * mm}",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        char name[64];
        snprintf(name, sizeof(name), "generated-figure-refused-%zu", i);
        CHECK(document(name, refused[i], "Before.", "\\gen", "After.", "s", 3));
        const int status = check_problems(name);
        char *said = NULL;
        size_t length = 0;
        snprintf(path, sizeof(path), "%s/%s.err", work, name);
        CHECK(read_file(path, &said, &length));
        said[length] = 0;
        /* The call's line: the paginate's `\\gen`, after its `Before.` paragraph. */
        char *text = NULL;
        size_t text_length = 0;
        snprintf(path, sizeof(path), "%s/%s.litryn", work, name);
        CHECK(read_file(path, &text, &text_length));
        text[text_length] = 0;
        const char *call = strstr(text, "Before.\n\n\\gen") + 9;
        int line = 1;
        for (const char *c = text; c < call; ++c)
        {
            line += *c == '\n';
        }
        free(text);
        char at[128];
        snprintf(at, sizeof(at), "%s.litryn:%d:1:", name, line);
        /* A positioned shape as a generated figure's picture: refused as the shape written there
         * is (typography's ANCHOR_SIZE); the file Lua names, missing where the call stands. */
        if (status == 0 || status == -1 || !strstr(said, at) ||
            (i == 2 && !strstr(said, "a figure places its picture")) ||
            (i == 5 && !strstr(said, "no file is at this path in the project")))
        {
            fprintf(stderr, "refused figure %zu: exit %d: %s\n", i, status, said);
            free(said);
            return false;
        }
        free(said);
    }
    puts("PASS doc.figure is refused at the call where \\figure is where it stands");
    return true;
}

/* A visual in text Lua makes (LANGUAGE §5, §9) stands there as the same visual written in that
 * text: in its line, above, in a margin, nudged, in a heading, a note and a cell, a twin spelled
 * as source spells one, and a file only Lua names; on pages a reference reads. Each against its
 * source twin, PDF and facts byte-identical. */
static bool generated_objects(void)
{
    static const struct
    {
        const char *name, *source, *call, *lua, *paginate;
    } objects[] = {
        {"line", "a Lead \\rectangle(fill: ink, height: 3mm, width: 4mm) tail b",
         "a \\gen-inline b",
         "doc.content{'Lead ', doc.rectangle{width = 4 * mm, height = 3 * mm, fill = 'ink'}, ' "
         "tail'}",
         NULL},
        {"group-use", "a \\strong{Lead \\group(width: 4mm, height: 3mm){\\chart} tail} b",
         "a \\gen-inline b",
         "doc.strong{'Lead ', doc.group{width = 4 * mm, height = 3 * mm, body = "
         "doc.place{'chart'}}, ' tail'}",
         NULL},
        {"use-nudged", "a \\chart(y: 1mm) b", "a \\gen-inline b", "doc.place{'chart', y = 1 * mm}",
         NULL},
        /* A use giving its artwork inputs, drawn as they make it (LANGUAGE §3). */
        {"use-inputs", "a \\patch(size: 6mm, tone: sand, y: 1mm) b", "a \\gen-inline b",
         "doc.place{'patch', tone = 'sand', size = 6 * mm, y = 1 * mm}", NULL},
        {"group-use-inputs", "a \\group(width: 8mm, height: 8mm){\\patch(tone: sand)} b",
         "a \\gen-inline b",
         "doc.group{width = 8 * mm, height = 8 * mm, body = doc.place{'patch', tone = 'sand'}}",
         NULL},
        {"image-alt", "a \\image(\"river.png\", alt: \"River\", width: 20mm) b", "a \\gen-inline b",
         "doc.image{file = 'river.png', width = 20 * mm, alt = 'River'}", NULL},
        {"above",
         "\\block{\\group(align: center, anchor: above){\\ellipse(fill: ink, height: 4mm, "
         "width: 6mm)}}",
         "\\gen",
         "doc.block{body = doc.group{anchor = 'above', align = 'center', body = "
         "doc.ellipse{width = 6 * mm, height = 4 * mm, fill = 'ink'}}}",
         NULL},
        {"above-by-block",
         "\\block(align: end){\\group(anchor: above){\\ellipse(fill: ink, height: 4mm, "
         "width: 6mm)}}",
         "\\gen",
         "doc.block{align = 'end', body = doc.group{anchor = 'above', body = "
         "doc.ellipse{width = 6 * mm, height = 4 * mm, fill = 'ink'}}}",
         NULL},
        {"figure-by-align", "\\align(end){\\figure{\\group(height: 5mm, width: 10mm){\\chart}}}",
         "\\gen",
         "doc.align{align = 'end', body = doc.figure{body = doc.group{width = 10 * mm, height = 5 "
         "* mm, body = doc.place{'chart'}}}}",
         NULL},
        {"margin-in-line",
         "a One\\group(anchor: outside, height: 5mm, width: 10mm){\\chart} more b",
         "a \\gen-inline b",
         "doc.content{'One', doc.group{anchor = 'outside', width = 10 * mm, height = 5 * mm, body "
         "= "
         "doc.place{'chart'}}, ' more'}",
         NULL},
        {"figure-margin-in-line",
         "a One\\figure(anchor: outside){\\group(height: 5mm, width: 10mm){\\chart}} more b",
         "a \\gen-inline b",
         "doc.content{'One', doc.figure{anchor = 'outside', body = doc.group{width = 10 * mm, "
         "height = 5 * mm, body = doc.place{'chart'}}}, ' more'}",
         NULL},
        {"margin", "\\block{\\group(anchor: outside, height: 5mm, width: 10mm){\\chart}}", "\\gen",
         "doc.block{body = doc.group{anchor = 'outside', width = 10 * mm, height = 5 * mm, body = "
         "doc.place{'chart'}}}",
         NULL},
        {"heading", "\\heading(level: 2){Title \\rectangle(fill: ink, height: 3mm, width: 4mm)}",
         "\\gen",
         "doc.heading{level = 2, body = doc.content{'Title ', doc.rectangle{width = 4 * mm, height "
         "= 3 * mm, fill = 'ink'}}}",
         NULL},
        {"footnote", "a\\footnote{Note \\rectangle(fill: ink, height: 3mm, width: 4mm)} b",
         "a\\gen-inline b",
         "doc.footnote{body = doc.content{'Note ', doc.rectangle{width = 4 * mm, height = 3 * mm, "
         "fill = 'ink'}}}",
         NULL},
        {"cell", "\\table{\\row{x \\rectangle(fill: ink, height: 3mm, width: 4mm) | b}}", "\\gen",
         "doc.table{body = {doc.row{body = {doc.cell{body = doc.content{'x ', doc.rectangle{width "
         "= 4 * mm, height = 3 * mm, fill = 'ink'}}}, 'b'}}}}",
         NULL},
        {"twin",
         "a \\rectangle(fill: ink, height: 3mm, width: 4mm) and T \\rectangle(fill: ink, height: "
         "3mm, width: 4mm)",
         "a \\rectangle(fill: ink, height: 3mm, width: 4mm) and \\gen-inline",
         "doc.content{'T ', doc.rectangle{width = 4 * mm, height = 3 * mm, fill = 'ink'}}", NULL},
        {"lua-file", "a \\image(\"plate.png\", width: 10mm) b", "a \\gen-inline b",
         "doc.image{file = 'plate.png', width = 10 * mm}", NULL},
        {"pages",
         "\\heading(far, level: 2){Far}\n\n" TEXT_WORDS "\n\nT \\rectangle(fill: ink, height: 3mm, "
         "width: 4mm) on page \\ref(far, show: page).\n\n" TEXT_WORDS
         " T \\rectangle(fill: ink, height: 3mm, width: 4mm)",
         "\\heading(far, level: 2){Far}\n\n" TEXT_WORDS
         "\n\n\\gen-inline on page \\ref(far, show: page).\n\n" TEXT_WORDS " \\gen-inline",
         "doc.content{'T ', doc.rectangle{width = 4 * mm, height = 3 * mm, fill = 'ink'}}",
         "s, height: 3in"},
    };

    bool ok = true;
    for (size_t i = 0; i < sizeof(objects) / sizeof(*objects); ++i)
    {
        char name[64];
        snprintf(name, sizeof(name), "object-%s", objects[i].name);
        ok &= compare(name, objects[i].source, objects[i].call, objects[i].lua, "Before.", "After.",
                      objects[i].paginate ? objects[i].paginate : "s", 0);
    }
    /* A path's segment stands in its path alone: refused at the call; so is an object on lines of
     * its own in a result declared inline, as a heading is. */
    CHECK(
        !mine() ||
        (document("object-segment", "doc.content{'a ', doc.move{x = 0 * mm, y = 0 * mm}}",
                  "Before.", "x \\gen-inline y", "After.", "s", 3) &&
         document("object-above-inline",
                  "doc.content{'a ', doc.group{anchor = 'above', width = 4 * mm, height = 3 * mm, "
                  "body = doc.place{'chart'}}}",
                  "Before.", "x \\gen-inline y", "After.", "s", 3)));
    if (ok)
    {
        puts("PASS a visual Lua sets in text stands there as the same visual written there");
    }
    return ok;
}

/* `for: \\cell` styles a generated row's bare cells, those its script gives no doc.cell, as a
 * source row's (LANGUAGE §8): their text, paragraph and box properties, an empty one its box,
 * beside a written cell, byte-identical to the source table. */
static bool bare_cells_styled(void)
{
    declarations = "\\style(for: \\cell, align: end, italic: true, fill: (r: 250, g: 214, b: 160), "
                   "inset: 2pt)\n";
    const bool same =
        compare("bare-styled",
                "\\table(column-widths: [2in, 2in, 1in]){\n\\row{a | \\cell{b} |}\n}", "\\gen",
                "doc.table{column_widths = {2 * inch, 2 * inch, 1 * inch}, body = {doc.row{body = "
                "{'a', doc.cell{body = 'b'}, ''}}}}",
                "Before.", "After.", "s", 0);
    declarations = "";
    return same;
}

/* What a style sets reaches an element Lua makes as it reaches the written one (LANGUAGE §6): in
 * blocks a named style's box, text, paragraph fields and composition, around a heading and a list
 * and inside another block; and in every element that takes it, its style's and its `for:` style's
 * `indent-next`, which the paragraph after it shows. */
static bool styled_scopes(void)
{
    static const struct
    {
        const char *name, *declarations, *source, *lua;
    } scopes[] = {
        {"styled-blocks",
         "\\document(first-indent: 1.5em)\n"
         "\\style(opening, fill: sand, inset: 4mm, stroke: (paint: ink, width: 1pt), corner: 2mm, "
         "first-indent: 3mm, indent-next: false, align: end, italic: true)\n"
         "\\style(narrow, base: opening, box-width: 60mm)\n",
         "\\block(opening){Some words.}\n\nAfter one.\n\n"
         "\\block(opening){\\heading(level: 2){Head}\n\nWords.}\n\nAfter two.\n\n"
         "\\block(narrow, align: center){\\list{\\item{x}\\item{y}}}\n\nAfter three.\n\n"
         "\\block(align: center){One\n\n\\block(opening){Two}\n\nThree}",
         "doc.content{doc.block{style = 'opening', body = 'Some words.'}, '\\n\\nAfter "
         "one.\\n\\n', "
         "doc.block{style = 'opening', body = doc.content{doc.heading{level = 2, body = 'Head'}, "
         "'\\n\\nWords.'}}, '\\n\\nAfter two.\\n\\n', "
         "doc.block{style = 'narrow', align = 'center', body = doc.list{body = "
         "{doc.item{body = 'x'}, doc.item{body = 'y'}}}}, '\\n\\nAfter three.\\n\\n', "
         "doc.block{align = 'center', body = doc.content{'One\\n\\n', "
         "doc.block{style = 'opening', body = 'Two'}, '\\n\\nThree'}}}"},
        {"styled-after", "\\document(first-indent: 1.5em)\n\\style(flush, indent-next: false)\n",
         "\\quote(style: flush){A quote.}\n\nAfter one.\n\n"
         "\\figure(style: flush){\\rectangle(width: 1in, height: 0.2in, fill: ink)}\n\n"
         "After two.\n\n\\table(style: flush){\\row{a | b}}\n\nAfter three.\n\n"
         "\\equation(style: flush){a = b}\n\nAfter four.\n\n\\contents(style: flush)",
         "doc.content{doc.quote{style = 'flush', body = 'A quote.'}, '\\n\\nAfter one.\\n\\n', "
         "doc.figure{doc.rectangle{width = 1 * inch, height = 0.2 * inch, fill = 'ink'}, "
         "style = 'flush'}, '\\n\\nAfter two.\\n\\n', "
         "doc.table{style = 'flush', body = {doc.row{body = {'a', 'b'}}}}, "
         "'\\n\\nAfter three.\\n\\n', doc.equation{'a = b', style = 'flush'}, "
         "'\\n\\nAfter four.\\n\\n', doc.contents{style = 'flush'}}"},
        {"styled-after-for",
         "\\document(first-indent: 1.5em)\n"
         "\\style(for: \\quote, indent-next: false)\n"
         "\\style(for: \\heading(level: 2), indent-next: true)\n"
         "\\style(for: \\list(kind: numbered, level: 1), indent-next: false)\n"
         "\\style(for: \\figure(kind: plate), indent-next: false)\n"
         "\\style(for: \\table, indent-next: false)\n"
         "\\style(for: \\equation, indent-next: false)\n"
         "\\style(for: \\verbatim, indent-next: false)\n"
         "\\style(for: \\contents, indent-next: false)\n",
         "\\quote{A quote.}\n\nAfter one.\n\n\\heading(level: 2){Head}\n\nAfter two.\n\n"
         "\\list(kind: numbered){\\item{x}}\n\nAfter three.\n\n\\list{\\item{x}}\n\n"
         "After four.\n\n"
         "\\figure(kind: plate){\\rectangle(width: 1in, height: 0.2in, fill: ink)}\n\n"
         "After five.\n\n\\figure{\\rectangle(width: 1in, height: 0.2in, fill: ink)}\n\n"
         "After six.\n\n\\table{\\row{a | b}}\n\nAfter seven.\n\n\\equation{a = b}\n\n"
         "After eight.\n\n\\verbatim{code}\n\nAfter nine.\n\n\\contents",
         "doc.content{doc.quote('A quote.'), '\\n\\nAfter one.\\n\\n', "
         "doc.heading{level = 2, body = 'Head'}, '\\n\\nAfter two.\\n\\n', "
         "doc.list{kind = 'numbered', body = {doc.item{body = 'x'}}}, "
         "'\\n\\nAfter three.\\n\\n', doc.list{body = {doc.item{body = 'x'}}}, "
         "'\\n\\nAfter four.\\n\\n', doc.figure{doc.rectangle{width = 1 * inch, "
         "height = 0.2 * inch, fill = 'ink'}, kind = 'plate'}, '\\n\\nAfter five.\\n\\n', "
         "doc.figure{doc.rectangle{width = 1 * inch, height = 0.2 * inch, fill = 'ink'}}, "
         "'\\n\\nAfter six.\\n\\n', doc.table{body = {doc.row{body = {'a', 'b'}}}}, "
         "'\\n\\nAfter seven.\\n\\n', doc.equation('a = b'), '\\n\\nAfter eight.\\n\\n', "
         "doc.verbatim('code'), '\\n\\nAfter nine.\\n\\n', doc.contents{}}"},
    };

    bool ok = true;
    for (size_t i = 0; i < sizeof(scopes) / sizeof(*scopes); ++i)
    {
        declarations = scopes[i].declarations;
        ok &= compare(scopes[i].name, scopes[i].source, "\\gen", scopes[i].lua, "Before.",
                      "Last of all.", "s", 0);
    }
    declarations = "";
    return ok;
}

/* A row spread over lines (LANGUAGE §8, FRONTEND "Table cells"): the rest of a line after the
 * row's opening brace or a `|` is trivia, so each line-break placement round its `|`s (after,
 * before, both, spaces before the line ending, CRLF, the row's own opening line, a comment line,
 * written and empty cells) sets each text in its own cell, as the generated row of the same cells
 * does: PDF and facts the same bytes. */
#define ROWS_LUA \
    "doc.table{body = {doc.row{body = {'Aa', 'Bb', 'Cc'}}, doc.row{body = {'Dd', 'Ee', 'Ff'}}}}"

static bool row_line_endings(void)
{
    static const char *const lua = ROWS_LUA;

    static const struct
    {
        const char *name, *row, *lua;
    } forms[] = {
        {"after", "\\row{Aa |\n  Bb |\n  Cc}", NULL},
        {"before", "\\row{Aa\n  | Bb\n  | Cc}", NULL},
        {"both", "\\row{Aa\n  |\n  Bb |\n  Cc}", NULL},
        {"spaces", "\\row{Aa |   \n  Bb |\t\n  Cc}", NULL},
        {"crlf", "\\row{Aa |\r\n  Bb |\r\n  Cc}", NULL},
        {"opening", "\\row{\n  Aa | Bb | Cc\n}", NULL},
        {"comment", "\\row{Aa |\n  -- the second cell\n  Bb | Cc}", NULL},
        {"written", "\\row{\\cell{Aa} |\n  \\cell{Bb} |\n  Cc}",
         "doc.table{body = {doc.row{body = {doc.cell{body = 'Aa'}, doc.cell{body = 'Bb'}, "
         "'Cc'}}, doc.row{body = {'Dd', 'Ee', 'Ff'}}}}"},
        {"empty", "\\row{Aa |\n  |\n  Cc}",
         "doc.table{body = {doc.row{body = {'Aa', '', 'Cc'}}, doc.row{body = {'Dd', 'Ee', "
         "'Ff'}}}}"},
    };

    bool ok = true;
    for (size_t i = 0; i < sizeof(forms) / sizeof(*forms); ++i)
    {
        char name[64], source[256];
        snprintf(name, sizeof(name), "row-lines-%s", forms[i].name);
        snprintf(source, sizeof(source), "\\table{\n%s\n\\row{Dd | Ee | Ff}\n}", forms[i].row);
        ok &= compare(name, source, "\\gen", forms[i].lua ? forms[i].lua : lua, "Before.", "After.",
                      "s", 0);
    }
    if (ok)
    {
        puts("PASS a row spread over lines sets each text in its own cell wherever its line "
             "endings stand round its `|`s");
    }
    return ok;
}

/* A real blank line in a row: refused where it stands, the cell of paragraphs named. */
static bool row_blank_line(void)
{
    CHECK(document("row-lines-blank", ROWS_LUA, "Before.",
                   "\\table{\n\\row{Aa |\n\n  Bb | Cc}\n\\row{Dd | Ee | Ff}\n}", "After.", "s", 3));
    CHECK(check_problems("row-lines-blank") == 3);
    char path[1024], *said = NULL;
    size_t length = 0;
    snprintf(path, sizeof(path), "%s/row-lines-blank.err", work);
    CHECK(read_file(path, &said, &length));
    said[length] = 0;
    const bool located = strstr(said, "row-lines-blank.litryn:") != NULL &&
                         strstr(said, "only `|` separates a row's cells") != NULL;
    if (!located)
    {
        fprintf(stderr, "row blank line: %s\n", said);
    }
    free(said);
    CHECK(located);
    puts("PASS a blank line in a row is a located error");
    return true;
}

int main(int argc, char **argv)
{
    bool usage = argc != 4;
    if (argc == 6 && !strcmp(argv[4], "--shard"))
    {
        char *end = NULL;
        shard = strtoul(argv[5], &end, 10);
        shards = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
        usage = *end || !shard || shard > shards;
    }
    if (usage)
    {
        fprintf(stderr, "usage: %s LITRYN SOURCE_ROOT WORK_DIRECTORY [--shard K/M]\n", argv[0]);
        return 2;
    }
    litryn = argv[1];
    root = argv[2];
    work = argv[3];
    static char shard_work[1024];
    if (shard)
    {
        snprintf(shard_work, sizeof(shard_work), "%s/generated-tables-%zu", work, shard);
        if (!litryn_platform_make_directory(shard_work))
        {
            fprintf(stderr, "cannot make %s\n", shard_work);
            return 1;
        }
        work = shard_work;
    }
    /* The preamble's artwork places this file, so every document has it to name; only Lua names
     * the same picture as plate.png. */
    char png[1024], path[1024];
    snprintf(png, sizeof(png), "%s/examples/resources/river.png", root);
    snprintf(path, sizeof(path), "%s/river.png", work);
    if (!copy_file(png, path))
    {
        return 1;
    }
    snprintf(path, sizeof(path), "%s/plate.png", work);
    if (!copy_file(png, path))
    {
        return 1;
    }
    bool ok = true;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        const pair *p = &pairs[i];
        ok &= compare(p->name, p->source, "\\gen", p->lua, p->before ? p->before : "Before.",
                      p->after ? p->after : "After.", p->paginate ? p->paginate : "s", 0);
    }
    ok &= group(every_text_command);
    ok &= group(visual_constructors);
    ok &= figure_constructors();
    ok &= group(figures_refused);
    ok &= generated_objects();
    ok &= long_table();
    ok &= wide_tables();
    ok &= group(generated_captions);
    ok &= group(paintless_lines);
    ok &= group(unbounded_lua);
    ok &= group(colour_inputs);
    ok &= group(library_outlines);
    ok &= group(artwork_paint_inputs);
    ok &= group(lua_valued_options);
    ok &= group(lua_value_results);
    ok &= group(lua_calls_after_graph);
    ok &= mixed_tables();
    ok &= row_line_endings();
    ok &= group(row_blank_line);
    ok &= bare_cells_styled();
    ok &= styled_scopes();
    /* A cell's body forwarded from the call stays the author's text, and sets as written. */
    /* A block with no option is a paragraph scope that changes nothing, as in source. */
    ok &= compare("block-bare", "\\block{one\n\ntwo \\strong{three}}", "\\gen",
                  "doc.block{body = doc.content{'one\\n\\ntwo ', doc.strong{'three'}}}", "Before.",
                  "After.", "s", 0);
    ok &= compare("forwarded", "\\table{\n\\row{a | \\cell{typed \\strong{text}}}\n\\row{c | d}\n}",
                  "\\forwarding{typed \\strong{text}}",
                  "doc.table{body = {doc.row{body = {'a', doc.cell{body = doc.forward(body)}}}, "
                  "doc.row{body = {'c', 'd'}}}}",
                  "Before.", "After.", "s", 0);

    /* A generated list numbers as the same list in source: its own `numbering:` and `start:`,
     * else the preamble's `for:` style's (LANGUAGE §8). */
    static const struct
    {
        const char *name, *options, *lua;
    } lists[] = {
        {"list-roman", "kind: numbered, numbering: roman",
         "kind = 'numbered', numbering = 'roman'"},
        {"list-format", "kind: numbered, numbering: \"({n:a})\", start: 3",
         "kind = 'numbered', numbering = '({n:a})', start = 3"},
        {"list-none", "kind: numbered, numbering: none", "kind = 'numbered', numbering = 'none'"},
        {"list-for-style", "kind: numbered", "kind = 'numbered'"},
    };

    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        char source[256], lua[256];
        snprintf(source, sizeof(source), "\\list(%s){\\item{One}\\item{Two}}", lists[i].options);
        snprintf(lua, sizeof(lua),
                 "doc.list{%s, body = {doc.item{body = 'One'}, doc.item{body = 'Two'}}}",
                 lists[i].lua);
        ok &= compare(lists[i].name, source, "\\gen", lua, "Before.", "After.", "s", 0);
    }
    /* `{p}` is the enclosing item's label: a generated item's, or, for a generated list in an
     * authored item, that item's own, not the last item one level up (LANGUAGE §12). */
    ok &= compare("list-parent",
                  "\\list(kind: numbered){\\item{One\\list(kind: numbered, numbering: "
                  "\"{p}{n:a}\"){\\item{x}\\item{y\\list(kind: numbered){\\item{z}}}}}"
                  "\\item{Two}}",
                  "\\gen",
                  "doc.list{kind = 'numbered', body = {doc.item{body = doc.content{'One', "
                  "doc.list{kind = 'numbered', numbering = '{p}{n:a}', body = {doc.item{body = "
                  "'x'}, doc.item{body = doc.content{'y', doc.list{kind = 'numbered', body = "
                  "{doc.item{body = 'z'}}}}}}}}}, doc.item{body = 'Two'}}}",
                  "Before.", "After.", "s", 0);
    ok &= compare("list-parent-authored",
                  "\\list(kind: numbered){\\item{One\n\n\\list(kind: numbered, numbering: "
                  "\"{p}-{n}\"){\\item{x}}}\\item{Two\n\n\\list(kind: numbered, numbering: "
                  "\"{p}-{n}\"){\\item{x}}}}",
                  "\\list(kind: numbered){\\item{One\n\n\\gen}\\item{Two\n\n\\gen}}",
                  "doc.list{kind = 'numbered', numbering = '{p}-{n}', body = {doc.item{body = "
                  "'x'}}}",
                  "Before.", "After.", "s", 0);
    /* A written list that a call puts in an item of its own nests there. */
    ok &= compare("list-forwarded",
                  "\\list(kind: numbered){\\item{\\list(kind: numbered, numbering: \"{p}{n:a}\"){"
                  "\\item{x}\\item{y}}\\list{\\item{z}}}}",
                  "\\holding{\\list(kind: numbered, numbering: \"{p}{n:a}\"){\\item{x}\\item{y}}"
                  "\\list{\\item{z}}}",
                  "doc.list{kind = 'numbered', body = {doc.item{body = doc.forward(body)}}}",
                  "Before.", "After.", "s", 0);
    /* A heading's number in its format, a style's `marker:` for a bullet, and in a note. */
    ok &= compare("list-heading",
                  "\\list(kind: numbered, numbering: \"{1}.{n}\"){\\item{x}\\item{y}}", "\\gen",
                  "doc.list{kind = 'numbered', numbering = '{1}.{n}', body = {doc.item{body = "
                  "'x'}, doc.item{body = 'y'}}}",
                  "\\heading(numbering: arabic){One}\n\n\\heading(numbering: arabic){Two}",
                  "After.", "s", 0);
    ok &= compare("list-marker", "\\list{\\item{One\\list{\\item{x}\\item{y\\list{\\item{z}}}}}}",
                  "\\gen",
                  "doc.list{body = {doc.item{body = doc.content{'One', doc.list{body = "
                  "{doc.item{body = 'x'}, doc.item{body = doc.content{'y', doc.list{body = "
                  "{doc.item{body = 'z'}}}}}}}}}}}",
                  "Before.", "After.", "s", 0);
    ok &= compare("list-in-note",
                  "a\\footnote{\\list(kind: numbered, start: 4){\\item{x}\\item{y}}} b", "\\gen",
                  "doc.content{doc.text('a'), doc.footnote{body = doc.list{kind = 'numbered', "
                  "start = 4, body = {doc.item{body = 'x'}, doc.item{body = 'y'}}}}, "
                  "doc.text(' b')}",
                  "Before.", "After.", "s", 0);
    /* In a line too: an inline command's note holds blocks as a written one does. */
    ok &= compare("list-in-inline-note", "a\\footnote{\\list{\\item{x}}\n\ny} b", "a\\gen-inline b",
                  "doc.footnote{body = doc.content{doc.list{body = {doc.item{body = 'x'}}}, 'y'}}",
                  "Before.", "After.", "s", 0);
    /* doc.verb and doc.verbatim are literal as a literal group is: spaces exact, and in a
     * listing each tab a tab and each line ending a break, a blank line no paragraph's end. */
    ok &= compare("verb", "\\verb{a  {b}\n\n x}", "\\gen", "doc.verb('a  {b}\\n\\n x')", "Before.",
                  "After.", "s", 0);
    ok &= compare("verbatim", "\\verbatim{line one\n  two  spaced\n\nfour\tfive}", "\\gen",
                  "doc.verbatim{'line one\\n  two  spaced\\n\\nfour\\tfive'}", "Before.", "After.",
                  "s", 0);
    /* doc.space and doc.newline are their source forms, ordinary spaces beside them merging. */
    ok &= compare("space-newline", "a \\newline b\\space(thin)c \\space(em) d\\space()e", "\\gen",
                  "doc.content{doc.text('a '), doc.newline(), doc.text(' b'), doc.space('thin'), "
                  "doc.text('c '), doc.space('em'), doc.text(' d'), doc.space(), doc.text('e')}",
                  "Before.", "After.", "s", 0);
    /* doc.format takes every OpenType property and tracking as source spells them. */
    ok &= compare("opentype",
                  "\\format(caps: small, digits: oldstyle, digit-spacing: tabular, kerning: none, "
                  "ligatures: false, fractions: true, stylistic-sets: [1, 3], tracking: 0.05em, "
                  "strike: true){Words 1/2 and 123}",
                  "\\gen",
                  "doc.format{caps = 'small', digits = 'oldstyle', digit_spacing = 'tabular', "
                  "kerning = 'none', ligatures = false, fractions = true, stylistic_sets = {1, 3}, "
                  "tracking = 0.05 * em, strike = true, body = 'Words 1/2 and 123'}",
                  "Before.", "After.", "s", 0);
    /* A colour by name prints as its ink: CMYK, Lab, a spot, a spot's tint, a built-in. */
    ok &= compare("named-colours",
                  "\\color(press){a} \\color(lab){b} \\color(gold){c} \\color(pale-gold){d} "
                  "\\color(registration){e}",
                  "\\gen",
                  "doc.content{doc.color{color = 'press', body = 'a'}, ' ', doc.color{color = "
                  "'lab', body = 'b'}, ' ', doc.color{color = 'gold', body = 'c'}, ' ', "
                  "doc.color{color = 'pale-gold', body = 'd'}, ' ', doc.format{color = "
                  "'registration', body = 'e'}}",
                  "Before.", "After.", "s", 0);
    /* doc.math and doc.equation are `\\( … \\)` and \\equation: the same notation set alike, an
     * equation numbered among the authored ones and referenced by its id. */
    ok &= compare("maths", "Area \\(\\pi r^2\\) and \\(\\frac{a}{b} \\leq \\sqrt{2}\\).", "\\gen",
                  "doc.content{'Area ', doc.math('\\\\pi r^2'), ' and ', doc.math{body = "
                  "'\\\\frac{a}{b} \\\\leq \\\\sqrt{2}'}, '.'}",
                  "Before.", "After.", "s", 0);
    /* In a prose script, set at the script's size, as maths written there. */
    ok &= compare("maths-in-script", "x^{\\(\\pi r\\)} y", "x^{\\gen-inline} y",
                  "doc.math('\\\\pi r')", "Before.", "After.", "s", 0);
    ok &= compare("equation",
                  "\\equation(mean, numbering: arabic){\\bar{x} = \\frac{1}{n}\\sum_{i=1}^{n} x_i "
                  "\\\\ &= y}",
                  "\\gen",
                  "doc.equation{'\\\\bar{x} = \\\\frac{1}{n}\\\\sum_{i=1}^{n} x_i \\\\\\\\ &= y', "
                  "id = 'mean', numbering = 'arabic'}",
                  "\\equation(first, numbering: arabic){a = b}",
                  "After \\ref(mean) and \\ref(first).", "s", 0);
    /* doc.quote, doc.tab, doc.page_count and doc.contents are \\quote, \\tab, \\page-count and
     * \\contents (LANGUAGE §9: one constructor per built-in text command). */
    ok &= compare("quote", "\\quote{Quoted \\strong{words}.}", "\\gen",
                  "doc.quote{'Quoted ', doc.strong{'words'}, '.'}", "Before.", "After.", "s", 0);
    ok &= compare("quote-styled", "\\quote(style: quoted){Quoted \\strong{words}.}", "\\gen",
                  "doc.quote{style = 'quoted', body = doc.content{'Quoted ', doc.strong{'words'}, "
                  "'.'}}",
                  "Before.", "After.", "s", 0);
    ok &=
        compare("tab", "\\block(tab-stops: [30mm]){a \\tab b\\tab()c}",
                "\\block(tab-stops: [30mm]){\\gen-inline}",
                "doc.content{'a ', doc.tab(), ' b', doc.tab(), 'c'}", "Before.", "After.", "s", 0);
    ok &= compare("strike-underline", "a \\strike{b} \\underline{c} d", "a \\gen-inline d",
                  "doc.content{doc.strike{'b'}, ' ', doc.underline{'c'}}", TEXT, TEXT, "s", 0);
    ok &= compare("nobreak", "a \\nobreak{kept words} d", "a \\gen-inline d",
                  "doc.nobreak{'kept words'}", TEXT, TEXT, "s", 0);
    ok &= compare("ref", "See \\ref(intro, show: title).", "See \\gen-inline.",
                  "doc.ref{target = 'intro', show = 'title'}", "\\heading(intro){Intro}", TEXT, "s",
                  0);
    /* Asked for the number of an unnumbered heading, written or generated alike, it is a
     * problem (2006), and the document is not written. */
    ok &= compare("ref-unnumbered", "See \\ref(intro).", "See \\gen-inline.",
                  "doc.ref{target = 'intro'}", "\\heading(intro){Intro}", TEXT, "s", 7);
    ok &= compare("page-count", "Pages: \\page-count() in all.", "Pages: \\gen-inline in all.",
                  "doc.page_count()", TEXT, TEXT, "s", 0);
    /* In a paginate's own text, the page of the line it is set on, on the first page and later. */
    ok &= compare("page-number",
                  "On page \\page-number().\n\n" TEXT_WORDS "\n\nAnd on page \\page-number().",
                  "On page \\gen-inline.\n\n" TEXT_WORDS "\n\nAnd on page \\gen-inline.",
                  "doc.page_number()", "Before.", "After.", "s, height: 3in", 0);
    /* One call returning two fields and the text between them: each field the page of its own
     * line, not of its call's first text. */
    ok &= compare("page-numbers-one-call",
                  "On page \\page-number().\n\n" TEXT_WORDS "\n\nAnd on page \\page-number().",
                  "\\gen",
                  "doc.content{'On page ', doc.page_number(), '.\\n\\n" TEXT_WORDS
                  "\\n\\nAnd on page ', doc.page_number(), '.'}",
                  "Before.", "After.", "s, height: 3in", 0);
    /* A call's fields count within that call: another call's field between its first and last
     * (a forwarded body holding one) takes none of their places, the last a page later. */
    ok &= compare("page-numbers-nested",
                  "A \\page-number() \\page-number() " TEXT_WORDS " Z \\page-number().",
                  "\\forward-inline{\\gen-inline " TEXT_WORDS "}.",
                  "body and doc.content{'A ', doc.page_number(), ' ', doc.forward(body), ' Z ', "
                  "doc.page_number()} or doc.page_number()",
                  "Before.", "After.", "s, height: 3in", 0);
    static const char headings[] =
        "\\heading(first){One}\n\n\\heading(level: 2){Two}\n\n\\heading(level: 3){Three}\n\n"
        "\\table{\n\\row{a | b}\n\\caption{Readings}\n}";
    ok &= compare("contents", "\\contents(\\heading, depth: 2, page-numbers: true, style: toc)",
                  "\\gen",
                  "doc.contents{of = 'heading', depth = 2, page_numbers = true, style = 'toc'}",
                  "Before.", headings, "s", 0);
    ok &= compare("contents-default", "\\contents", "\\gen", "doc.contents()", "Before.", headings,
                  "s", 0);
    ok &= compare("contents-tables", "\\contents(\\table)", "\\gen", "doc.contents{of = 'table'}",
                  "Before.", headings, "s", 0);
    /* doc.footnote, doc.endnote and doc.endnotes are \\footnote, \\endnote and \\endnotes: marked,
     * numbered among the authored notes in their order and set where source sets them. */
    ok &= compare("footnote", "Text\\footnote{A note.} more.", "Text\\gen-inline more.",
                  "doc.footnote('A note.')", TEXT, TEXT, "s", 0);
    ok &= compare("footnote-options",
                  "a\\footnote{One.} b\\footnote(numbering: roman, start: 3, style: small-note, "
                  "mark-style: note-mark){Two \\emph{x}.} c\\footnote{Three.}",
                  "a\\footnote{One.} b\\gen-inline c\\footnote{Three.}",
                  "doc.footnote{numbering = 'roman', start = 3, style = 'small-note', mark_style = "
                  "'note-mark', body = doc.content{'Two ', doc.emph{'x'}, '.'}}",
                  "Before.", "After.", "s", 0);
    ok &= compare("footnote-forwarded", "Text\\footnote{typed \\strong{text}} more.",
                  "Text\\forward-inline{typed \\strong{text}} more.",
                  "doc.footnote{body = doc.forward(body)}", "Before.", "After.", "s", 0);
    ok &= compare("endnote",
                  "x\\endnote{E1.} y\\endnote(style: small-note){E2 \\strong{bold}.}\n\n\\endnotes",
                  "x\\endnote{E1.} y\\gen-inline\n\n\\endnotes",
                  "doc.endnote{style = 'small-note', body = doc.content{'E2 ', doc.strong{'bold'}, "
                  "'.'}}",
                  "Before.", "After.", "s", 0);
    /* One with nothing in it holds a line, as one holding a no-break space does. */
    ok &= compare("footnote-empty", "a\\footnote{\xC2\xA0} b\\footnote{Two.} c",
                  "a\\forward-inline{} b\\footnote{Two.} c",
                  "doc.footnote{body = doc.forward(body)}", "Before.", "After.", "s", 0);
    ok &= compare("footnote-empty-last", "a\\footnote{One.} b\\footnote{\xC2\xA0} c",
                  "a\\footnote{One.} b\\gen-inline c", "doc.footnote('')", "Before.", "After.", "s",
                  0);
    ok &= compare("endnote-empty", "a\\endnote{\xC2\xA0} b\\endnote{Two.} c\n\n\\endnotes",
                  "a\\forward-inline{} b\\endnote{Two.} c\n\n\\endnotes",
                  "doc.endnote{body = doc.forward(body)}", "Before.", "After.", "s", 0);
    ok &= compare("endnotes", "\\endnotes", "\\gen", "doc.endnotes()",
                  "x\\endnote{E1.} y\\endnote(style: small-note){E2.}", "After.", "s", 0);
    /* Two notes of one call, a note in a generated heading, cell and block, and notes on
     * several pages: numbered, set and tagged as source's. */
    ok &= compare("footnotes-one-call", "a\\footnote{One.}\\footnote{Two.} b", "a\\gen-inline b",
                  "doc.content{doc.footnote('One.'), doc.footnote('Two.')}", TEXT, TEXT, "s", 0);
    ok &= compare("footnote-heading", "\\heading{H\\footnote{N.}}", "\\gen",
                  "doc.heading{body = doc.content{'H', doc.footnote('N.')}}", "Before.", "After.",
                  "s", 0);
    ok &= compare("footnote-cell", "\\table{\\row{\\cell{C\\footnote{N.}}}}", "\\gen",
                  "doc.table{body = {doc.row{body = {doc.cell{body = doc.content{'C', "
                  "doc.footnote('N.')}}}}}}",
                  "Before.", "After.", "s", 0);
    ok &= compare("footnote-block", "\\block(align: end){Para\\footnote{N.} end.}", "\\gen",
                  "doc.block{align = 'end', body = doc.content{'Para', doc.footnote('N.'), "
                  "' end.'}}",
                  "Before.", "After.", "s", 0);
    static const char filler[] =
        "Some words of prose to fill the column, some words of prose to fill the column. ";
    char before[4096] = "", after[4096] = "";
    for (int i = 0; i < 24; ++i)
    {
        strcat(before, filler);
        strcat(after, filler);
        strcat(before, i % 8 == 3 ? "Before\\footnote{An earlier note.} " : "");
        strcat(after, i % 8 == 5 ? "After\\footnote{A later note.} " : "");
    }
    strcat(after, "\n\nEnd\\endnote{Last.}\n\n\\endnotes");
    ok &= compare("footnotes-pages", "x\\footnote{Its own note.} y\\endnote{Its endnote.}",
                  "x\\gen-inline y\\endnote{Its endnote.}", "doc.footnote('Its own note.')", before,
                  after, "s", 0);
    /* Maths in a generated heading's or caption's title, set and listed as source's. */
    ok &= compare("maths-heading", "\\heading(area){Area \\(\\pi r^2\\)}", "\\gen",
                  "doc.heading{id = 'area', body = doc.content{'Area ', doc.math('\\\\pi r^2')}}",
                  "\\contents", "See \\ref(area, show: title).", "s", 0);
    ok &= compare("maths-caption", "\\table{\n\\row{a | b}\n\\caption{Area \\(\\pi\\)}\n}", "\\gen",
                  "doc.table{body = {doc.row{body = {'a', 'b'}}, doc.caption{body = "
                  "doc.content{'Area ', doc.math('\\\\pi')}}}}",
                  "\\contents(\\table)", "After.", "s", 0);
    /* A list in a turned cell is refused alike (problem 3155). */
    ok &= compare("turn-refused",
                  "\\table{\n\\row{\\cell(rotation: 90deg){\\list{\\item{x}}} | y}\n}", "\\gen",
                  "doc.table{body = {doc.row{body = {doc.cell{rotation = 90, body = "
                  "doc.list{body = {doc.item{body = 'x'}}}}, 'y'}}}}",
                  "Before.", "After.", "s", 3);
    if (ok)
    {
        puts("PASS generated tables, lists and literals equal the same written in source");
    }
    return ok ? 0 : 1;
}
