/* A table built in Lua (doc.table, doc.row, doc.cell, doc.fr; LANGUAGE_12 §8, §9a) is the table
 * written in source: each pair below compiles through the shipped `litryn compile`, once with the
 * table in source and once with a \command returning it, and the two PDFs and the two facts files
 * must be the same bytes. Together the pairs write every option a table, row and cell take. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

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

static const char preamble[] =
    "\\let(ink: (r: 32, g: 40, b: 52))\n"
    "\\let(hairline: (paint: ink, width: 0.5pt))\n"
    "\\let(sand: (r: 230, g: 220, b: 190))\n"
    "\\style(table-head, font-weight: 700, stroke: (top: ink, bottom: hairline))\n"
    "\\style(rowish, font-size: 9pt, fill: ink)\n"
    "\\style(boxed, stroke: hairline)\n"
    "\\style(shaded, fill: sand, stroke: (bottom: ink))\n"
    "\\let(dawn: \\linear-gradient([sand, ink], angle: 90deg))\n"
    "\\style(for: \\list(kind: numbered), numbering: \"{n:I})\")\n"
    "\\style(for: \\list(kind: numbered, level: 3), numbering: \"{p}{n:a}\")\n"
    "\\let(press: (c: 10%, m: 80%, y: 0%, k: 5%), lab: (l: 40, a: 20, b: -30))\n"
    "\\let(gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 80%, k: 10%)))\n"
    "\\let(pale-gold: \\tint(gold, amount: 40%))\n";

/* Text filling columns, so a table spanning them has prose on both sides. */
#define TEXT "TEXT"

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
    /* Colours written as `(r:, g:, b:)` records wherever a paint stands: a fill, every other
     * row's fill, a line's paint, a whole line and an edge's line (task amendment 16). */
    {"rgb",
     "\\table(fill: (r: 250, g: 245, b: 230), alternate-fill: (r: 230, g: 240, b: 250), stroke: "
     "(top: (r: 200, g: 0, b: 0), bottom: (paint: (r: 0, g: 90, b: 160), width: 1.5pt)), "
     "row-rule: (r: 120, g: 120, b: 120), column-rule: (paint: (r: 0, g: 128, b: 0), width: "
     "0.5pt)){\n\\row(stroke: (bottom: (r: 10, g: 20, b: 30))){a | b}\n\\row{\\cell(fill: (r: 255, "
     "g: 0, b: 255), stroke: (paint: (r: 0, g: 0, b: 0), width: 2pt)){c} | d}\n\\row{e | f}\n}",
     "doc.table{fill = {r = 250, g = 245, b = 230}, alternate_fill = {r = 230, g = 240, b = 250}, "
     "stroke = {top = {r = 200, g = 0, b = 0}, bottom = {paint = {r = 0, g = 90, b = 160}, width "
     "= 1.5 * pt}}, row_rule = {r = 120, g = 120, b = 120}, column_rule = {paint = {r = 0, g = "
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
     "doc.emph{body = 'it'}, doc.link{to = 'https://example.org', body = 'link'}}}, "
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
     "round), bottom: none, left: (paint: ink, join: bevel, align: inside))){\n"
     "\\row{\\cell(corner: (top-left: 1pt, top-right: 2pt, bottom-right: 3pt, bottom-left: "
     "4pt), inset: (top: 1pt, right: 2pt, bottom: 3pt, left: 4pt), stroke: none){a} | b}\n"
     "}",
     "doc.table{width = 100 * mm, stroke = {top = {paint = 'ink', width = 2 * pt, dash = {3 * "
     "pt, 1 * pt}, cap = 'round'}, bottom = 'none', left = {paint = 'ink', join = 'bevel', "
     "align = 'inside'}}, body = {doc.row{body = {doc.cell{corner = {top_left = 1 * pt, "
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
             "\"%s\" compile \"%s/%s.litryn\" -o \"%s/%s.%s\" --font-dir \"%s/tests/fonts/tinos\" "
             "--math-font \"%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf\" "
             "--evaluate >/dev/null 2>&1",
             litryn, work, name, work, name, ext, root, root);
    const int status = system(command);
    return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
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
                           "%s\\command(gen, returns: blocks){ return %s }\n"
                           "\\command(forwarding, takes: inline, returns: blocks){ return %s }\n"
                           "\\paginate(%s){\n%s\n\n%s\n\n%s\n}\n",
                           preamble, lua, lua, paginate, strcmp(before, TEXT) ? before : filler,
                           body, strcmp(after, TEXT) ? after : filler);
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

/* Colour and list inputs (LANGUAGE_12 §12 "Inputs") print as source naming the same colours: a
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

/* A library's outlines (LANGUAGE_12 §12 "Names"): drawn, joining a boolean, clipping a group,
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
        "align: inside))\n  \\",
        "(x: 10mm, y: 40mm, fill: (r: 0, g: 120, b: 0), stroke: (paint: black, width: 1pt, "
        "align: outside))\n  \\",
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

/* An artwork's colour and paint inputs (LANGUAGE_12 §3) print as the artwork written with the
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

/* Lua-valued calls in options (LANGUAGE_12 §9a): a margin, a frame's place and size and a number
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

int main(int argc, char **argv)
{
    if (argc != 4)
    {
        fprintf(stderr, "usage: %s LITRYN SOURCE_ROOT WORK_DIRECTORY\n", argv[0]);
        return 2;
    }
    litryn = argv[1];
    root = argv[2];
    work = argv[3];
    bool ok = true;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        const pair *p = &pairs[i];
        ok &= compare(p->name, p->source, "\\gen", p->lua, p->before ? p->before : "Before.",
                      p->after ? p->after : "After.", p->paginate ? p->paginate : "s", 0);
    }
    ok &= long_table();
    ok &= colour_inputs();
    ok &= library_outlines();
    ok &= artwork_paint_inputs();
    ok &= lua_valued_options();
    ok &= mixed_tables();
    /* A cell's body forwarded from the call stays the author's text, and sets as written. */
    ok &= compare("forwarded", "\\table{\n\\row{a | \\cell{typed \\strong{text}}}\n\\row{c | d}\n}",
                  "\\forwarding{typed \\strong{text}}",
                  "doc.table{body = {doc.row{body = {'a', doc.cell{body = doc.forward(body)}}}, "
                  "doc.row{body = {'c', 'd'}}}}",
                  "Before.", "After.", "s", 0);

    /* A generated list numbers as the same list in source: its own `numbering:` and `start:`,
     * else the preamble's `for:` style's (LANGUAGE_12 §8). */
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
     * authored item, that item's own, not the last item one level up (LANGUAGE_12 §12). */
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
    /* doc.verb and doc.verbatim are literal as a literal group is: spaces exact, and in a
     * listing each tab a tab and each line ending a break, a blank line no paragraph's end. */
    ok &= compare("verb", "\\verb{a  {b}\n\n x}", "\\gen", "doc.verb('a  {b}\\n\\n x')", "Before.",
                  "After.", "s", 0);
    ok &= compare("verbatim", "\\verbatim{line one\n  two  spaced\n\nfour\tfive}", "\\gen",
                  "doc.verbatim{'line one\\n  two  spaced\\n\\nfour\\tfive'}", "Before.", "After.",
                  "s", 0);
    /* doc.space and doc.newline are their source forms, ordinary spaces beside them merging. */
    ok &= compare("space-newline", "a \\newline b\\space(thin)c \\space(em) d\\space{}e", "\\gen",
                  "doc.content{doc.text('a '), doc.newline(), doc.text(' b'), doc.space('thin'), "
                  "doc.text('c '), doc.space('em'), doc.text(' d'), doc.space(), doc.text('e')}",
                  "Before.", "After.", "s", 0);
    /* doc.format takes every OpenType property and tracking as source spells them. */
    ok &=
        compare("opentype",
                "\\format(caps: small, figures: oldstyle, figure-spacing: tabular, kerning: none, "
                "ligatures: false, fractions: true, stylistic-sets: [1, 3], tracking: 0.05em, "
                "strike: true){Words 1/2 and 123}",
                "\\gen",
                "doc.format{caps = 'small', figures = 'oldstyle', figure_spacing = 'tabular', "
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
    ok &= compare("equation",
                  "\\equation(mean, numbering: arabic){\\bar{x} = \\frac{1}{n}\\sum_{i=1}^{n} x_i "
                  "\\\\ &= y}",
                  "\\gen",
                  "doc.equation{'\\\\bar{x} = \\\\frac{1}{n}\\\\sum_{i=1}^{n} x_i \\\\\\\\ &= y', "
                  "id = 'mean', numbering = 'arabic'}",
                  "\\equation(first, numbering: arabic){a = b}",
                  "After \\ref(mean) and \\ref(first).", "s", 0);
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
