/* What the language service answers at a caret (app/language_service.h): what it offers there, what
 * it says of the name under it and of the call that is being written, each worked out by hand; and
 * in the examples, that it offers every name they have where they have it. */
#include "example_documents.h"
#include "language_desk.h"
#include "language_meaning.h"
#include "platform.h"

#include <stdarg.h>

/* A text of the file at `path`, "" for none, with the line of its byte `at` written last, its
 * document read before: what that declares is known in an editor while a call is not whole yet. */
static void sit_down_writing(desk *d, const char *path, const char *text, size_t at)
{
    char before[1024];
    size_t start = at;
    bool made = false;
    while (start && text[start - 1] != '\n')
    {
        --start;
    }
    const size_t length = strcspn(text + start, "\n");
    CHECK((size_t)snprintf(before, sizeof(before), "%.*s%s", (int)start, text,
                           text + start + length) < sizeof(before));
    sit_down(d, path, before, strlen(before));
    (void)document_of(d);
    const litryn_source_edit line = {
        .start = start, .insert = text + start, .insert_length = length};
    CHECK(litryn_language_workspace_edit(&d->workspace, d->file, &line, length ? 1 : 0, &made) ==
          LITRYN_OK);
}

/* A string of an answer onto the end of `out`. */
static void add_member(const litryn_json *json, size_t object, const char *name, litryn_vector *out)
{
    CHECK(litryn_json_text(json, litryn_json_member(json, object, name), out) == LITRYN_OK);
}

/* What is offered at `at`: each label on a line of its own. An offer with nothing to say of itself
 * has no `detail`, rather than an empty one. */
static litryn_vector offered(desk *d, size_t at)
{
    litryn_vector body;
    litryn_vector out;
    litryn_json json = ask(d, "textDocument/completion", at, &body);
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const size_t items = litryn_json_member(&json, 0, "items");
    CHECK(litryn_json_kind_of(&json, items) == LITRYN_JSON_ARRAY);
    for (size_t item = litryn_json_first(&json, items); item != LITRYN_JSON_NONE;
         item = litryn_json_next(&json, items, item))
    {
        add_member(&json, item, "label", &out);
        CHECK(litryn_vector_append(&out, "\n", 1) == LITRYN_OK);
        CHECK(!litryn_json_is(&json, litryn_json_member(&json, item, "detail"), ""));
    }
    CHECK(litryn_vector_append(&out, "", 1) == LITRYN_OK);
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
    return out;
}

/* Whether `name`, or that after a backslash, is a line of `lines`. */
static bool has_line(const char *lines, const char *name)
{
    const size_t length = strlen(name);
    for (const char *line = lines; *line; line = strchr(line, '\n') + 1)
    {
        const char *at = line + (*line == '\\');
        if (!strncmp(at, name, length) && at[length] == '\n')
        {
            return true;
        }
    }
    return false;
}

/* A text, a bar where the caret is, and what is answered there. */
typedef struct expected
{
    const char *text, *answer;
} expected;

/* What is offered: these labels, `_` for a space in one, one after another though there may be
 * others among them; none called as one after a `-`; and nothing else where the list ends in a
 * dot. */
static const expected offers[] = {
    /* Where nothing is. */
    {"|", "."},
    {"\\paginate(a){wo|rd}", "."},
    {"\\paginate(a){\\(x + \\al|pha\\)}", "."},
    {"\\nosuch(|)", "."},
    {"\\let(|)", "."},
    {"\\artwork(a, inputs: (|)){}", "."},
    /* The objects that stand with a line, and once one's name and a dot stand, its points. */
    {"\\page(a){\\rectangle(one)\\group{\\ellipse(two)}\\line(own, from: |, to: one)}"
     "\\page(b){\\ellipse(three)}",
     "one two."},
    {"\\artwork(a){\\rectangle(id: one)\\group{\\group{\\line(from: one, to: t|)}}"
     "\\frame(two){x}}",
     "one two -three"},
    {"\\paginate(a){\\figure{\\group{\\frame(ebb){x}\\frame(slack){y}\\line(from: ebb.|)}}}",
     "ebb.top-right ebb.left ebb.center slack -ebb"},
    {"\\paginate(a){\\line(from: |)}", "."},
    {"\\style(a, stroke: (|))", "start end paint"},
    /* Commands, by where they may stand, a document's own first. */
    {"\\|", "document let style font use artwork command lua paginate page spread story include."},
    {"\\page(a){\\|}", "frame image rectangle ellipse line path group union intersect subtract."},
    {"\\paginate(a){\\|}",
     "heading emph strong list table page rectangle -item -frame -document -body"},
    {"\\paginate(a){\\strong{x \\|}}", "emph footnote rectangle -heading -table -page -item"},
    {"\\paginate(a){x\\footnote{\\|}}", "emph list -footnote -endnote -page"},
    {"\\paginate(a){\\list{\\|}}", "item."},
    {"\\paginate(a){\\table{\\|}}", "caption row."},
    {"\\paginate(a){\\table{\\row{\\|}}}", "strong cell -row -table -heading"},
    {"\\paginate(a){\\figure{\\|}}", "image rectangle caption -heading -frame"},
    {"\\page(a){\\path{\\|}}", "move to close."},
    {"\\page(a){\\union{\\|}}", "rectangle ellipse path union intersect subtract."},
    {"\\paginate(a, footer: {\\|}){}",
     "heading strong list endnote page-number -footnote -break -body"},
    {"\\artwork(a){\\frame(x: 0in){\\|}}", "body heading strong list endnote -footnote -item"},
    {"\\let(o: \\ellipse(width: 1in, height: 1in), s: \"x\", n: 2, l: 2pt)\n\\page(a){\\|}",
     "o frame -s -n -l"},
    {"\\let(o: \\ellipse(width: 1in, height: 1in), s: \"x\", n: 2, l: 2pt)\n\\paginate(a){\\|}",
     "n s heading -o -l"},
    {"\\let(o: \\ellipse(width: 1in, height: 1in))\n\\page(a){\\union{\\|}}", "o rectangle"},
    {"\\artwork(card, inputs: (who: string, w: 2in)){\\frame(x: 0in, y: 0in, width: w, height: "
     "1in){\\|}}",
     "who body -w -card"},
    /* The options of a command, but for those it has. */
    {"\\paginate(a){\\break(|)}", "column frame page left right kind."},
    {"\\paginate(a){\\today(|)}", "format."},
    {"\\page(a, width: 3in, |)", "size margin height bleed -width -rows"},
    {"\\page(a, wi|dth: 3in)", "width height"},
    {"\\paginate(a){\\heading(|)}", "level numbering style font-size align"},
    {"\\artwork(card, inputs: (who: string)){\\rectangle(width: 1in, height: 1in)}\n"
     "\\page(a){\\card(|)}",
     "who x y"},
    {"\\command(twice, inputs: (n: number), value: 2 * n)\n\\page(a, width: \\twice(|))", "n."},
    /* The inputs of a declaration that a name half written in it keeps from being read, there and
     * where it is called. */
    {"\\command(lines, inputs: (count: integer, leading: 22pt), subject: c|, value: count * "
     "leading)",
     "count leading."},
    {"\\command(lines, inputs: (count: integer, leading: 22pt), value: count * le|)",
     "count leading."},
    {"\\command(lines, inputs: (count: integer, leading: 22pt, more), value: le|)",
     "count leading -more"},
    {"\\artwork(card, inputs: (w: 2in, who: string)){\\rectangle(width: wi|, height: w)}",
     "w -who"},
    {"\\command(k, inputs: (n: integer, w: 22pt, turn: 2 * 30deg, tone: (r: 9, g: 9, b: 9), tip: "
     "\\choice([bar, arrow])), subject: x)\n\\let(size: 3pt, tilt: 5deg, rust: (r: 200, g: 0, b: "
     "0))\n\\page(a, width: \\k(|))",
     "n w turn tone tip."},
    {"\\command(k, inputs: (n: integer, w: 22pt, turn: 2 * 30deg, tone: (r: 9, g: 9, b: 9), tip: "
     "\\choice([bar, arrow])), subject: x)\n\\let(size: 3pt, tilt: 5deg, rust: (r: 200, g: 0, b: "
     "0))\n\\page(a, width: \\k(w: |))",
     "size -tilt -rust"},
    {"\\command(k, inputs: (n: integer, w: 22pt, turn: 2 * 30deg, tone: (r: 9, g: 9, b: 9), tip: "
     "\\choice([bar, arrow])), subject: x)\n\\let(size: 3pt, tilt: 5deg, rust: (r: 200, g: 0, b: "
     "0))\n\\page(a, width: \\k(turn: |))",
     "tilt -size -rust"},
    {"\\command(k, inputs: (n: integer, w: 22pt, turn: 2 * 30deg, tone: (r: 9, g: 9, b: 9), tip: "
     "\\choice([bar, arrow])), subject: x)\n\\let(size: 3pt, tilt: 5deg, rust: (r: 200, g: 0, b: "
     "0))\n\\page(a, width: \\k(tone: |))",
     "rust -size -tilt"},
    {"\\command(k, inputs: (n: integer, w: 22pt, turn: 2 * 30deg, tone: (r: 9, g: 9, b: 9), tip: "
     "\\choice([bar, arrow])), subject: x)\n\\let(size: 3pt, tilt: 5deg, rust: (r: 200, g: 0, b: "
     "0))\n\\page(a, width: \\k(tip: |))",
     "bar arrow."},
    /* The parts of a record. */
    {"\\style(s, margin: (|))", "."},
    {"\\page(a, margin: (|))", "top right bottom left inside outside."},
    {"\\page(a, margin: (top: 1in, |))", "right bottom left inside outside."},
    {"\\page(a){\\line(stroke: (|))}", "paint width dash cap join start end r -position -top"},
    {"\\page(a){\\rectangle(stroke: (|))}",
     "top right bottom left paint width dash cap join position r -start"},
    {"\\style(s, stroke: (top: (|)))", "paint width dash cap join position r -top"},
    {"\\style(s, color: (|))", "r g b c m y k gray l a spot fallback."},
    {"\\style(s, color: (spot: \"Ink\", fallback: (|)))", "c m y k."},
    {"\\page(a){\\group(shadow: (|))}",
     "paint offset blur opacity r g b c m y k gray l a spot fallback."},
    {"\\page(a){\\group(shadow: (offset: (|)))}", "x y."},
    {"\\page(a, fill: \\linear-gradient([(|)]))", "paint at r"},
    {"\\style(for: \\heading(|))", "level."},
    {"\\style(for: \\list(|))", "level kind."},
    {"\\style(for: \\frame(|))", "."},
    /* The value of an option: its words, what the document declares, commands. */
    {"\\page(a){\\frame(column, x: 0in, y: 0in, width: 1in, height: 1in)}\n"
     "\\story(s, through: c|){x}",
     "column."},
    {"\\page(a){\\frame(one, x: 0in, y: 0in, width: 1in, height: 1in)}\n"
     "\\story(s, through: [|]){x}",
     "one."},
    /* Frames no story runs through yet, on pages written in texts: on lines of its own, in a
     * paragraph, in a block, in a body on one line, and in a second text. */
    {"\\paginate(a){\nOne.\n\n"
     "\\page(p){\\frame(one, x: 0in, y: 0in, width: 1in, height: 1in)}\n\n"
     "Two \\page(q){\\frame(two, x: 0in, y: 0in, width: 1in, height: 1in)} more.\n\n"
     "\\block{Three.\n\n\\page(r){\\frame(three, x: 0in, y: 0in, width: 1in, height: 1in)}}\n}\n"
     "\\story(s, through: [|]){x}",
     "one three two."},
    {"\\paginate(a){One.}\n"
     "\\paginate(b){Two \\page(p){\\frame(one, x: 0in, y: 0in, width: 1in, height: 1in)} more.}\n"
     "\\story(s, through: [|]){x}",
     "one."},
    /* What is declared behind a body still open lies in its text. */
    {"\\paginate(a){One.\n\n\\block{Two.\n}\n"
     "\\style(quiet, italic: true)\n"
     "\\page(p){\\frame(one, x: 0in, y: 0in, width: 1in, height: 1in)}\n"
     "\\story(b, through: [|]){x}",
     "one."},
    {"\\paginate(a){One.\n\n\\block{Two.\n}\n"
     "\\style(quiet, italic: true)\n"
     "\\story(b){\\format(|){x}}",
     "quiet"},
    {"\\style(s, align: |)", "start justify center end -true -s"},
    {"\\style(s, hyphenate: |)", "true false."},
    {"\\style(s, hyphenate-across: |)", "true false spread."},
    {"\\style(for: |)", "\\heading \\list \\header \\footer -\\page"},
    {"\\style(for: \\|)", "heading list header footer -page"},
    {"\\style(note)\n\\style(s, base: |)", "note."},
    {"\\let(rust: (r: 200, g: 0, b: 0), gap: 4mm)\n\\style(s, color: |)",
     "rust black white paper registration red gray \\tint -gap"},
    {"\\let(rust: (r: 200, g: 0, b: 0), gap: 4mm, half: 50%)\n\\page(a, width: |)", "gap."},
    {"\\let(lines: 3, gap: 4mm)\n\\page(a, width: lines * |)", "gap lines."},
    {"\\let(o: \\ellipse(width: 1in, height: 1in))\n\\page(a){\\group(clip: |)}",
     "o bounds \\rectangle \\ellipse \\path -\\frame"},
    {"\\page(a){\\group(clip: \\rectangle(|))}", "corner x y width height."},
    {"\\let(pen: (cap: |))", "butt round square."},
    {"\\let(rust: (r: 200, g: 0, b: 0))\n\\let(rules: (top: |))", "rust black \\tint -true"},
    {"\\artwork(a, inputs: (tone: |)){\\rectangle(width: 1in, height: 1in)}",
     "length color string \\choice black red"},
    {"\\artwork(a, inputs: (tip: \\choice([none, arrow]), on: true)){\n"
     "\\line(to: (x: 1in, y: 0in), stroke: (end: |))}",
     "tip none arrow triangle circle bar."},
    {"\\paginate(a){\\heading(id: one){x}\n\n\\ref(|)}", "a one \\heading \\title show"},
    {"\\let(rust: (r: 200, g: 0, b: 0))\n\\style(s, underline: |)", "rust true false black white"},
    {"\\document(layers: [front, back], default-layer: back)\n"
     "\\page(a){\\rectangle(width: 1in, height: 1in, layer: |)}",
     "back front."},
    /* As it is being written, when the document has none for want of its default: in
     * examples/spread.litryn. */
    {"\\document(bleed: 3mm, layers: [art, text, notes], default-layer: t|)", "art notes text."},
    /* A line written to its end only: the next one is no sum with it. In
     * examples/starters/letter-modern.litryn. */
    {"\\style(contact, color: muted)\n\\paginate(letter){\n\\block(c|\n"
     "+49 30 555 0147 \u00b7 jonas@albrecht.example}\n}",
     "contact style"},
    {"\\document(font-family: \"|\")", "Tinos"},
    {"\\style(s, math-font: |)", "STIX_Two_Math Fira_Math -Tinos"},
    /* A text of no file has no folder. */
    {"\\include(\"|\")", "."},
};

/* The same in a file of the folder examples/book, for the files a path there can lead to. */
static const expected files_offered[] = {
    {"\\include(\"|\")", "book.litryn chapters/."},
    {"\\include(\"|", "book.litryn chapters/."},
    {"\\include(\"chapters/|\")", "one.litryn two.litryn."},
    {"\\include(\"chapters/on|e.litryn\")", "one.litryn two.litryn."},
    {"\\include(\"none/|\")", "."},
    {"\\include(\"../|\")", "."},
    {"\\include(\"/|\")", "."},
    {"\\include(|)", "file."},
    {"\\use(book, file: \"|\")", "book.litryn chapters/."},
    {"\\page(a){\\image(\"|\")}", "chapters/."},
    {"\\font(\"Own\", file: \"|\")", "chapters/."},
};

/* Whether a line begins with name[0, length), `_` for a space, and is no longer. */
static bool is_line(const char *line, const char *name, size_t length)
{
    size_t i = 0;
    while (i < length && line[i] == (name[i] == '_' ? ' ' : name[i]))
    {
        ++i;
    }
    return i == length && line[i] == '\n';
}

/* Whether `lines` are what `answer` says of them. */
static bool as_offered(const char *lines, const char *answer)
{
    size_t wanted = 0;
    size_t given = 0;
    const char *line = lines;
    for (const char *end = answer, *name = answer; *end; name = end + (*end == ' '))
    {
        end = strchr(name, ' ') ? strchr(name, ' ') : name + strlen(name);
        const bool none = *name == '-';
        const bool last = !*end && end > name && end[-1] == '.';
        const size_t length = (size_t)(end - name) - none - last;
        const char *at = none ? lines : line;
        while (*at && !is_line(at, name + none, length))
        {
            at = strchr(at, '\n') + 1;
        }
        if (length && (none == (*at != 0)))
        {
            return false;
        }
        line = none || !*at ? line : strchr(at, '\n') + 1;
        wanted += length && !none;
        if (last)
        {
            for (const char *all = lines; *all; all = strchr(all, '\n') + 1)
            {
                ++given;
            }
            return given == wanted;
        }
    }
    return true;
}

/* How many of these are not offered so in a text of the file at `path`, "" for none. */
static size_t offered_else(const char *path, const expected *rows, size_t count)
{
    size_t wrong = 0;
    for (size_t i = 0; i < count; ++i)
    {
        char text[1024];
        desk d;
        const size_t at = cut_bar(rows[i].text, text, sizeof(text));
        sit_down_writing(&d, path, text, at);
        litryn_vector lines = offered(&d, at);
        if (!as_offered(lines.data, rows[i].answer))
        {
            for (char *c = lines.data; *c; ++c)
            {
                *c = (char)(*c == '\n' ? ' ' : *c);
            }
            fprintf(stderr, "%s\n  expected %s\n  offered  %.900s\n", rows[i].text, rows[i].answer,
                    (const char *)lines.data);
            ++wrong;
        }
        litryn_vector_destroy(&lines);
        stand_up(&d);
    }
    return wrong;
}

static void test_offers(void)
{
    const size_t few = sizeof(files_offered) / sizeof(*files_offered);
    const size_t all = sizeof(offers) / sizeof(*offers);
    const size_t wrong = offered_else("", offers, all);
    CHECK(offered_else(LITRYN_TEST_ROOT "/examples/book/new.litryn", files_offered, few) + wrong ==
          0);
    printf("PASS %zu lists of offers are as worked out by hand\n", all + few);
}

/* What is said at the bar of `text`: of a name, the word it is said of in quotes and then a line
 * each; of a call, how it goes and after `|` the option the bar is in. `/` stands for the empty
 * line between two paragraphs; "" where nothing is said. */
typedef struct said
{
    const char *text, *answer;
} said;

static const said names_said[] = {
    /* Commands. */
    {"\\paginate(a){\\head|ing{x}}",
     "\"heading\" \\heading(id, \u2026) / A heading, which contents and references can pick up. / "
     "For example, \\heading(costs, level: 2){Costs}"},
    {"\\paginate(a){\\heading|{x}}",
     "\"heading\" \\heading(id, \u2026) / A heading, which contents and references can pick up. / "
     "For example, \\heading(costs, level: 2){Costs}"},
    {"\\paginate(a){x\\nob|reak{y}}",
     "\"nobreak\" \\nobreak / Keeps words on one line. / For example, \\nobreak{12 kg}"},
    {"\\page(a, fill: \\ti|nt(red, amount: 40%))",
     "\"tint\" \\tint(color, amount: \u2026, \u2026) / A lighter share of a colour. / For example, "
     "\\tint(black, amount: 25%)"},
    {"\\style(for: \\head|ing(level: 1))",
     "\"heading\" \\heading(\u2026) / A heading, "
     "which contents and references can pick up. / For example, \\heading(costs, level: 2){Costs}"},
    {"\\lu|a{x}",
     "\"lua\" \\lua / Lua functions that the document's own commands share. / For example, "
     "\\lua{function double(n) return 2 * n end} / Lua is not run here. "
     "It is run where the document is made into pages, once whoever makes them trusts it."},
    {"\\paginate(a){\\nosu|ch}", ""},
    {"\\paginate(a){some te|xt}", ""},
    {"some te|xt", ""},
    /* What a document declares. */
    {"\\command(twice, inputs: (n: number), value: 2 * n)\n\\page(a, width: \\tw|ice(n: 2))",
     "\"twice\" \\twice(n: \u2026): number"},
    {"\\command(inset, inputs: (steps: 1), returns: length){}\n\\page(a, width: \\in|set())",
     "\"inset\" \\inset(steps: \u2026): length"},
    {"\\let(ga|p: 3mm)", "\"gap\" gap: length / 3mm"},
    {"\\let(rust: (r: 200, g: 0, b: 0))\n\\style(s, color: ru|st)",
     "\"rust\" rust: colour / (r: 200, g: 0, b: 0)"},
    {"\\let(ru|st: (r: 200, g: 0, b: 0))", "\"rust\" rust: colour / (r: 200, g: 0, b: 0)"},
    {"\\style(note, italic: true)\n\\paginate(a){\\block(style: no|te){x}}",
     "\"note\" note: style"},
    {"\\paginate(a){\\heading(id: one){One}\n\n\\ref(on|e)}", "\"one\" one: element / One"},
    {"\\artwork(card, inputs: (who: \"x\")){\\frame(x: 0in, y: 0in, width: 1in, height: "
     "1in){\\wh|o}}",
     "\"who\" who / Takes a text in quotes. / Default: \"x\"."},
    /* An input there goes before what the document calls so. */
    {"\\let(who: \"y\")\n\\artwork(card, inputs: (who: \"x\")){\\frame(width: 1in, height: "
     "1in){\\wh|o}}",
     "\"who\" who / Takes a text in quotes. / Default: \"x\"."},
    {"\\artwork(card, inputs: (title: \"x\")){\\frame{\\ref(a, show: ti|tle)}}",
     "\"title\" show / What to write of the target: its label, number, title or page. / Takes "
     "label, number, title, label-title or page: what a reference shows of its target; label when "
     "omitted. / Default: label."},
    {"\\artwork(card, inputs: (pic: \"x\")){\\image(\"p|ic\")}",
     "\"pic\" file / The picture to place, a file of the project. / Takes a String, the subject: a "
     "relative project path ending in .png, .jpg, .jpeg, .tif, .tiff, .pdf or .svg, leaving "
     "neither the project nor a link. / It is required."},
    /* A type's name goes before one of the document's, but it is none in a product. */
    {"\\let(angle: 30deg)\n\\artwork(card, inputs: (turn: ang|le)){}",
     "\"angle\" inputs.turn / What the name stands for. / Takes a quantity expression over "
     "numbers, angles and other shared values; em and percent stay unresolved until a field reads "
     "them; a string or a number, shown as text where its name is written as a command; a record, "
     "its fields read as name.field; a list; or a geometry call, an outline drawn by writing its "
     "name as a command. / It is required."},
    {"\\let(angle: 30deg)\n\\artwork(card, inputs: (turn: 2 * ang|le)){}",
     "\"angle\" angle: angle / 30deg"},
    /* Options, by the whole path of a part. */
    {"\\paginate(a){\\heading(le|vel: 2){x}}",
     "\"level\" level / How deep the heading is: 1 for a chapter, 2 for a section, down to 6. / "
     "Takes a whole number from 1 to 6. / Default: 1."},
    {"\\page(a, margin: (to|p: 1in))",
     "\"top\" margin.top / The length at the top edge. / Takes a nonnegative absolute Length. / "
     "Default: what the option is there when it is left out."},
    {"\\page(a){\\line(stroke: (ca|p: round))}", "\"cap\" stroke.cap / How the ends of the line "
                                                 "look. / Takes butt, round or square. / Default: "
                                                 "butt."},
    {"\\style(for: \\list(ki|nd: numbered))",
     "\"kind\" kind / Only those with bullets, or only those with numbers. / Takes bulleted or "
     "numbered; of either kind when omitted. / Default: of either kind."},
    {"\\page(a, no-such|: 1in)", ""},
    {"\\nosuch(wid|th: 1in)", ""},
    /* A value: the option it is given to, unless it is a name of the document's. */
    {"\\paginate(a){\\heading(level: 2|){x}}", "level / How deep the heading is: 1 for a chapter, "
                                               "2 for a section, down to 6. / Takes a whole "
                                               "number from 1 to 6. / Default: 1."},
    {"\\paginate(a){\\heading(level: 1){x} \\ref(a, show: ti|tle)}",
     "\"title\" show / What to write of the target: its label, number, title or page. / Takes "
     "label, "
     "number, title, label-title or page: what a reference shows of its target; label when "
     "omitted. / Default: label."},
};

static const said calls_said[] = {
    {"\\paginate(a){x |}", ""},
    {"x |", ""},
    {"\\nosuch(|)", ""},
    {"\\style(for: \\heading(|))",
     "\\heading(\u2026) / A heading, which contents and references can pick up."},
    {"\\style(for: \\heading(level: |))",
     "\\heading(level: \u2026) / A heading, which contents and references can pick up. | level: "
     "\u2026 / Only those that deep: for: \\heading(level: 2). / Takes a whole number from 1 to 6; "
     "of any level when omitted. / Default: of any level."},
    {"\\paginate(a){\\heading(level: |){x}}", "\\heading(id, level: \u2026, \u2026) / A heading, "
                                              "which contents and references can pick up. | "
                                              "level: \u2026 / How deep the heading is: 1 for a "
                                              "chapter, 2 for a section, down to 6. / Takes a "
                                              "whole number from 1 to 6. / Default: 1."},
    {"\\page(a, margin: (top: 1|in))",
     "\\page(id, margin: \u2026, \u2026) / One page designed by hand, holding frames, pictures and "
     "shapes. | margin: \u2026 / The length at the top edge. / Takes a nonnegative absolute "
     "Length. / "
     "Default: what the option is there when it is left out."},
    {"\\page(a, fill: \\tint(|))",
     "\\tint(color, amount: \u2026, \u2026) / A lighter share of a colour. | "
     "color / The colour, by name or by its parts. / Takes a colour, the subject: a built-in or "
     "declared one's name, a record of its parts, or its parts written in its place. / It is "
     "required, or the colour's parts."},
    {"\\page(a, fill: \\tint(red, |))",
     "\\tint(color, amount: \u2026, \u2026) / A lighter share of a colour."},
    {"\\page(a, fill: \\tint(red, amount: 4|0%))",
     "\\tint(color, amount: \u2026, \u2026) / A lighter share of a colour. | amount: \u2026 / How "
     "much of "
     "the "
     "colour is left: 100% is all of it. / Takes a Ratio from 0% to 100%: how much of the colour "
     "is "
     "left. / It is required."},
    {"\\command(twice, inputs: (n: number), value: 2 * n)\n\\page(a, width: \\twice(|))",
     "\\twice(n: \u2026)"},
    {"\\artwork(card, inputs: (who: string, tone: \\choice([red, blue]))){\\rectangle(width: 1in, "
     "height: 1in)}\n\\page(a){\\card(tone: |)}",
     "\\card(who: \u2026, tone: \u2026, \u2026) | tone: \u2026 / Takes one of: red, blue. / "
     "Default: "
     "red."},
    {"\\command(due, inputs: (when: \\choice([now, later]))){return \"\"}\n"
     "\\paginate(a){\\due(when: la|ter)}",
     "\\due(when: \u2026) | when: \u2026 / Takes one of: now, later. / Default: now."},
};

/* The text of an answer's documentation `at` onto the end of `out`, ` / ` for an empty line. */
static void add_said(const litryn_json *json, size_t at, litryn_vector *out)
{
    litryn_vector text;
    if (at == LITRYN_JSON_NONE)
    {
        return;
    }
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_member(json, at, "value", &text);
    CHECK(litryn_vector_append(&text, "", 1) == LITRYN_OK);
    for (const char *from = text.data; from;)
    {
        const char *gap = strstr(from, "\n\n");
        CHECK(litryn_vector_append(out, from, gap ? (size_t)(gap - from) : strlen(from)) ==
              LITRYN_OK);
        CHECK(!gap || litryn_vector_append(out, " / ", 3) == LITRYN_OK);
        from = gap ? gap + 2 : NULL;
    }
    litryn_vector_destroy(&text);
}

/* What is said of the name at `at`. */
static void say_name(desk *d, size_t at, litryn_vector *out)
{
    litryn_vector body;
    size_t ends[2];
    litryn_json json = ask(d, "textDocument/hover", at, &body);
    const size_t range = litryn_json_member(&json, 0, "range");
    for (size_t i = 0; range != LITRYN_JSON_NONE && i < 2; ++i)
    {
        litryn_line_place place;
        CHECK(litryn_language_read_place(
            &json, litryn_json_member(&json, range, i ? "end" : "start"), &place));
        CHECK(litryn_line_index_byte(&d->file->text.lines, d->file->text.source, d->unit, place,
                                     ends + i) == LITRYN_OK);
    }
    if (range != LITRYN_JSON_NONE)
    {
        char word[64];
        CHECK(ends[0] <= at && at <= ends[1] && ends[1] - ends[0] < sizeof(word));
        CHECK(litryn_source_copy(d->file->text.source, litryn_source_revision(d->file->text.source),
                                 ends[0], ends[1] - ends[0], word) == LITRYN_OK);
        CHECK(litryn_vector_append(out, "\"", 1) == LITRYN_OK);
        CHECK(litryn_vector_append(out, word, ends[1] - ends[0]) == LITRYN_OK);
        CHECK(litryn_vector_append(out, "\" ", 2) == LITRYN_OK);
    }
    add_said(&json, litryn_json_member(&json, 0, "contents"), out);
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
}

/* What is said of the call at `at`. */
static void say_call(desk *d, size_t at, litryn_vector *out)
{
    litryn_vector body;
    litryn_json json = ask(d, "textDocument/signatureHelp", at, &body);
    const size_t calls = litryn_json_member(&json, 0, "signatures");
    const size_t call = calls == LITRYN_JSON_NONE ? calls : litryn_json_first(&json, calls);
    if (call != LITRYN_JSON_NONE)
    {
        const size_t documentation = litryn_json_member(&json, call, "documentation");
        const size_t options = litryn_json_member(&json, call, "parameters");
        const size_t option = litryn_json_first(&json, options);
        add_member(&json, call, "label", out);
        CHECK(documentation == LITRYN_JSON_NONE ||
              litryn_vector_append(out, " / ", 3) == LITRYN_OK);
        add_said(&json, documentation, out);
        if (option != LITRYN_JSON_NONE)
        {
            /* An editor marks the option in the call by what it is called. */
            const size_t start = out->length;
            add_member(&json, option, "label", out);
            CHECK(litryn_vector_append(out, "", 1) == LITRYN_OK);
            litryn_vector whole;
            CHECK(litryn_vector_init(&whole, litryn_allocator_system(), 1, 1) == LITRYN_OK);
            add_member(&json, call, "label", &whole);
            CHECK(litryn_vector_append(&whole, "", 1) == LITRYN_OK);
            CHECK(strstr(whole.data, (const char *)out->data + start) != NULL);
            litryn_vector_destroy(&whole);
            out->length = start;
            CHECK(litryn_vector_append(out, " | ", 3) == LITRYN_OK);
            add_member(&json, option, "label", out);
            CHECK(litryn_vector_append(out, " / ", 3) == LITRYN_OK);
            add_said(&json, litryn_json_member(&json, option, "documentation"), out);
        }
    }
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
}

/* Where the name at the bar of a text is declared: the line there with the name between `<` and
 * `>`, after the file's name when it is another; ` / ` before a second place. */
static const said places_said[] = {
    /* Values, by the name and by a part of it. */
    {"\\let(ink: black)\n\\page(a){\\rectangle(fill: i|nk)}", "\\let(<ink>: black)"},
    {"\\let(a: 1mm, b: 2 * |a)", "\\let(<a>: 1mm, b: 2 * a)"},
    {"\\let(pen: (paint: black, dash: [2pt]))\n\\page(a){\\line(stroke: pe|n)}",
     "\\let(<pen>: (paint: black, dash: [2pt]))"},
    {"\\let(pen: (paint: black, dash: [2pt]))\n\\page(a){\\line(stroke: (dash: pe|n.dash))}",
     "\\let(<pen>: (paint: black, dash: [2pt]))"},
    {"\\let(pen: (paint: black, dash: [2pt]))\n\\page(a){\\line(stroke: (dash: pen.|dash))}",
     "\\let(pen: (paint: black, <dash>: [2pt]))"},
    {"\\let(pen: (paint: black))\n\\page(a){\\line(stroke: (dash: pen.da|sh))}",
     "\\let(<pen>: (paint: black))"},
    /* Declared below, twice, or in a call that is not finished. */
    {"\\page(a){\\rectangle(fill: i|nk)}\n\\let(ink: black)", "\\let(<ink>: black)"},
    {"\\let(ink: black)\n\\let(ink: white)\n\\page(a){\\rectangle(fill: i|nk)}",
     "\\let(<ink>: black)"},
    {"\\let(ink: black, rust: )\n\\page(a){\\rectangle(fill: i|nk", "\\let(<ink>: black, rust: )"},
    /* Styles, artworks and commands, called or named. */
    {"\\style(note, italic: true)\n\\paginate(a){\\block(style: no|te){x}}",
     "\\style(<note>, italic: true)"},
    {"\\artwork(card){}\n\\page(a){\\ca|rd(x: 1in, y: 1in)}", "\\artwork(<card>){}"},
    {"\\artwork(card){}\n\\page(a, decorations: ca|rd){}", "\\artwork(<card>){}"},
    {"\\command(twice, inputs: (n: number), value: 2 * n)\n\\page(a, width: \\tw|ice(n: 2))",
     "\\command(<twice>, inputs: (n: number), value: 2 * n)"},
    /* An input: as an option, and in what declares it, before what the document calls so. */
    {"\\artwork(card, inputs: (who: \"x\")){}\n\\page(a){\\card(wh|o: \"y\")}",
     "\\artwork(card, inputs: (<who>: \"x\")){}"},
    {"\\command(twice, inputs: (n: number), value: 2 * |n)",
     "\\command(twice, inputs: (<n>: number), value: 2 * n)"},
    {"\\let(tone: black)\n\\artwork(a, inputs: (tone: red)){\\rectangle(fill: to|ne)}",
     "\\artwork(a, inputs: (<tone>: red)){\\rectangle(fill: tone)}"},
    {"\\let(tone: black)\n\\artwork(a, inputs: (tone: to|ne)){}", "\\let(<tone>: black)"},
    {"\\artwork(a, inputs: (who: \"x\")){\\frame(width: 1in, height: 1in){\\wh|o}}",
     "\\artwork(a, inputs: (<who>: \"x\")){\\frame(width: 1in, height: 1in){\\who}}"},
    /* Elements: those in an artwork are its own. */
    {"\\paginate(a){\\heading(one){One}\n\n\\ref(on|e)}", "\\paginate(a){\\heading(<one>){One}"},
    {"\\artwork(b){\\frame(one){x}}\n\\paginate(a){\\heading(one){One}}\n"
     "\\paginate(c){\\link(o|ne){y}}",
     "\\paginate(a){\\heading(<one>){One}}"},
    {"\\paginate(one){x}\n\\artwork(b){\\frame(one){\\ref(on|e)}}", "\\paginate(<one>){x}"},
    {"\\story(s, through: [f, |g]){x}\n\\page(a){\\frame(f) \\frame(g)}",
     "\\page(a){\\frame(f) \\frame(<g>)}"},
    {"\\let(one: black)\n\\paginate(one){\\ref(on|e)}", "\\paginate(<one>){\\ref(one)}"},
    {"\\let(one: black)\n\\paginate(one){\\color(on|e){x}}", "\\let(<one>: black)"},
    /* Layers, and each face of a family. */
    {"\\document(layers: [under, over])\n\\page(a){\\rectangle(layer: ov|er)}",
     "\\document(layers: [under, <over>])"},
    {"\\font(\"Own\", file: \"a.ttf\")\n\\font(\"Own\", file: \"b.ttf\")\n"
     "\\document(font-family: \"O|wn\")",
     "\\font(\"<Own>\", file: \"a.ttf\") / \\font(\"<Own>\", file: \"b.ttf\")"},
    /* Where it is declared. */
    {"\\let(pen: (pai|nt: black))", "\\let(pen: (<paint>: black))"},
    {"\\style(no|te, italic: true)", "\\style(<note>, italic: true)"},
    {"\\style(name: no|te)", "\\style(name: <note>)"},
    {"\\paginate(a){\\heading(id: on|e){x}}", "\\paginate(a){\\heading(id: <one>){x}}"},
    {"\\font(\"O|wn\", file: \"a.ttf\")", "\\font(\"<Own>\", file: \"a.ttf\")"},
    {"\\artwork(a, inputs: (wh|o: \"x\")){}", "\\artwork(a, inputs: (<who>: \"x\")){}"},
    /* What the language has, before a name that is spelled so, and what nothing declares. */
    {"\\artwork(b, inputs: (title: \"x\")){\\frame{\\ref(c, show: ti|tle)}}", ""},
    {"\\artwork(b, inputs: (pic: \"x\")){\\image(\"p|ic\")}", ""},
    {"\\paginate(a){\\head|ing{x}}", ""},
    {"\\paginate(a){\\heading(le|vel: 2){x}}", ""},
    {"\\let(title: 1mm)\n\\paginate(a){\\heading(b){x} \\ref(b, show: ti|tle)}", ""},
    {"\\let(angle: 30deg)\n\\artwork(a, inputs: (turn: ang|le)){}", ""},
    {"\\let(angle: 30deg)\n\\artwork(a, inputs: (turn: 2 * ang|le)){}", "\\let(<angle>: 30deg)"},
    {"\\page(a){\\rectangle(fill: re|d)}", ""},
    {"\\page(a){\\rectangle(fill: no|such)}", ""},
    {"\\artwork(card){}\n\\page(a){\\card(nosu|ch: 1)}", ""},
    {"\\let(ink: black)\n\\paginate(a){some i|nk}", ""},
    {"\\let(ink: \"black\")\n\\paginate(a){\\image(\"i|nk\")}", ""},
    {"|", ""},
};

/* The same in a letter that uses the library of examples/house-style, */
static const said library_places[] = {
    {"\\use(office, file: \"styles/house.litryn\")\n\\paginate(a, text-style: off|ice.body){x}",
     "\\use(<office>, file: \"styles/house.litryn\")"},
    {"\\use(office, file: \"styles/house.litryn\")\n\\paginate(a, text-style: office.le|ad){x}",
     "house.litryn \\style(<lead>, base: body, font-size: 15pt, leading: 19pt)"},
    {"\\use(office, file: \"styles/house.litryn\")\n\\page(a){\\rectangle(fill: "
     "office.masthead.i|nk)}",
     "house.litryn   masthead: (gap: 9pt, <ink>: rust),"},
    {"\\use(office, file: \"styles/house.litryn\")\n\\page(a){\\rectangle(fill: "
     "office.mast|head.ink)}",
     "house.litryn   <masthead>: (gap: 9pt, ink: rust),"},
    {"\\use(office, file: \"styles/house.litryn\")\n\\paginate(a){\\office.no|te{x}}",
     "house.litryn \\command(<note>, inputs: (kind: \"Note\"), takes: inline){"},
    {"\\use(office, file: \"styles/house.litryn\")\n\\paginate(a){\\office.note(ki|nd: \"x\"){x}}",
     "house.litryn \\command(note, inputs: (<kind>: \"Note\"), takes: inline){"},
    {"\\use(office, file: \"styles/ho|use.litryn\")",
     "house.litryn <>-- A project-local library: declarations only. Its documents reach these "
     "names "
     "through"},
    {"\\use(office, file: \"styles/no|ne.litryn\")", ""},
    {"\\use(office, file: \"styles/house.litryn\")\n\\paginate(a, text-style: lea|d){x}", ""},
};

/* and in a book whose chapters are in examples/book/chapters. */
static const said book_places[] = {
    {"\\include(\"chapters/one.litryn\")\n\\paginate(a){\\ref(fo|rd)}",
     "one.litryn \\heading(<ford>){The ford}"},
    {"\\include(\"chapters/one.litryn\")\n\\paginate(river){\\ref(riv|er)}",
     "one.litryn \\paginate(<river>){"},
    {"\\paginate(river){\\ref(riv|er)}\n\\include(\"chapters/one.litryn\")",
     "\\paginate(<river>){\\ref(river)}"},
    {"\\include(\"chapters/o|ne.litryn\")", "one.litryn <>-- Chapter one of the book in "
                                            "../book.litryn. Opened alone it composes by itself; "
                                            "in the book its"},
    /* One that includes itself is read once. */
    {"\\include(\"bo|ok.litryn\")", "<>\\include(\"book.litryn\")"},
    {"\\include(\"book.litryn\")\n\\paginate(a){\\ref(wei|r)}", ""},
};

/* A text with something wrong at the bar, and what each fix of the problems there comes to: what it
 * is called, then the text once it is made, or of another file its name and the line that is new.
 */
static const said fixes_said[] = {
    /* A command there is none of goes from round its text, or takes the name that is meant. */
    {"\\paginate(a){See the \\str|ogn(x: 1){narrows} here.}",
     "Remove the command and keep its text: \\paginate(a){See the narrows here.}\n"
     "Use \\strong: \\paginate(a){See the \\strong(x: 1){narrows} here.}\n"},
    {"\\paginate(a){a \\nos|uch{b \\emph{c} \\} d} e}",
     "Remove the command and keep its text: \\paginate(a){a b \\emph{c} \\} d e}\n"},
    {"\\paginate(a){x \\nos|uch y}", "Remove the command: \\paginate(a){x  y}\n"},
    {"\\paginate(a){x \\nos|uch(b: 1){ } y}", "Remove the command: \\paginate(a){x  y}\n"},
    /* Not one that has no end, nor what would read otherwise without its brackets; nor a text at
     * the root, where none stands. */
    {"\\paginate(a){x \\nos|uch{y", ""},
    {"\\paginate(a){x \\nos|uch[[a \\b c]] y}", ""},
    {"\\pagi|nat(a){x}", "Use \\paginate: \\paginate(a){x}\n"},
    /* Of one on lines of its own no line stays but its text's, as far in as it stood. */
    {"\\paginate(a){\n  One.\n\n  \\nos|uch(x: 1){\n    Two\n    three.\n  }\n\n  Four.\n}",
     "Remove the command and keep its text: "
     "\\paginate(a){\n  One.\n\n  Two\n  three.\n\n  Four.\n}\n"},
    {"\\paginate(a){\n  One.\n\n  \\nos|uch(x: 1)\n\n  Two.\n}",
     "Remove the command: \\paginate(a){\n  One.\n\n  Two.\n}\n"},
    /* What the document declares may be meant too, and in a value what gives one. */
    {"\\command(shout, takes: inline){ return body }\n\\paginate(a){\\shu|ot{x}}",
     "Remove the command and keep its text: "
     "\\command(shout, takes: inline){ return body }\n\\paginate(a){x}\n"
     "Use \\shout: \\command(shout, takes: inline){ return body }\n\\paginate(a){\\shout{x}}\n"},
    {"\\style(body, color: \\tn|it(black, 50%))\n\\paginate(a){\\block(body){x}}",
     "Use \\tint: \\style(body, color: \\tint(black, 50%))\n\\paginate(a){\\block(body){x}}\n"},
    /* An option goes with its separator, and the parentheses with the only one. */
    {"\\paginate(a){\\format(font-w|ieght: 700){Heavy.}}",
     "Remove the option: \\paginate(a){\\format{Heavy.}}\n"
     "Use font-weight: \\paginate(a){\\format(font-weight: 700){Heavy.}}\n"},
    {"\\paginate(a){\\block(leading: 14pt, bo|gus: \"x, y\", align: end){t}}",
     "Remove the option: \\paginate(a){\\block(leading: 14pt, align: end){t}}\n"},
    {"\\paginate(a){\\block(leading: 14pt, bo|gus: (x: 1)){t}}",
     "Remove the option: \\paginate(a){\\block(leading: 14pt){t}}\n"},
    {"\\page(p, width: 8in, height: 9in){\\rectangle(width: 1in, hi|eght: 1in)}",
     "Remove the option: \\page(p, width: 8in, height: 9in){\\rectangle(width: 1in)}\n"
     "Use height: \\page(p, width: 8in, height: 9in){\\rectangle(width: 1in, height: 1in)}\n"},
    /* A part of a record takes the name that is meant. */
    {"\\page(a){\\rectangle(width: 1in, height: 1in, stroke: (wi|dht: 2pt))}",
     "Use width: \\page(a){\\rectangle(width: 1in, height: 1in, stroke: (width: 2pt))}\n"
     "Use right: \\page(a){\\rectangle(width: 1in, height: 1in, stroke: (right: 2pt))}\n"},
    /* A style, a value, a colour, a word of an option, an id and a name in maths. */
    {"\\style(body, font-size: 11pt)\n\\paginate(a){\\block(bd|y){x}}",
     "Use body: \\style(body, font-size: 11pt)\n\\paginate(a){\\block(body){x}}\n"},
    {"\\let(gap: 4pt)\n\\paginate(a, margin: ga|pp){x}",
     "Use gap: \\let(gap: 4pt)\n\\paginate(a, margin: gap){x}\n"},
    {"\\let(accent: (r: 200, g: 0, b: 0))\n\\paginate(a){\\format(color: ac|ent){y}}",
     "Use accent: \\let(accent: (r: 200, g: 0, b: 0))\n\\paginate(a){\\format(color: "
     "accent){y}}\n"},
    {"\\paginate(a){\\format(color: bl|ak){z}}",
     "Use black: \\paginate(a){\\format(color: black){z}}\n"},
    {"\\paginate(a){\\block(align: bl|ak){x}}", ""},
    {"\\paginate(a){\\block(align: st|atr){x}}",
     "Use start: \\paginate(a){\\block(align: start){x}}\n"},
    {"\\paginate(a){\\heading(weir){The weir} See \\r|ef(wier).}",
     "Use weir: \\paginate(a){\\heading(weir){The weir} See \\ref(weir).}\n"},
    {"\\paginate(a){area \\( \\pi r^2 + \\sq|r{x} \\)}",
     "Use \\sqrt: \\paginate(a){area \\( \\pi r^2 + \\sqrt{x} \\)}\n"},
    {"\\paginate(a){\\( \\qqq|qqqq \\)}", ""},
    /* A reference to an element without a number: it is given one, alone or with all of its kind
     * where it does not say itself that it has none, by a style after the last declaration, or the
     * reference shows what there is. */
    {"\\paginate(a){\\heading(methods, level: 2){Methods}\n\nSee \\re|f(methods).}",
     "Number this one: \\paginate(a){\\heading(methods, level: 2, numbering: arabic){Methods}\n\n"
     "See \\ref(methods).}\n"
     "Number all level 2 headings: \\paginate(a){\\heading(methods, level: 2){Methods}\n\n"
     "See \\ref(methods).}\n\\style(for: \\heading(level: 2), numbering: arabic)\n"
     "Show its title instead: \\paginate(a){\\heading(methods, level: 2){Methods}\n\n"
     "See \\ref(methods, show: title).}\n"},
    {"\\style(for: \\equation, numbering: none)\n"
     "\\paginate(a){\\equation(mean){x} See \\re|f(target: mean, show: number).}",
     "Number this one: \\style(for: \\equation, numbering: none)\n"
     "\\paginate(a){\\equation(mean, numbering: arabic){x} See \\ref(target: mean, show: "
     "number).}\n"
     "Number all equations: \\style(for: \\equation, numbering: arabic)\n"
     "\\paginate(a){\\equation(mean){x} See \\ref(target: mean, show: number).}\n"
     "Show its page instead: \\style(for: \\equation, numbering: none)\n"
     "\\paginate(a){\\equation(mean){x} See \\ref(target: mean, show: page).}\n"},
    {"\\paginate(a){\\figure(map, numbering: none){x\\caption{The river}} See \\re|f(map).}",
     "Number this one: \\paginate(a){\\figure(map, numbering: arabic){x\\caption{The river}} See "
     "\\ref(map).}\n"
     "Show its title instead: \\paginate(a){\\figure(map, numbering: none){x\\caption{The river}} "
     "See \\ref(map, show: title).}\n"},
    /* One to an element without a title. */
    {"\\paginate(a){\\equation(mean){x} See \\re|f(mean, show: title).}",
     "Show its page instead: \\paginate(a){\\equation(mean){x} See \\ref(mean, show: page).}\n"},
    /* A format round nothing goes. */
    {"\\paginate(a){A \\col|or((r: 200, g: 0, b: 0)){} B \\emph{} C}",
     "Remove: \\paginate(a){A  B \\emph{} C}\n"},
    {"\\paginate(a){A \\emp|h{} C}", "Remove: \\paginate(a){A  C}\n"},
    /* What nothing is known to mend. */
    {"\\paginate(a, width: 5|0%){x}", ""},
    {"\\paginate(a){\\re|f(nowhere)}", ""},
};

/* The same in a book, a chapter's own element numbered where it stands. */
static const said book_fixes[] = {
    {"\\include(\"chapters/one.litryn\")\n\\paginate(a){\\re|f(weir)}",
     "one.litryn Number this one: \\heading(weir, numbering: arabic){The weir}\n"
     "Number all level 1 headings: \\include(\"chapters/one.litryn\")\n"
     "\\paginate(a){\\ref(weir)}\n\\style(for: \\heading(level: 1), numbering: arabic)\n"
     "Show its title instead: \\include(\"chapters/one.litryn\")\n"
     "\\paginate(a){\\ref(weir, show: title)}\n"},
};

static litryn_vector open_text(const desk *d)
{
    litryn_vector text;
    const litryn_source *source = d->file->text.source;
    const size_t length = litryn_source_length(source);
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_reserve(&text, length + 1) == LITRYN_OK);
    text.length = length;
    CHECK(!length || litryn_source_copy(source, litryn_source_revision(source), 0, length,
                                        text.data) == LITRYN_OK);
    return text;
}

/* The text of the file that a place of an answer is in. */
static litryn_vector text_of_place(const desk *d, const litryn_json *json, size_t uri)
{
    litryn_vector text;
    litryn_spelling path;
    if (litryn_json_is(json, uri, d->file->uri))
    {
        return open_text(d);
    }
    CHECK(file_told(json, uri, &path));
    CHECK(litryn_platform_read_file(litryn_allocator_system(), path.bytes, SIZE_MAX, &text, NULL) ==
          LITRYN_OK);
    litryn_spelling_destroy(&path);
    return text;
}

/* The bytes [ends[0], ends[1]) that a range of an answer is in `text`, by its lines. */
static void read_range(const desk *d, const litryn_json *json, size_t range,
                       const litryn_vector *text, size_t ends[2])
{
    litryn_source *source = NULL;
    litryn_line_index lines;
    CHECK(litryn_source_create(litryn_allocator_system(), text->data, text->length, &source) ==
          LITRYN_OK);
    CHECK(litryn_line_index_create(litryn_allocator_system(), source, &lines) == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_line_place place;
        CHECK(litryn_language_read_place(json, litryn_json_member(json, range, i ? "end" : "start"),
                                         &place));
        CHECK(litryn_line_index_byte(&lines, source, d->unit, place, ends + i) == LITRYN_OK);
    }
    CHECK(ends[0] <= ends[1] && ends[1] <= text->length);
    litryn_line_index_destroy(&lines);
    litryn_source_destroy(source);
}

/* The name of the file at `uri` onto the end of `out`, without its folders. */
static void add_file(const litryn_json *json, size_t uri, litryn_vector *out)
{
    const size_t from = out->length;
    CHECK(litryn_json_text(json, uri, out) == LITRYN_OK);
    CHECK(litryn_vector_append(out, " ", 1) == LITRYN_OK);
    const char *whole = (const char *)out->data + from;
    size_t base = out->length - from;
    while (base && whole[base - 1] != '/')
    {
        --base;
    }
    memmove((char *)out->data + from, whole + base, out->length - from - base);
    out->length -= base;
}

/* One place, a link's or a plain one, as the tables above write it; a link has beside it the whole
 * of what declares the name, and the part of the word at `at` that the name is. */
static void say_place(desk *d, const litryn_json *json, size_t place, size_t at, litryn_vector *out)
{
    const bool linked = d->client.linked;
    const size_t uri = litryn_json_member(json, place, linked ? "targetUri" : "uri");
    litryn_vector text = text_of_place(d, json, uri);
    size_t name[2];
    read_range(d, json, litryn_json_member(json, place, linked ? "targetSelectionRange" : "range"),
               &text, name);
    if (linked)
    {
        size_t whole[2];
        size_t word[2];
        char spelled[64];
        const litryn_source *own = d->file->text.source;
        const litryn_line_index *lines = &d->file->text.lines;
        const size_t origin = litryn_json_member(json, place, "originSelectionRange");
        read_range(d, json, litryn_json_member(json, place, "targetRange"), &text, whole);
        CHECK(whole[0] <= name[0] && name[1] <= whole[1]);
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_line_place end;
            CHECK(litryn_language_read_place(
                json, litryn_json_member(json, origin, i ? "end" : "start"), &end));
            CHECK(litryn_line_index_byte(lines, own, d->unit, end, word + i) == LITRYN_OK);
        }
        CHECK(word[0] <= at && at <= word[1] && word[1] - word[0] < sizeof(spelled));
        CHECK(litryn_source_copy(own, litryn_source_revision(own), word[0], word[1] - word[0],
                                 spelled) == LITRYN_OK);
        /* It is spelled there as here, but where only what holds it is found, or a whole file. */
        CHECK(name[0] == name[1] || word[1] - word[0] != name[1] - name[0] ||
              !memcmp((const char *)text.data + name[0], spelled, name[1] - name[0]));
    }
    const char *bytes = text.data;
    size_t start = name[0];
    size_t end = name[1];
    while (start && bytes[start - 1] != '\n')
    {
        --start;
    }
    while (end < text.length && bytes[end] != '\n')
    {
        ++end;
    }
    if (!litryn_json_is(json, uri, d->file->uri))
    {
        add_file(json, uri, out);
    }
    CHECK(litryn_vector_append(out, bytes + start, name[0] - start) == LITRYN_OK);
    CHECK(litryn_vector_append(out, "<", 1) == LITRYN_OK);
    CHECK(litryn_vector_append(out, bytes + name[0], name[1] - name[0]) == LITRYN_OK);
    CHECK(litryn_vector_append(out, ">", 1) == LITRYN_OK);
    CHECK(litryn_vector_append(out, bytes + name[1], end - name[1]) == LITRYN_OK);
    litryn_vector_destroy(&text);
}

static void say_places_as(desk *d, size_t at, bool linked, litryn_vector *out)
{
    litryn_vector body;
    d->client.linked = linked;
    litryn_json json = ask(d, "textDocument/definition", at, &body);
    const bool any = litryn_json_kind_of(&json, 0) == LITRYN_JSON_ARRAY;
    CHECK(any || litryn_json_kind_of(&json, 0) == LITRYN_JSON_NULL);
    CHECK(!any || litryn_json_first(&json, 0) != LITRYN_JSON_NONE);
    for (size_t place = any ? litryn_json_first(&json, 0) : LITRYN_JSON_NONE;
         place != LITRYN_JSON_NONE; place = litryn_json_next(&json, 0, place))
    {
        CHECK(!out->length || litryn_vector_append(out, " / ", 3) == LITRYN_OK);
        say_place(d, &json, place, at, out);
    }
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
}

/* Where the name at `at` is declared, a client that takes links told the same as one that does
 * not. */
static void say_places(desk *d, size_t at, litryn_vector *out)
{
    litryn_vector plain;
    CHECK(litryn_vector_init(&plain, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    say_places_as(d, at, true, out);
    say_places_as(d, at, false, &plain);
    CHECK(plain.length == out->length &&
          (!plain.length || !memcmp(plain.data, out->data, plain.length)));
    litryn_vector_destroy(&plain);
}

/* What is told of a file, and the bar in it. */
typedef struct told_at
{
    const desk *d;
    size_t at;
    litryn_vector *params; /* The problems there, as an editor sends them back. */
    size_t count;
} told_at;

static litryn_result keep_there(void *user, const litryn_language_file *file, const void *list,
                                size_t length)
{
    told_at *told = user;
    litryn_json json;
    if (file != told->d->file)
    {
        return LITRYN_OK;
    }
    CHECK(litryn_json_read(litryn_allocator_system(), list, length, &json) == LITRYN_OK);
    litryn_vector_clear(told->params);
    told->count = 0;
    CHECK(litryn_vector_append(told->params, "{\"context\":{\"diagnostics\":[", 27) == LITRYN_OK);
    litryn_vector text = open_text(told->d);
    for (size_t one = litryn_json_first(&json, 0); one != LITRYN_JSON_NONE;
         one = litryn_json_next(&json, 0, one))
    {
        size_t ends[2];
        size_t written = 0;
        const char *bytes = litryn_json_written(&json, one, &written);
        read_range(told->d, &json, litryn_json_member(&json, one, "range"), &text, ends);
        if (ends[0] <= told->at && told->at <= ends[1])
        {
            CHECK(litryn_vector_append(told->params, ",", told->count ? 1 : 0) == LITRYN_OK);
            CHECK(litryn_vector_append(told->params, bytes, written) == LITRYN_OK);
            ++told->count;
        }
    }
    CHECK(litryn_vector_append(told->params, "]}}", 3) == LITRYN_OK);
    litryn_vector_destroy(&text);
    litryn_json_destroy(&json);
    return LITRYN_OK;
}

/* A file once an array of edits of an answer is made: the open one whole, of another the line that
 * is new. */
static void say_edited(const desk *d, const litryn_json *json, size_t uri, size_t edits,
                       litryn_vector *out)
{
    litryn_vector text = text_of_place(d, json, uri);
    litryn_vector made;
    size_t from = 0;
    CHECK(litryn_vector_init(&made, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_json_first(json, edits) != LITRYN_JSON_NONE);
    for (size_t edit = litryn_json_first(json, edits); edit != LITRYN_JSON_NONE;
         edit = litryn_json_next(json, edits, edit))
    {
        size_t ends[2];
        read_range(d, json, litryn_json_member(json, edit, "range"), &text, ends);
        CHECK(from <= ends[0]);
        CHECK(litryn_vector_append(&made, (const char *)text.data + from, ends[0] - from) ==
              LITRYN_OK);
        add_member(json, edit, "newText", &made);
        from = ends[1];
    }
    CHECK(litryn_vector_append(&made, (const char *)text.data + from, text.length - from) ==
          LITRYN_OK);
    CHECK(litryn_vector_append(&made, "\n", 1) == LITRYN_OK);
    size_t start = 0;
    size_t end = made.length;
    if (!litryn_json_is(json, uri, d->file->uri))
    {
        const char *before = text.data;
        const char *after = made.data;
        for (size_t i = 0; i < text.length && before[i] == after[i]; ++i)
        {
            start = after[i] == '\n' ? i + 1 : start;
        }
        end = start + strcspn(after + start, "\n") + 1;
    }
    CHECK(litryn_vector_append(out, (const char *)made.data + start, end - start) == LITRYN_OK);
    litryn_vector_destroy(&made);
    litryn_vector_destroy(&text);
}

/* What mends the problems at the bar, as the tables above write it. Of the names one may be meant
 * to have, the first is the one to prefer. */
static void say_fixes(desk *d, size_t at, litryn_vector *out)
{
    litryn_vector params;
    litryn_vector body;
    litryn_language_step step = LITRYN_LANGUAGE_NEWS;
    told_at told = {.d = d, .at = at, .params = &params};
    bool named = false;
    CHECK(litryn_vector_init(&params, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    while (step != LITRYN_LANGUAGE_DONE)
    {
        CHECK(litryn_language_workspace_go_on(&d->workspace, &step) == LITRYN_OK);
    }
    CHECK(litryn_language_workspace_tell(&d->workspace, d->unit, keep_there, &told) == LITRYN_OK);
    CHECK(told.count);
    CHECK(litryn_vector_append(&params, "", 1) == LITRYN_OK);
    litryn_json json = ask_with(d, "textDocument/codeAction", params.data, &body);
    CHECK(litryn_json_kind_of(&json, 0) == LITRYN_JSON_ARRAY);
    for (size_t fix = litryn_json_first(&json, 0); fix != LITRYN_JSON_NONE;
         fix = litryn_json_next(&json, 0, fix))
    {
        /* The changes are of one file: its name, and then the edits. */
        const size_t uri =
            litryn_json_member(&json, litryn_json_member(&json, fix, "edit"), "changes") + 1;
        const bool name =
            litryn_json_is(&json, litryn_json_member(&json, fix, "kind"), "quickfix.rename");
        CHECK((litryn_json_kind_of(&json, litryn_json_member(&json, fix, "isPreferred")) ==
               LITRYN_JSON_TRUE) == (name && !named));
        named = named || name;
        if (!litryn_json_is(&json, uri, d->file->uri))
        {
            add_file(&json, uri, out);
        }
        add_member(&json, fix, "title", out);
        CHECK(litryn_vector_append(out, ": ", 2) == LITRYN_OK);
        say_edited(d, &json, uri, uri + 1, out);
    }
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
    litryn_vector_destroy(&params);
}

/* In texts of the file at `path`, "" for none. */
static void test_said(const char *of, const char *path, const said *table, size_t count,
                      void (*say)(desk *, size_t, litryn_vector *))
{
    size_t wrong = 0;
    for (size_t i = 0; i < count; ++i)
    {
        char text[512];
        desk d;
        litryn_vector out;
        const size_t at = cut_bar(table[i].text, text, sizeof(text));
        sit_down_writing(&d, path, text, at);
        CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        say(&d, at, &out);
        CHECK(litryn_vector_append(&out, "", 1) == LITRYN_OK);
        if (strcmp(out.data, table[i].answer) != 0)
        {
            fprintf(stderr, "%s\n  expected %s\n  said     %s\n", table[i].text, table[i].answer,
                    (const char *)out.data);
            ++wrong;
        }
        litryn_vector_destroy(&out);
        stand_up(&d);
    }
    CHECK(!wrong);
    printf("PASS what is said of %zu %s is as worked out by hand\n", count, of);
}

/* Texts with one place each, the `@`, where commands are written, */
static const char *const bodies[] = {
    "@\n",
    "\\paginate(qq){a\n\n@\n\nb}\n",
    "\\paginate(qq){a @ b}\n",
    "\\page(pp,width:8in,height:9in){\\frame(ff,x:1in,y:1in,width:5in,height:7in)}\n\\story(ss,"
    "through:ff){a\n\n@\n\nb}\n",
    "\\page(pp,width:8in,height:9in){\\frame(ff,x:1in,y:1in,width:5in,height:7in){a\n\n@\n\nb}}\n",
    "\\paginate(qq){a\n\n\\page(width:8in,height:9in){\\frame(x:1in,y:1in,width:5in,height:7in){"
    "a\n\n@\n\nb}}\n\nb}\n",
    "\\paginate(qq){a\n\n\\page(width:8in,height:9in){@}\n\nb}\n",
    "\\paginate(qq){\\block{a\n\n@\n\nb}}\n",
    "\\paginate(qq){\\block{\\block{a\n\n@\n\nb}}}\n",
    "\\page(pp,width:8in,height:9in){\\frame(ff,x:1in,y:1in,width:5in,height:7in){\\block{a\n\n@"
    "\n\nb}}}\n",
    "\\paginate(qq){\\list{\\item{a\n\n@\n\nb}}}\n",
    "\\paginate(qq){\\list{\\item{\\block{a\n\n@\n\nb}}}}\n",
    "\\paginate(qq){\\quote{a\n\n@\n\nb}}\n",
    "\\paginate(qq){\\title{a @ b}}\n",
    "\\paginate(qq){\\author{a @ b}}\n",
    "\\paginate(qq){\\title{a\n\n@\n\nb}}\n",
    "\\paginate(qq){\\author{a\n\n@\n\nb}}\n",
    "\\paginate(qq){\\table{\\row{\\cell{a\n\n@\n\nb} | c}}}\n",
    "\\paginate(qq){\\table{\\row{\\cell{\\list{\\item{a\n\n@\n\nb}}} | c}}}\n",
    "\\paginate(qq){\\table{\\row{\\cell{\\block{a\n\n@\n\nb}} | c}}}\n",
    "\\paginate(qq){x\\footnote{a\n\n@\n\nb}}\n",
    "\\paginate(qq){x\\footnote{\\list{\\item{a\n\n@\n\nb}}}}\n",
    "\\paginate(qq){x\\footnote{\\table{\\row{\\cell{a\n\n@\n\nb} | c}}}}\n",
    "\\paginate(qq){x\\footnote{\\figure{\\rectangle(width:1in,height:1in,fill:black)\\caption{b @ "
    "c}}}}\n",
    "\\paginate(qq){x\\footnote{\\strong{b @ c}}}\n",
    "\\paginate(qq){x\\endnote{a\n\n@\n\nb}\n\n\\endnotes}\n",
    "\\paginate(qq){a \\strong{b @ c}}\n",
    "\\paginate(qq){a \\emph{b @ c}}\n",
    "\\paginate(qq){a \\strike{b @ c}}\n",
    "\\paginate(qq){a \\underline{b @ c}}\n",
    "\\paginate(qq){a \\color(black){b @ c}}\n",
    "\\paginate(qq){a \\format(font-size:9pt){b @ c}}\n",
    "\\paginate(qq){a \\nobreak{b @ c}}\n",
    "\\paginate(qq){a^{b @ c}}\n",
    "\\paginate(qq){a_{b \\strong{c @ d}}}\n",
    "\\paginate(qq){a \\strong{b \\emph{c @ d} e}}\n",
    "\\paginate(qq){a \\strong{b\\footnote{c\n\n@\n\nd} e}}\n",
    "\\paginate(qq){\\heading(level:1){b\\footnote{c\n\n@\n\nd} e}}\n",
    "\\paginate(qq){\\heading(level:1){b @ c}}\n",
    "\\paginate(qq){\\heading(level:1){b \\strong{c @ d}}}\n",
    "\\paginate(qq){\\figure{\\rectangle(width:1in,height:1in,fill:black)\\caption{b @ c}}}\n",
    "\\paginate(qq){\\figure{\\rectangle(width:1in,height:1in,fill:black)\\caption{b \\strong{c @ "
    "d}}}}\n",
    "\\paginate(qq){\\table{\\row{a | b}\\caption{b @ c}}}\n",
    "\\paginate(qq){\\link(\"https://a.org\"){b @ c}}\n",
    "\\page(pp,width:8in,height:9in){@}\n",
    "\\spread{\\page(p1,width:8in,height:9in){}\\page(p2,width:8in,"
    "height:9in){}@}\n",
    "\\page(pp,width:8in,height:9in){\\group(x:0in,y:0in,width:4in,height:4in){@}}\n",
    "\\artwork(aa){@}\n\\page(pp,width:8in,height:9in){\\aa(x:0in,y:0in){t}}\n",
    "\\artwork(aa){\\group(x:0in,y:0in,width:4in,height:4in){@}}\n\\page(pp,width:8in,height:9in){"
    "\\aa(x:0in,y:0in){t}}\n",
    "\\artwork(aa){\\frame(x:0in,y:0in,width:3in,height:3in){a\n\n@\n\nb}}\n\\page(pp,width:8in,"
    "height:9in){\\aa(x:0in,y:0in){t}}\n",
    "\\artwork(aa){\\frame(x:0in,y:0in,width:3in,height:3in){\\block{a\n\n@\n\nb}}}\n\\page(pp,"
    "width:8in,height:9in){\\aa(x:0in,y:0in){t}}\n",
    "\\artwork(aa){\\frame(x:0in,y:0in,width:3in,height:3in){a \\strong{b @ "
    "c}}}\n\\page(pp,width:8in,height:9in){\\aa(x:0in,y:0in){t}}\n",
    "\\artwork(aa){\\frame(x:0in,y:0in,width:3in,height:3in){\\body}}\n\\page(pp,width:8in,height:"
    "9in){\\aa(x:0in,y:0in){a\n\n@\n\nb}}\n",
    "\\paginate(qq,header:{a @ b}){t}\n",
    "\\paginate(qq,header:{a\n\n@\n\nb}){t}\n",
    "\\paginate(qq){\\figure{@}}\n",
    "\\paginate(qq){\\figure{\\rectangle(width:1in,height:1in,fill:black)@}}\n",
    "\\paginate(qq){\\table{\\row{a | b}@}}\n",
    "\\paginate(qq){\\table{@\\row{a | b}}}\n",
    "\\paginate(qq){\\table{\\row{@ | b}}}\n",
    "\\paginate(qq){\\list{\\item{a}@}}\n",
    "\\page(pp,width:8in,height:9in){\\path(fill:black){\\to(x:1in,y:0in)\\to(x:1in,y:1in)@}}\n",
    "\\page(pp,width:8in,height:9in){\\union(fill:black){\\rectangle(width:1in,height:1in)@}}\n",
    "\\page(pp,width:8in,height:9in){\\intersect(fill:black){\\rectangle(width:1in,height:1in)@}}"
    "\n",
};

/* and a call of each command that is whole, or more where it takes another form elsewhere. */
static const struct
{
    const char *command, *call;
} calls[] = {
    {"document", "\\document(first-page:right)"},
    {"let", "\\let(zz:1pt)"},
    {"style", "\\style(zz,italic:true)"},
    {"font", "\\font(\"Litryn Margin Bounds\",file:\"resources/MarginBounds-Regular.ttf\")"},
    {"use", "\\use(zz,file:\"house-style/styles/house.litryn\")"},
    {"artwork", "\\artwork(zz){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}"},
    {"body", "\\body"},
    {"command", "\\command(zz,value:1pt)"},
    {"lua", "\\lua{}"},
    {"paginate", "\\paginate(zz){t}"},
    {"page", "\\page(zz,width:8in,height:9in){}"},
    {"spread", "\\spread{\\page(z1,width:8in,height:9in){}\\page(z2,width:8in,height:9in){}}"},
    {"story",
     "\\story(zz,through:zf){t}\n\\page(zp){\\frame(zf,x:0in,y:0in,width:1in,height:1in)}"},
    {"include", "\\include(\"house-style/styles/house.litryn\")"},
    {"frame", "\\frame(x:0in,y:0in,width:1in,height:1in){t}"},
    {"frame", "\\frame(width:1in,height:1in){t}"},
    {"image", "\\image(\"resources/star.png\",alt:\"x\",width:1in)"},
    {"image", "\\image(\"resources/star.png\",width:1in)"},
    {"image", "\\image(\"resources/star.png\",alt:\"x\",x:0in,y:0in,width:1in)"},
    {"rectangle", "\\rectangle(width:1in,height:1in,fill:black)"},
    {"rectangle", "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)"},
    {"rectangle", "\\rectangle(width:1in,height:1in)"},
    {"ellipse", "\\ellipse(width:1in,height:1in,fill:black)"},
    {"ellipse", "\\ellipse(width:1in,height:1in)"},
    {"line", "\\line(to:(x:1in,y:0in),stroke:black)"},
    {"line", "\\line(to:(x:1in,y:1in),stroke:black)"},
    {"line", "\\line(x:0in,y:0in,to:(x:1in,y:0in),stroke:black)"},
    {"path", "\\path(fill:black){\\to(x:1in,y:0in)\\to(x:1in,y:1in)}"},
    {"path", "\\path(x:0in,y:0in,fill:black){\\to(x:1in,y:0in)\\to(x:1in,y:1in)}"},
    {"path", "\\path{\\to(x:1in,y:0in)\\to(x:1in,y:1in)}"},
    {"group", "\\group(width:1in,height:1in){}"},
    {"group", "\\group(x:0in,y:0in,width:1in,height:1in){}"},
    {"group", "\\group{\\rectangle(width:1in,height:1in,fill:black)}"},
    {"union",
     "\\union(fill:black){\\rectangle(width:1in,height:1in)\\ellipse(width:1in,height:1in)}"},
    {"union", "\\union{\\rectangle(width:1in,height:1in)\\ellipse(width:1in,height:1in)}"},
    {"intersect",
     "\\intersect(fill:black){\\rectangle(width:1in,height:1in)\\ellipse(width:1in,height:1in)}"},
    {"intersect", "\\intersect{\\rectangle(width:1in,height:1in)\\ellipse(width:1in,height:1in)}"},
    {"subtract",
     "\\subtract(fill:black){\\rectangle(width:2in,height:2in)\\ellipse(width:1in,height:1in)}"},
    {"subtract", "\\subtract{\\rectangle(width:2in,height:2in)\\ellipse(width:1in,height:1in)}"},
    {"move", "\\move(x:0in,y:0in)\\to(x:1in,y:0.5in)\\to(x:0.5in,y:1in)"},
    {"to", "\\to(x:0in,y:1in)"},
    {"close", "\\close"},
    {"linear-gradient", "\\linear-gradient([black,white])"},
    {"radial-gradient", "\\radial-gradient([black,white])"},
    {"tint", "\\tint(black,amount:40%)"},
    {"choice", "\\choice([a,b])"},
    {"heading", "\\heading(level:1){t}"},
    {"emph", "\\emph{t}"},
    {"strong", "\\strong{t}"},
    {"strike", "\\strike{t}"},
    {"underline", "\\underline{t}"},
    {"color", "\\color(black){t}"},
    {"format", "\\format(font-size:12pt){t}"},
    {"block", "\\block(align:start){t}"},
    {"quote", "\\quote{t}"},
    {"title", "\\title{t}"},
    {"author", "\\author{t}"},
    {"list", "\\list{\\item{t}}"},
    {"item", "\\item{t}"},
    {"link", "\\link(\"https://a.org\"){t}"},
    {"ref", "\\ref(\\heading(level:1),show:title)"},
    {"ref", "\\ref(qq,show:page)"},
    {"ref", "\\ref(pp,show:page)"},
    {"verb", "\\verb{t}"},
    {"verbatim", "\\verbatim{t}"},
    {"equation", "\\equation{t}"},
    {"figure", "\\figure{\\rectangle(width:1in,height:1in,fill:black)}"},
    {"caption", "\\caption{t}"},
    {"table", "\\table{\\row{a | b}}"},
    {"row", "\\row{t | u}"},
    {"cell", "\\cell{t}"},
    {"contents", "\\contents"},
    {"footnote", "\\footnote{t}"},
    {"endnote", "\\endnote{t}"},
    {"endnotes", "\\endnotes"},
    {"space", "\\space(thin)"},
    {"newline", "\\newline"},
    {"tab", "\\tab"},
    {"nobreak", "\\nobreak{t}"},
    {"blankline", "\\blankline"},
    {"break", "\\break"},
    {"page-number", "\\page-number"},
    {"page-count", "\\page-count"},
    {"today", "\\today"},
    {"art", "\\art"},
    {"art", "\\art(x:0in,y:0in)"},
    {"lens", "\\lens(fill:black)"},
    {"lens", "\\lens"},
    {"words", "\\words"},
    {"three", "\\three"},
    {"plum", "\\plum"},
    {"four", "\\four"},
};

/* What the texts and the calls use. */
#define DECLARED \
    "\\document(date:\"2026-12-14\",binding:left)\n" \
    "\\artwork(art){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n" \
    "\\let(lens:\\ellipse(width:1in,height:1in),words:\"w\",three:3,plum:(r:1,g:2,b:3))\n" \
    "\\command(four,value:4)\n"

/* The errors told of a file, and those of them that say where a command belongs instead. */
typedef struct faults
{
    size_t told, places;
} faults;

static litryn_result count_errors(void *user, const litryn_language_file *file, const void *list,
                                  size_t length)
{
    /* That no `\\endnotes` collects a note is said of no place it stands in. */
    static const char error[] = "\"severity\":1,\"code\":";
    static const char uncollected[] = "\"severity\":1,\"code\":2004,";
    static const char place[] = "\"severity\":1,\"code\":3321,";
    static const char belongs[] = "` belongs ";
    const char *text = list;
    faults *out = user;
    bool misplaced = false;
    (void)file;
    for (size_t i = 0; i + sizeof(uncollected) <= length; ++i)
    {
        if (!memcmp(text + i, error, sizeof(error) - 1))
        {
            out->told += memcmp(text + i, uncollected, sizeof(uncollected) - 1) != 0;
            misplaced = !memcmp(text + i, place, sizeof(place) - 1);
        }
        else if (misplaced && !memcmp(text + i, belongs, sizeof(belongs) - 1))
        {
            ++out->places;
            misplaced = false;
        }
    }
    return LITRYN_OK;
}

static faults faults_of(desk *d)
{
    faults out = {0};
    litryn_language_step step = LITRYN_LANGUAGE_NEWS;
    while (step != LITRYN_LANGUAGE_DONE)
    {
        CHECK(litryn_language_workspace_go_on(&d->workspace, &step) == LITRYN_OK);
    }
    CHECK(litryn_language_workspace_tell(&d->workspace, d->unit, count_errors, &out) == LITRYN_OK);
    return out;
}

/* A command is offered exactly where one is accepted, and a built-in one is told where it belongs
 * in every body that does not hold it. */
static void test_standing(void)
{
    static const char file[] = LITRYN_TEST_ROOT "/examples/standing.litryn";
    size_t wrong = 0;
    size_t accepted = 0;
    size_t misplaced = 0;
    for (size_t i = 0; i < sizeof(bodies) / sizeof(*bodies); ++i)
    {
        char text[2048];
        desk d;
        const char *hole = strchr(bodies[i], '@');
        const int before = (int)(hole - bodies[i]);
        const int at = snprintf(text, sizeof(text), DECLARED "%.*s\\", before, bodies[i]);
        CHECK((size_t)snprintf(text + at, sizeof(text) - (size_t)at, "%s", hole + 1) <
              sizeof(text) - (size_t)at);
        sit_down(&d, file, text, strlen(text));
        litryn_vector lines = offered(&d, (size_t)at);
        litryn_language_place caret;
        litryn_command_place body;
        const litryn_language_view view = view_of(&d);
        CHECK(litryn_language_place_at(view.allocator, view.source, view.syntax, (size_t)at,
                                       &caret) == LITRYN_OK &&
              litryn_language_standing(&view, &caret, false, &body) == LITRYN_OK);
        litryn_language_place_release(&caret);
        stand_up(&d);
        for (size_t k = 0; k < sizeof(calls) / sizeof(*calls);)
        {
            const char *command = calls[k].command;
            const litryn_built_in_command *built_in =
                litryn_command_called((const unsigned char *)calls[k].call, strlen(calls[k].call));
            const bool held = !built_in || (built_in->stands & body.stands);
            faults refused = {0};
            bool stands = false;
            for (; k < sizeof(calls) / sizeof(*calls) && !strcmp(calls[k].command, command); ++k)
            {
                CHECK((size_t)snprintf(text, sizeof(text), DECLARED "%.*s%s%s", before, bodies[i],
                                       calls[k].call, hole + 1) < sizeof(text));
                sit_down(&d, file, text, strlen(text));
                const faults found = faults_of(&d);
                stands = !found.told || stands;
                refused = found;
                stand_up(&d);
            }
            accepted += stands;
            misplaced += !held;
            if (!stands && !refused.places == !held)
            {
                fprintf(stderr, "`\\%s` is told %zu errors, %zu of its place, in %s\n", command,
                        refused.told, refused.places, bodies[i]);
                ++wrong;
            }
            if (stands != has_line(lines.data, command))
            {
                fprintf(stderr, "`\\%s` is %s in %s\n", command,
                        stands ? "accepted and not offered" : "offered and not accepted",
                        bodies[i]);
                ++wrong;
            }
        }
        litryn_vector_destroy(&lines);
    }
    CHECK(!wrong);
    printf("PASS every command is offered where it is accepted and nowhere else (%zu pairs), and a "
           "built-in one is told where it belongs there (%zu)\n",
           accepted, misplaced);
}

/* Names in the examples that are offered nowhere, for no text of theirs declares them. */
static const char *const undeclared[] = {
    "en-us", /* A language, in `hyphenate-exceptions`. */
    /* Commands that are unknown to show what is said of one. */
    "not-registered",
    "never-registered",
    "hilight",
    /* Ids that Lua gives what it makes. */
    "sec-reach",
    "fig-reach",
    "sec-quay",
    "summary",
    "mean-depth",
    "house.stitch.dash", /* A list in a library's line, which a document's own line has not. */
};

/* The names met, the texts they were cut in, those that are declared, and which of the above were
 * met. */
typedef struct tally
{
    size_t met, cut, declared, wrong;
    unsigned undeclared;
    const char *path;
    litryn_vector seen; /* What stood at the names of this file, each a string. */
} tally;

/* Whether the name is one its writer gives: the option or the value it stands in takes no word and
 * no name that is known. */
static bool given_there(desk *d, const litryn_language_place *place)
{
    litryn_language_view view;
    litryn_language_command command;
    const litryn_language_view asked = view_of(d);
    if (place->spot == LITRYN_LANGUAGE_NOWHERE || place->spot == LITRYN_LANGUAGE_COMMAND ||
        place->called)
    {
        return false;
    }
    CHECK(litryn_language_with_names(&asked, &view) == LITRYN_OK);
    CHECK(litryn_language_command_at(&view, place, &command) == LITRYN_OK);
    const char *option = place->option.bytes;
    if (place->spot == LITRYN_LANGUAGE_OPTION && litryn_language_labelled(view.source, place->word))
    {
        return (command.built_in && !strcmp(command.built_in->name, "let")) ||
               !strcmp(option, "inputs");
    }
    option = option[0] || !command.built_in ? option : command.built_in->subject;
    const litryn_value_row *row = litryn_language_value_at(command, option);
    return row && (!row->words[0] || !strcmp(row->words, "*")) && !row->names[0] &&
           !(row->kinds & 1u << LITRYN_VALUE_BOOLEAN);
}

/* Whether a name like the one at [start, start + length), in such a place, was not met yet. */
static bool first_met(tally *t, const desk *d, const litryn_language_place *place, const char *name)
{
    char key[512];
    char call[64] = "";
    const litryn_source *source = d->file->text.source;
    if (place->list != LITRYN_SYNTAX_NONE && place->call.name.length < sizeof(call))
    {
        CHECK(litryn_source_copy(source, litryn_source_revision(source), place->call.name.start,
                                 place->call.name.length, call) == LITRYN_OK);
    }
    const int length = snprintf(key, sizeof(key), "%d %zu %s %s %s", (int)place->spot,
                                place->around.length, call, place->option.bytes, name);
    CHECK(length > 0 && (size_t)length < sizeof(key));
    const char *seen = t->seen.data;
    for (size_t at = 0; at < t->seen.length; at += strlen(seen + at) + 1)
    {
        if (!strcmp(seen + at, key))
        {
            return false;
        }
    }
    CHECK(litryn_vector_append(&t->seen, key, (size_t)length + 1) == LITRYN_OK);
    return true;
}

/* Whether the text from `at` on gives the call that is open there the option `name`, as the next
 * line may once the rest of its own is cut: none is offered twice. */
static bool given_after(const litryn_source *source, size_t at, const char *name)
{
    char after[512];
    char label[64];
    const size_t left = litryn_source_length(source) - at;
    const size_t length = left < sizeof(after) - 1 ? left : sizeof(after) - 1;
    CHECK(litryn_source_copy(source, litryn_source_revision(source), at, length, after) ==
          LITRYN_OK);
    after[length] = 0;
    after[strcspn(after, "({)}")] = 0;
    return (size_t)snprintf(label, sizeof(label), " %s:", name) < sizeof(label) &&
           strstr(after, label);
}

static void check_offered(desk *d, tally *t, size_t at, const char *name, const char *state)
{
    litryn_vector lines = offered(d, at);
    size_t i = 0;
    while (i < sizeof(undeclared) / sizeof(*undeclared) && strcmp(undeclared[i], name))
    {
        ++i;
    }
    if (!has_line(lines.data, name))
    {
        const bool declared = i == sizeof(undeclared) / sizeof(*undeclared);
        t->undeclared |= declared ? 0 : 1u << i;
        t->wrong += declared;
        if (declared)
        {
            fprintf(stderr, "%s: %s at %zu, %s, is not offered\n", t->path, name, at, state);
        }
    }
    litryn_vector_destroy(&lines);
}

/* A name that the document's own list has where one stands is found declared, spelled as it is. */
static void check_declared(desk *d, tally *t, const litryn_language_place *place, size_t at,
                           const char *name)
{
    char marked[260];
    litryn_vector out;
    litryn_language_view view;
    litryn_language_command command;
    const litryn_language_name *known = NULL;
    const litryn_language_view asked = view_of(d);
    const char *dot = strrchr(name, '.');
    CHECK(litryn_language_with_names(&asked, &view) == LITRYN_OK);
    CHECK(litryn_language_command_at(&view, place, &command) == LITRYN_OK);
    if (place->called)
    {
        CHECK(litryn_language_command_named(&view, place->word, &command) == LITRYN_OK);
        known = command.declared;
    }
    else if (!litryn_language_labelled(view.source, place->word))
    {
        const char *option =
            place->option.length ? place->option.bytes : litryn_language_subject(command);
        const litryn_value_row *row = litryn_language_value_at(command, option);
        CHECK(!row || litryn_language_name_at(&view, place, row, &known) == LITRYN_OK);
    }
    if (!known)
    {
        return;
    }
    (void)snprintf(marked, sizeof(marked), "<%s>", dot ? dot + 1 : name);
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    say_places(d, at, &out);
    CHECK(litryn_vector_append(&out, "", 1) == LITRYN_OK);
    ++t->declared;
    if (!strstr(out.data, marked))
    {
        fprintf(stderr, "%s: %s at %zu, %s, is found declared at \"%s\"\n", t->path, name, at,
                known->thing, (const char *)out.data);
        ++t->wrong;
    }
    litryn_vector_destroy(&out);
}

static void name_here(desk *d, tally *t, size_t start, size_t length)
{
    char name[256];
    litryn_language_place place;
    const litryn_language_view view = view_of(d);
    CHECK(length < sizeof(name));
    CHECK(litryn_source_copy(view.source, litryn_source_revision(view.source), start, length,
                             name) == LITRYN_OK);
    name[length] = 0;
    CHECK(litryn_language_place_at(view.allocator, view.source, view.syntax, start + length,
                                   &place) == LITRYN_OK);
    const bool counts = !given_there(d, &place) && first_met(t, d, &place, name);
    if (counts)
    {
        check_declared(d, t, &place, start + length, name);
    }
    litryn_language_call declares;
    const bool declaring = litryn_language_declaring(&view, &place, &declares);
    const bool tied = place.option.bytes &&
                      (!strcmp(place.option.bytes, "from") || !strcmp(place.option.bytes, "to"));
    litryn_language_place_release(&place);
    if (!counts)
    {
        return;
    }
    check_offered(d, t, start + length, name, "whole");
    /* And as it is being written: some of them cut after their first letter, with what follows in
     * the line or without; and each where a declaration's own inputs are named, which the letter
     * left may refuse, with what follows. */
    const bool some = ++t->met % 7 == 0;
    const bool line_cut = !declaring && t->met % 2;
    /* A point of an object is offered once the object's name and its dot stand. */
    const char *dot = tied ? strrchr(name, '.') : NULL;
    const size_t left = dot ? (size_t)(dot + 1 - name) : 1;
    if ((some || declaring) && length > left)
    {
        const litryn_source *source = d->file->text.source;
        const size_t size = litryn_source_length(source);
        char line[4096];
        size_t end = start + length;
        while (line_cut && end < size && end - start < sizeof(line) - 1)
        {
            char next = 0;
            CHECK(litryn_source_copy(source, litryn_source_revision(source), end, 1, &next) ==
                  LITRYN_OK);
            if (next == '\n')
            {
                break;
            }
            ++end;
        }
        CHECK(litryn_source_copy(source, litryn_source_revision(source), start + left,
                                 end - start - left, line) == LITRYN_OK);
        write_over(d, start + left, end - start - left, NULL, 0);
        if (!given_after(d->file->text.source, start + left, name))
        {
            check_offered(d, t, start + left, name, line_cut ? "its line cut" : "cut");
            ++t->cut;
        }
        write_over(d, start + left, 0, line, end - start - left);
    }
}

/* Every name written in a text, the commands, the options and the values that are names, is
 * offered where it stands. */
static void names_offered(void *user, const char *path)
{
    tally *t = user;
    litryn_vector text;
    litryn_vector names;
    desk d;
    t->path = path;
    CHECK(litryn_platform_read_file(litryn_allocator_system(), path, SIZE_MAX, &text, NULL) ==
          LITRYN_OK);
    CHECK(litryn_vector_init(&names, litryn_allocator_system(), sizeof(litryn_language_bytes),
                             _Alignof(litryn_language_bytes)) == LITRYN_OK);
    CHECK(litryn_vector_init(&t->seen, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    sit_down(&d, path, text.data, text.length);
    litryn_syntax_node_info info;
    size_t end = 0;
    for (size_t node = 0; litryn_syntax_tree_node(d.file->text.syntax, node, &info) == LITRYN_OK;
         ++node)
    {
        /* A name has names in it, each after what holds it. */
        if (info.start >= end &&
            (info.kind == LITRYN_SYNTAX_QUALIFIED_NAME || info.kind == LITRYN_SYNTAX_NAME ||
             info.kind == LITRYN_SYNTAX_SYMBOL))
        {
            const litryn_language_bytes name = {info.start, info.length};
            CHECK(litryn_vector_append(&names, &name, 1) == LITRYN_OK);
            end = info.start + info.length;
        }
    }
    const litryn_language_bytes *all = names.data;
    for (size_t i = 0; i < names.length; ++i)
    {
        name_here(&d, t, all[i].start, all[i].length);
    }
    stand_up(&d);
    litryn_vector_destroy(&t->seen);
    litryn_vector_destroy(&names);
    litryn_vector_destroy(&text);
}

static void test_names(void)
{
    tally t = {0};
    each_document(LITRYN_TEST_ROOT "/examples", names_offered, &t);
    CHECK(!t.wrong && t.undeclared == (1u << sizeof(undeclared) / sizeof(*undeclared)) - 1);
    printf("PASS each of %zu names in the examples is offered where it stands, and %zu cut short; "
           "the %zu declared are found where they are\n",
           t.met, t.cut, t.declared);
}

int main(void)
{
    test_offers();
    test_said("names", "", names_said, sizeof(names_said) / sizeof(*names_said), say_name);
    test_said("calls", "", calls_said, sizeof(calls_said) / sizeof(*calls_said), say_call);
    test_said("places", "", places_said, sizeof(places_said) / sizeof(*places_said), say_places);
    test_said("places of a library's names", LITRYN_TEST_ROOT "/examples/house-style/letter.litryn",
              library_places, sizeof(library_places) / sizeof(*library_places), say_places);
    test_said("places in a book", LITRYN_TEST_ROOT "/examples/book/book.litryn", book_places,
              sizeof(book_places) / sizeof(*book_places), say_places);
    test_said("problems' fixes", "", fixes_said, sizeof(fixes_said) / sizeof(*fixes_said),
              say_fixes);
    test_said("problem's fixes in a book", LITRYN_TEST_ROOT "/examples/book/book.litryn",
              book_fixes, sizeof(book_fixes) / sizeof(*book_fixes), say_fixes);
    test_standing();
    test_names();
    return 0;
}
