/* Random edits of random documents, held to what no chosen example shows.
 *
 * Correctness: after each edit, the session's source is the one this test keeps by itself, and its
 * publication is the one a new session composes from those bytes. Where both could be wrong alike,
 * the publication is held to what a reader sees (layout_checks.h).
 *
 * Cost (--cost): the same edits made in documents that differ only in how much text stands between
 * the edited ends, so that whatever an edit costs more in the longer one is the length's. */
#include "authored_origin.h"
#include "editor_session.h"
#include "editor_session_internal.h"
#include "layout_checks.h"
#include "live_session_internal.h"
#include "native_publication.h"
#include "native_scene.h"
#include "page_demand.h"
#include "problem_lists.h"
#include "test.h"
#include "test_live_native.h"
#include "test_output_whole.h"
#include "test_session_families.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum
{
    TEXT_CAP = 1 << 22,
    INSERT_CAP = 1 << 15,
    CHANGES = 32,
    HISTORY = 64,
    SIZES = 3,
    SCOPED_DEPTH = 3 /* So many lists, \\blocks and \\quotes inside one another. */
};

/* A document as this test holds it. */
typedef struct text
{
    char *bytes;
    size_t length;
} text;

typedef enum edit_kind
{
    EDIT_LETTER,
    EDIT_WORD,
    EDIT_ERASE,
    EDIT_DELETE,
    EDIT_ENTER,
    EDIT_JOIN,
    EDIT_CUT,
    EDIT_PASTE,
    EDIT_NOTE,
    EDIT_NOTE_DELETE,
    EDIT_STRONG,
    EDIT_HEADING,
    EDIT_LIST,
    EDIT_TABLE,
    EDIT_UNDO,
    EDIT_REDO,
    EDIT_REPLACE,
    EDIT_SETTING,
    EDIT_BROKEN,
    EDIT_DRAG,
    EDIT_WRAP,
    EDIT_DROP,
    EDIT_ITEM_SPLIT,
    EDIT_ITEM_JOIN,
    EDIT_PUT_INSIDE,
    EDIT_TAKE_OUT,
    EDIT_PROBLEM,
    EDIT_CALL,
    EDIT_PAGE,
    EDIT_OPTION,
    EDIT_ANCHOR,
    EDIT_PICTURE,
    EDIT_STYLE,
    EDIT_ROW,
    EDIT_LINE,
    EDIT_MARK,
    EDIT_CODE,
    EDIT_DRAWING,
    EDIT_END,
    EDIT_KINDS
} edit_kind;

static const char *const kind_names[EDIT_KINDS] = {
    "letter", "word",       "erase",       "delete",     "enter",       "join",    "cut",
    "paste",  "note",       "unnote",      "strong",     "heading",     "list",    "table",
    "undo",   "redo",       "replace all", "setting",    "broken text", "drag",    "wrap",
    "drop",   "item split", "item join",   "put inside", "take out",    "problem", "call",
    "page",   "option",     "anchor",      "picture",    "style",       "row",     "line",
    "mark",   "code",       "drawing",     "end again"};

/* Which edits a run draws: of any text; those within a paragraph or two, which leave it well
 * formed; those with the ones made to the objects text goes around; those with the ones made to
 * what stands inside something, for a text of lists and blocks inside one another; those with the
 * ones that put calls in error, or make them right; those with the ones that put calls of the
 * document's commands, or change them or what they read; those with the ones made to pages,
 * frames, threads and headers; those with the ones made to what the document is set by; those with
 * the ones made to the objects at their columns' tops and feet; those with the ones that put
 * pictures and uses of an artwork that holds text, or change them; those with the ones made to
 * the styles a text is made from, and to the values those name; those with the ones made to the
 * rows of tables; those with the ones that put forced line breaks, or take them out; those with
 * the ones made to marked words; those with the ones made to code; or those with the ones made to
 * drawings, their boxes and the lines between them. */
typedef enum edit_set
{
    EDITS_ANY,
    EDITS_LOCAL,
    EDITS_WRAPPED,
    EDITS_SCOPED,
    EDITS_PROBLEMS,
    EDITS_CALLS,
    EDITS_TEXTS,
    EDITS_SETTINGS,
    EDITS_EDGED,
    EDITS_PICTURED,
    EDITS_STYLED,
    EDITS_TABLED,
    EDITS_LINED,
    EDITS_MARKED,
    EDITS_CODED,
    EDITS_DRAWN,
    EDIT_SETS
} edit_set;

/* How often each kind is drawn; EDIT_END is in every set alike (kind_draw). */
static const unsigned kind_weights[EDIT_SETS][EDIT_KINDS] = {
    [EDITS_ANY] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 2, 8, 4, 2, 1, 3},
    [EDITS_LOCAL] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 2, 8, 4},
    /* No table stands beside a wrap (3122). */
    [EDITS_WRAPPED] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 0, 8, 4, 0, 0, 0, 25, 4, 6},
    [EDITS_SCOPED] = {12, 4, 6, 4, 10, 8, 4, 3, 4, 3,  2, 2, 3,
                      1,  8, 4, 1, 1,  2, 0, 0, 0, 10, 8, 6, 6},
    [EDITS_PROBLEMS] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 2,
                        8,  4, 2, 1, 2,  0, 0, 0, 0, 0, 0, 0, 25},
    /* Few notes: one typed into what a call shows has the text made whole from then on. */
    [EDITS_CALLS] = {20, 6, 8, 5, 12, 8, 3, 4, 1, 3, 3, 3, 2, 1,
                     8,  4, 2, 1, 1,  0, 0, 0, 0, 0, 0, 0, 0, 30},
    [EDITS_TEXTS] = {14, 4, 6, 4, 10, 6, 3, 4, 3, 2, 1, 4, 1, 0, 10,
                     4,  1, 1, 1, 0,  0, 0, 0, 0, 0, 0, 0, 0, 30},
    [EDITS_SETTINGS] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 2, 8,
                        4,  2, 1, 1, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 30},
    /* Hardly a note: with one, every such object stands at its line (3096). */
    [EDITS_EDGED] = {20, 6, 8, 5, 14, 10, 3, 4, 1, 3, 3, 3, 2, 2, 8, 4,
                     1,  1, 1, 9, 0,  6,  0, 0, 0, 0, 0, 0, 0, 0, 14},
    [EDITS_PICTURED] = {20, 6, 8, 5, 12, 8, 3, 4, 3, 3, 3, 3, 2, 2, 8, 4,
                        2,  1, 1, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 25},
    [EDITS_STYLED] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3, 3, 3, 2, 1, 8, 4, 2, 1, 0, [EDIT_STYLE] = 50},
    [EDITS_TABLED] = {20, 6, 8, 5, 12, 4, 3, 1, 3, 3, 3, 1, 2, 2, 12, 6, 1, 1, 1, [EDIT_ROW] = 60},
    [EDITS_LINED] = {20, 6, 8, 5, 12, 8, 3, 4, 3, 2, 3, 1, 1, 1, 8, 4, 2, 1, 1, [EDIT_LINE] = 25},
    [EDITS_MARKED] = {20, 6, 8, 5, 12, 8, 3, 4, 4, 3, 3, 1, 1, 1, 8, 4, 2, 1, 1, [EDIT_MARK] = 40},
    [EDITS_CODED] = {12, 3, 4, 3, 8, 6, 3, 3, 2, 1, 1, 1, 1, 1, 12, 5, 1, 1, 1, [EDIT_CODE] = 60},
    [EDITS_DRAWN] = {16, 5, 6, 4, 10, 6, 3, 4, 3, 2,
                     2,  2, 1, 1, 10, 5, 2, 1, 1, [EDIT_DRAWING] = 70}};

typedef struct change
{
    size_t from, to; /* Bytes of the text before the edit. */
    const char *insert;
    size_t length;
} change;

typedef struct edit
{
    edit_kind kind;
    litryn_u64 pace; /* 0: made at once; else its one insertion is typed (subject_type). */
    bool calls;      /* What it puts in may hold them, */
    bool paged;      /* or a page's number (writer). */
    size_t count;
    change changes[CHANGES];
    char inserted[INSERT_CAP];
} edit;

typedef struct random_state
{
    uint64_t state;
} random_state;

static uint64_t random_next(random_state *r)
{
    uint64_t z = r->state += 0x9e3779b97f4a7c15u;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

static size_t random_below(random_state *r, size_t bound)
{
    return bound ? (size_t)(random_next(r) % bound) : 0;
}

/* Text being written into a buffer of fixed room; what does not fit fails the test. */
typedef struct writer
{
    char *bytes;
    size_t length, room;
    /* Of a document that has calls, some in error, or the numbers of its pages: put_unwritten. */
    bool calls, paged;
} writer;

static void put(writer *w, const char *s)
{
    const size_t n = strlen(s);
    CHECK(n < w->room - w->length);
    memcpy(w->bytes + w->length, s, n + 1);
    w->length += n;
}

static void put_number(writer *w, const char *before, size_t number, const char *after)
{
    char digits[32];
    snprintf(digits, sizeof(digits), "%zu", number);
    put(w, before);
    put(w, digits);
    put(w, after);
}

/* A length in hundredths of an inch. */
static void put_inches(writer *w, const char *before, size_t hundredths)
{
    char length[64];
    snprintf(length, sizeof(length), "%s%zu.%02zuin", before, hundredths / 100, hundredths % 100);
    put(w, length);
}

/* The indentation of a line `level` deep, as the editor writes it. */
static void put_indent(writer *w, size_t level)
{
    for (; level; --level)
    {
        put(w, "  ");
    }
}

static const char *pick(random_state *r, const char *const *of, size_t count)
{
    return of[random_below(r, count)];
}

/* A shape text goes around, written in a paragraph or on a page. */
static void put_object(writer *w, random_state *r, bool in_text)
{
    static const char *const anchors[] = {"above", "top", "bottom"};
    static const char *const aligns[] = {"start", "center", "end"};
    static const char *const sides[] = {"largest", "both", "left", "right"};
    static const char *const wraps[] = {"bounds", "bounds", "bounds", "jump"};
    put(w, random_below(r, 2) ? "\\ellipse(" : "\\rectangle(");
    if (in_text && !random_below(r, 3))
    {
        put(w, "anchor: ");
        put(w, pick(r, anchors, 3));
        put(w, ", align: ");
        put(w, pick(r, aligns, 3));
    }
    else
    {
        put_inches(w, in_text ? "anchor: free, x: " : "x: ", random_below(r, 600));
        put_inches(w, ", y: ", random_below(r, 950));
    }
    put_inches(w, ", width: ", 30 + random_below(r, 220));
    put_inches(w, ", height: ", 30 + random_below(r, 220));
    put(w, ", fill: black, wrap: ");
    put(w, !in_text && random_below(r, 2) ? "outline" : pick(r, wraps, 4));
    put(w, ", wrap-side: ");
    put(w, pick(r, sides, 4));
    put(w, ")\n");
}

/* An object at its column's top or foot, or above its line: a shape before a paragraph's words, or
 * a figure on lines of its own. */
static void put_edge_object(writer *w, random_state *r)
{
    static const char *const anchors[] = {"top", "bottom", "top", "bottom", "above"};
    static const char *const captions[] = {"\\caption{The mill.}",
                                           "\\caption{The mill at low water.}", ""};
    const bool figure = !random_below(r, 3);
    put(w, figure ? "\\figure(anchor: " : "\\rectangle(anchor: ");
    put(w, pick(r, anchors, 5));
    put(w, figure ? "){\\rectangle(fill: black" : ", fill: black");
    put_inches(w, ", width: ", 30 + random_below(r, 200));
    put_inches(w, ", height: ", 10 + random_below(r, random_below(r, 5) ? 90 : 400));
    put(w, figure || random_below(r, 8) ? ")" : ", wrap: bounds)");
    put(w, figure ? pick(r, captions, 3) : "\n");
    put(w, figure ? "}\n\n" : "");
}

/* The picture the texts name, which every session is given. */
static const char picture_path[] = "images/a.png";

/* A picture, or a use of the artwork that holds text, at most `high` hundredths of an inch high,
 * or a picture as wide as a share of its column, `more` its options after that. */
static void put_picture_call(writer *w, random_state *r, size_t high, const char *more)
{
    const bool image = random_below(r, 2) != 0;
    put(w, image ? "\\image(\"" : "\\tag(alt: \"A tag\"");
    put(w, image ? picture_path : "");
    put(w, image ? "\"" : "");
    const size_t sized = random_below(r, 5);
    if (sized == 1 && image)
    {
        /* A share of its column. */
        char width[24];
        snprintf(width, sizeof(width), ", width: %zu%%", 10 + random_below(r, high) % 90);
        put(w, width);
    }
    else if (sized)
    {
        put_inches(w, ", height: ", 10 + random_below(r, high));
    }
    put(w, more);
    put(w, ")");
}

/* One off its line, before the words of a paragraph or as a figure on lines of its own. */
static void put_picture(writer *w, random_state *r)
{
    static const char *const places[] = {", anchor: above",   ", anchor: above, align: end",
                                         ", anchor: top",     ", anchor: bottom",
                                         ", anchor: outside", ", anchor: free, x: 1in, y: 0.05in"};
    static const char *const figures[] = {"\\figure{", "\\figure{", "\\figure(anchor: top){",
                                          "\\figure(anchor: bottom){"};
    static const char *const captions[] = {"\\caption{The mill.}",
                                           "\\caption{The mill at low water.}", ""};
    if (random_below(r, 2))
    {
        put_picture_call(w, r, 90, pick(r, places, 6));
        put(w, "\n");
        return;
    }
    put(w, pick(r, figures, 4));
    put_picture_call(w, r, random_below(r, 5) ? 120 : 400, "");
    put(w, pick(r, captions, 3));
    put(w, "}\n\n");
}

/* The objects of a drawing, as its lines name them. */
static const char *const boxes[] = {"one", "two", "three", "four"};

/* What a box holds, or what a line is labelled with. */
static const char *const box_words[] = {"Is it there?", "Save the page as it stands",  "Stop", "No",
                                        "Yes",          "A line \\newline and another"};

/* A box of a drawing on a line of its own: a frame as wide as its text or as it says, or a shape.
 */
static void put_box(writer *w, random_state *r, const char *name)
{
    if (!random_below(r, 5))
    {
        put(w, random_below(r, 2) ? "\\ellipse(" : "\\rectangle(");
        put(w, name);
        put_inches(w, ", width: ", 20 + random_below(r, 80));
        put_inches(w, ", height: ", 10 + random_below(r, 50));
        put(w, ", stroke: black)\n");
        return;
    }
    put(w, "\\frame(");
    put(w, name);
    if (!random_below(r, 3))
    {
        put_inches(w, ", width: ", 50 + random_below(r, 80));
    }
    put_inches(w, ", inset: ", 2 + random_below(r, 12));
    put(w, random_below(r, 3) ? ", stroke: black){" : "){");
    put(w, pick(r, box_words, 6));
    put(w, "}\n");
}

/* The end of a line: an object of the drawing, or a point of it. */
static void put_line_end(writer *w, random_state *r, const char *option)
{
    static const char *const points[] = {"",     "",        "",        ".left",    ".right",
                                         ".top", ".bottom", ".center", ".top-left"};
    put(w, option);
    put(w, pick(r, boxes, 4));
    put(w, pick(r, points, 9));
}

/* A line of a drawing from one of its objects to another on a line of its own, at times with a
 * label. One between an object and itself is in error, and so is one to an object taken away. */
static void put_tied_line(writer *w, random_state *r)
{
    static const char *const routes[] = {"", ", route: elbow", ", route: elbow",
                                         ", route: elbow, corner: 0.05in",
                                         ", route: elbow, turn-at: 0.15in"};
    static const char *const strokes[] = {"", ", stroke: (end: arrow)", ", stroke: (end: arrow)",
                                          ", stroke: (paint: black, width: 2pt, start: arrow)"};
    static const char *const labels[] = {"",
                                         "",
                                         ", label-at: 25%",
                                         ", label-at: 0.2in",
                                         ", label-side: center",
                                         ", label-side: bottom"};
    put_line_end(w, r, "\\line(from: ");
    put_line_end(w, r, ", to: ");
    put(w, pick(r, routes, 5));
    put(w, pick(r, strokes, 4));
    const bool labelled = random_below(r, 2) != 0;
    put(w, labelled ? pick(r, labels, 6) : "");
    put(w, labelled ? "){" : ")");
    put(w, labelled ? pick(r, box_words, 6) : "");
    put(w, labelled ? "}\n" : "\n");
}

/* A drawing: a group of boxes, some in a group of their own, and the lines between them, with
 * `place` among its options. It ends its last line. */
static void put_drawing(writer *w, random_state *r, const char *place)
{
    static const char *const arranged[] = {"arrange: column", "arrange: column", "arrange: row",
                                           "arrange: grid, columns: 2"};
    put(w, "\\group(");
    put(w, pick(r, arranged, 4));
    put_inches(w, ", gap: ", 10 + random_below(r, 50));
    put(w, place);
    put(w, "){\n");
    const size_t inner = random_below(r, 2) ? 2 : 4;
    for (size_t i = 0; i < inner; ++i)
    {
        put_box(w, r, boxes[i]);
    }
    if (inner < 4)
    {
        put_inches(w, "\\group(arrange: row, gap: ", 10 + random_below(r, 50));
        put(w, "){\n");
        put_box(w, r, boxes[2]);
        put_box(w, r, boxes[3]);
        put(w, "}\n");
    }
    for (size_t i = 0, n = 1 + random_below(r, 4); i < n; ++i)
    {
        put_tied_line(w, r);
    }
    put(w, "}\n");
}

/* A drawing on lines of its own, or one line with curves. */
static void put_drawn(writer *w, random_state *r)
{
    static const char *const places[] = {", anchor: above", ", anchor: above, align: left",
                                         ", anchor: above", ", anchor: top"};
    if (random_below(r, 4))
    {
        put_drawing(w, r, pick(r, places, 4));
        put(w, "\n");
        return;
    }
    put_inches(w, "\\path(stroke: black, anchor: above){\\move(x: 0in, y: ", random_below(r, 40));
    put_inches(w, ")\\to(x: 1in, y: 0.2in, via: (x: 0.5in, y: ", random_below(r, 60));
    put_inches(w, "))\\to(x: 2in, y: 0.3in, radius: ", 60 + random_below(r, 60));
    put(w, ")}\n\n");
}

static const char *const words[] = {"a",
                                    "the",
                                    "of",
                                    "and",
                                    "tide",
                                    "mill",
                                    "water",
                                    "harbour",
                                    "quiet",
                                    "early",
                                    "boats",
                                    "office",
                                    "typesetting",
                                    "paragraph",
                                    "caf\xc3\xa9",
                                    "na\xc3\xafve",
                                    "responsibility",
                                    "\xe2\x80\x93",
                                    "interpretation",
                                    "river",
                                    "stone",
                                    "field",
                                    "light",
                                    "between",
                                    "afternoon",
                                    "fjord",
                                    "waffle"};

static void put_words(writer *w, random_state *r, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        put(w, i ? " " : "");
        put(w, words[random_below(r, sizeof(words) / sizeof(words[0]))]);
    }
}

/* What shows no byte of the text as it is written there: nothing at all or what a heading says, a
 * number of the pages, and in a document of calls one that shows only what it makes, or stands in
 * as its own bytes. */
static void put_unwritten(writer *w, random_state *r)
{
    static const char *const what[] = {
        "",           "\\ref(begins)", "\\page-number", "\\page-count", "\\ref(nothing)",
        "\\nosuch{}", "\\said{}"};
    const size_t k = random_below(r, (w->paged ? 4u : 2u) + (w->calls ? 3u : 0u));
    put(w, what[k < 2 || w->paged ? k : k + 2]);
}

/* What a body holds: `count` words, or at times nothing that is written there. */
static void put_body(writer *w, random_state *r, size_t count)
{
    if (random_below(r, 8))
    {
        put_words(w, r, count);
    }
    else
    {
        put_unwritten(w, r);
    }
}

/* A footnote, or, `ends`, an endnote at times. */
static void put_note(writer *w, random_state *r, bool ends)
{
    put(w, ends && random_below(r, 2) ? "\\endnote{" : "\\footnote{");
    if (!random_below(r, 6))
    {
        put_unwritten(w, r);
        put(w, "}");
        return;
    }
    put_words(w, r, 3 + random_below(r, random_below(r, 8) ? 12 : 90));
    if (!random_below(r, 6))
    {
        put(w, ".\n\n");
        put_body(w, r, 3 + random_below(r, 12));
    }
    put(w, ".}");
}

/* A call in error, which stands in as its bytes (LANGUAGE "Problems and their stand-ins"): of no
 * command, with an option its command has not or a value it does not take, or naming nothing. So do
 * braces that open no command's body. */
static void put_problem(writer *w, random_state *r)
{
    static const char *const calls[] = {"\\nosuch{",
                                        "\\color(nocolour){",
                                        "\\strong(weight: heavy){",
                                        "\\format(font-size: 3zz){",
                                        "\\footnote(nothing: 1){",
                                        "\\nosuch",
                                        "\\ref(nothing)",
                                        "\\image(\"nothing.png\", width: 1in)",
                                        "{"};
    const char *call = pick(r, calls, sizeof(calls) / sizeof(calls[0]));
    put(w, call);
    if (call[strlen(call) - 1] == '{')
    {
        put_words(w, r, 1 + random_below(r, 5));
        put(w, "}");
    }
}

/* What a document of calls declares: values, a style and a helper its commands name, and commands
 * that show their body, once or twice, make notes and collect them, make headings, lists, in a note
 * too and numbered by the heading they stand under, references, pictures and page numbers, and some
 * that for some arguments never end, in text, for a visual and for an option's value. Each on one
 * line: a text's opening is found by its line's end. */
static const char calls_declared[] =
    "\\let(rust: (r: 180, g: 80, b: 40))\n\\let(wide: 3mm)\n\\style(quiet, font-size: 9pt)\n"
    "\\lua{function loud(s) return s .. '!' end}\n"
    "\\command(term, takes: inline){ return doc.strong{body = doc.forward(body)} }\n"
    "\\command(noted, takes: inline){ return doc.content{doc.forward(body), "
    "doc.footnote{body = doc.content{'On ', doc.forward(body), '.'}}} }\n"
    "\\command(marked, takes: inline){ return doc.content{doc.forward(body), "
    "doc.endnote{body = 'An aside.'}} }\n"
    "\\command(counted, takes: inline){ return doc.footnote{body = doc.list{kind = 'numbered', "
    "numbering = '{2}.{n}', body = {doc.item{body = doc.forward(body)}, "
    "doc.item{body = 'More.'}}}} }\n"
    "\\command(back, returns: blocks){ return doc.content{"
    "doc.heading{level = 2, numbering = 'arabic', body = 'Notes'}, doc.endnotes(), "
    "doc.heading{level = 2, numbering = 'arabic', body = 'After'}} }\n"
    "\\command(shade, takes: inline){ return doc.color{color = 'rust', "
    "body = doc.format{style = 'quiet', body = doc.forward(body)}} }\n"
    "\\command(patch, inputs: (w: 1mm)){ return doc.rectangle{width = w, height = 3 * mm, "
    "fill = 'rust'} }\n"
    "\\command(said, takes: inline){ return doc.content{'(', doc.forward(body), ')'} }\n"
    "\\command(where){ return doc.content{'page ', doc.page_number(), ' of ', "
    "doc.page_count()} }\n"
    "\\command(sec, inputs: (name: symbol), takes: inline, returns: blocks){ return doc.content{"
    "doc.heading{level = 2, id = name, numbering = 'arabic', body = doc.forward(body)}, "
    "doc.content{'See ', doc.ref{target = name}, '.'}} }\n"
    "\\command(steps, inputs: (count: 3, by: 0), returns: blocks){ local items = {} "
    "for i = 1, count do items[i] = doc.item{body = loud('Step ' .. i)} end "
    "return doc.list{kind = 'numbered', numbering = by > 0 and '{2}.{n}' or nil, body = items} }\n"
    "\\command(aside, takes: blocks, returns: blocks){ return doc.block{align = 'end', "
    "body = doc.forward(body)} }\n"
    "\\command(twice, takes: blocks, returns: blocks){ return doc.content{doc.forward(body), "
    "doc.block{align = 'end', body = doc.forward(body)}} }\n"
    "\\command(listed, returns: blocks){ return doc.contents{page_numbers = true} }\n"
    "\\command(turns, inputs: (n: 0)){ while n > 1 do end return 'turn ' .. n }\n"
    "\\command(box, inputs: (k: 0), returns: visual){ while k > 1 do end "
    "return doc.rectangle{width = k * mm, height = 2 * mm} }\n"
    "\\command(breadth, inputs: (w: 0), returns: length){ while w > 2 do end return w * mm }\n";

/* A call in a paragraph, at times with nothing in it, `noting` one that makes a note too, or a
 * reference to what one may make. */
static void put_call(writer *w, random_state *r, bool noting)
{
    static const char *const calls[] = {"\\term{",
                                        "\\shade{",
                                        "\\where",
                                        "\\patch(w: wide)",
                                        "\\patch(w: 2mm)",
                                        "\\turns(n: 1)",
                                        "\\turns(n: 2)",
                                        "\\turns(n: 3)",
                                        "\\box(k: 1)",
                                        "\\box(k: 2)",
                                        "\\rectangle(width: \\breadth(w: 2), height: 3mm)",
                                        "\\format(font-size: \\breadth(w: 3)){",
                                        "\\ref(s",
                                        "\\said{",
                                        "\\noted{",
                                        "\\marked{",
                                        "\\counted{"};
    const char *call = pick(r, calls, sizeof(calls) / sizeof(calls[0]) - (noting ? 0 : 3));
    put(w, call);
    if (call[strlen(call) - 1] == '{')
    {
        put_words(w, r, random_below(r, 6));
        put(w, "}");
    }
    else if (call[strlen(call) - 1] == 's')
    {
        put_number(w, "", random_below(r, 12), ")");
    }
}

static void put_list(writer *w, random_state *r)
{
    put(w, random_below(r, 2) ? "\\list(kind: numbered){" : "\\list{");
    for (size_t i = 0, n = 1 + random_below(r, 4); i < n; ++i)
    {
        put(w, "\\item{");
        put_body(w, r, 1 + random_below(r, 25));
        put(w, "}\n");
    }
    put(w, "}");
}

/* A table; at times of so many rows that it stands on several pages, with some repeated there. */
static void put_table(writer *w, random_state *r)
{
    const bool breaks = !random_below(r, 3);
    const size_t rows = breaks ? 20 + random_below(r, 50) : 1 + random_below(r, 8);
    put(w, "\\table");
    if (breaks)
    {
        put_number(w, "(header-rows: ", random_below(r, 3), "");
        put_number(w, ", footer-rows: ", random_below(r, 2), ")");
    }
    put(w, "{");
    for (size_t i = 0; i < rows; ++i)
    {
        put(w, "\\row{");
        put_body(w, r, 1 + random_below(r, 3));
        put(w, " | ");
        put_body(w, r, 1 + random_below(r, 14));
        put(w, "}\n");
    }
    put(w, "}");
}

enum
{
    TABLE_COLUMNS = 3
};

/* A cell written with `option`, or with none a bare one, one with an option of its own, at times
 * one in error, or one holding a list, a note or two paragraphs. */
static void put_cell(writer *w, random_state *r, const char *option)
{
    static const char *const options_of[] = {"fill: (gray: 90%)", "vertical-align: center",
                                             "inset: 6pt"};
    const size_t what = random_below(r, 60);
    if (!option && what >= 24)
    {
        put_body(w, r, random_below(r, 14));
        if (what < 28)
        {
            put_note(w, r, false);
        }
        return;
    }
    option = option ? option : !what ? "fill: nocolour" : what <= 12 ? options_of[what % 3] : NULL;
    put(w, option ? "\\cell(" : "\\cell");
    put(w, option ? option : "");
    put(w, option ? "){" : "{");
    if (what >= 20)
    {
        put_list(w, r);
    }
    else
    {
        put_body(w, r, 1 + random_below(r, 9));
        if (!random_below(r, 4))
        {
            put(w, "\n\n");
            put_body(w, r, 1 + random_below(r, 9));
        }
    }
    put(w, "}");
}

/* A row whose cells stand in the columns none above spans into, `down` how many more rows each does
 * (kept as the row leaves it), with `left` rows to span, itself among them; now and then with a
 * cell too many. */
static void put_row(writer *w, random_state *r, size_t down[TABLE_COLUMNS], size_t left)
{
    static const char *const opened[] = {"\\row(fill: (gray: 85%)){", "\\row(min-height: 0.4in){"};
    put(w, random_below(r, 8) ? "\\row{" : pick(r, opened, 2));
    bool any = false;
    for (size_t c = 0; c < TABLE_COLUMNS; ++c)
    {
        if (down[c])
        {
            --down[c];
            continue;
        }
        put(w, any ? " | " : "");
        any = true;
        const size_t what = random_below(r, 12);
        if (!what && c + 1 < TABLE_COLUMNS && !down[c + 1])
        {
            put_cell(w, r, "span: 2");
            ++c;
        }
        else if (what == 1 && c && left > 1) /* Each row has a cell of its own, its first. */
        {
            char option[24];
            down[c] = 1 + random_below(r, left > 3 ? 2 : left - 1);
            snprintf(option, sizeof(option), "row-span: %zu", down[c] + 1);
            put_cell(w, r, option);
        }
        else
        {
            put_cell(w, r, NULL);
        }
    }
    put(w, random_below(r, 40) ? "}" : " | more}");
}

/* What `column-align` says, or nothing. */
static const char *aligned_columns(random_state *r)
{
    static const char *const aligns[] = {"", "", "", ", column-align: end",
                                         ", column-align: [start, center, end]"};
    return pick(r, aligns, 5);
}

/* A table of rows with cells of every kind, its caption before or after them, some of them
 * repeated where it breaks. */
static void put_rich_table(writer *w, random_state *r)
{
    static const char *const set[] = {", alternate-fill: (gray: 95%)",
                                      ", column-widths: [1fr, 2fr, 1fr]", ", row-rule: black",
                                      ", width: 80%"};
    const size_t captioned = random_below(r, 4);
    const size_t headers = random_below(r, 3);
    const size_t footers = random_below(r, 3) % 2;
    const size_t rows = headers + footers + 1 + random_below(r, random_below(r, 3) ? 12 : 60);
    size_t down[TABLE_COLUMNS] = {0};
    put_number(w, "\\table(header-rows: ", headers, "");
    put_number(w, ", footer-rows: ", footers, "");
    for (size_t i = random_below(r, 3); i; --i)
    {
        put(w, set[random_below(r, 2) + 2 * (i - 1)]);
    }
    put(w, aligned_columns(r));
    put(w, "){");
    for (size_t i = 0; i < rows + 2; ++i)
    {
        const bool caption = i == 0 || i == rows + 1;
        if (caption && captioned != (i ? 1 : 0))
        {
            continue;
        }
        put(w, random_below(r, 6) ? "\n" : random_below(r, 2) ? "\n\n" : "");
        put_indent(w, random_below(r, 6) ? 1 : 0);
        if (caption)
        {
            put(w, "\\caption{");
            put_body(w, r, 1 + random_below(r, 9));
            put(w, "}");
        }
        else
        {
            const size_t end = i <= headers ? headers : i <= rows - footers ? rows - footers : rows;
            put_row(w, r, down, end + 1 - i);
        }
    }
    put(w, random_below(r, 4) ? "\n}" : "}");
}

/* How many of a document's paragraphs have a footnote; ENDS: some, endnotes among them, which its
 * text's end collects (put_end). */
typedef enum note_use
{
    NOTES_NONE,
    NOTES_SOME,
    NOTES_ENDS,
    NOTES_EVERYWHERE
} note_use;

static void put_paragraph(writer *w, random_state *r, note_use notes)
{
    if (notes != NOTES_EVERYWHERE && !random_below(r, 24))
    {
        put_unwritten(w, r);
        return;
    }
    /* Mostly ordinary paragraphs, some of a few words and a few of several hundred. */
    const size_t shape = random_below(r, 40);
    const size_t count =
        !shape ? 150 + random_below(r, 250) : 1 + random_below(r, shape < 8 ? 12 : 80);
    const size_t half = count / 2;
    put(w, "The ");
    put_words(w, r, half);
    if (notes == NOTES_EVERYWHERE || (notes && !random_below(r, 3)))
    {
        put_note(w, r, notes == NOTES_ENDS);
    }
    put(w, " ");
    if (!random_below(r, 8))
    {
        put(w, "\\strong{");
        put_words(w, r, 1 + random_below(r, 5));
        put(w, "} ");
    }
    put_words(w, r, count - half);
    put(w, ".");
}

static const char forced_break[] = "\\newline()";
static const char tab[] = "\\tab()";

/* A paragraph of lines its author ends: many of a few words each, as in a listing, or some of up to
 * several hundred, as in a verse; at times beside a drop cap or with tabs, at a line's start or
 * among its words, to stops of its own or none. */
static void put_lined(writer *w, random_state *r, note_use notes)
{
    const bool verse = !random_below(r, 3);
    static const char *const openings[] = {"\\block(drop-cap: 2){The ", "\\block(drop-cap: 2){The ",
                                           "\\block(tab-stops: [20mm, 45mm]){The ",
                                           "\\block(tab-stops: [20mm, (at: end, align: end)]){The ",
                                           "The "};
    const size_t opening = random_below(r, 15);
    const bool block = opening < 4;
    const bool tabbed = opening >= 2 && opening <= 4;
    const size_t lines = 2 + random_below(r, verse ? 5 : 60);
    const size_t noted = notes && !random_below(r, 3) ? random_below(r, lines) : lines;
    put(w, block ? openings[opening] : "The ");
    for (size_t i = 0; i < lines; ++i)
    {
        put(w, i ? forced_break : "");
        if (tabbed && random_below(r, 2))
        {
            put_words(w, r, random_below(r, 4));
            put(w, tab);
        }
        put_words(w, r, 1 + random_below(r, verse ? 300 : 12));
        if (i == noted)
        {
            put_note(w, r, notes == NOTES_ENDS);
        }
    }
    put(w, block ? ".}" : ".");
}

static const char *const mark_openings[] = {
    "\\strong{",
    "\\emph{",
    "\\strike{",
    "\\underline{",
    "\\format(underline: true, text-stroke: (width: 0.5pt)){",
    "\\color(#b45028){",
    "\\format(font-size: 10pt){",
    "\\format(language: \"fr\"){",
    "\\link(\"https://example.org/a\"){",
    "\\link(\"https://example.org/b\"){",
    "^{"};

enum
{
    MARK_OPENINGS = sizeof(mark_openings) / sizeof(mark_openings[0])
};

/* Words with others among them marked, `count` times: at times two marks beside one another, a mark
 * with the space beside it or inside another, a formula, or, with `notes`, a note, and in a
 * document of calls one of its commands. */
static void put_marked_words(writer *w, random_state *r, size_t count, note_use notes)
{
    for (size_t i = 0; i < count; ++i)
    {
        const size_t what = random_below(r, 40);
        if (what < 4)
        {
            put(w, what < 2 ? " " : "");
            put(w, "\\(x^2\\)");
        }
        else if (what == 4 && notes)
        {
            put_note(w, r, notes == NOTES_ENDS);
        }
        else if (what > 36 && w->calls)
        {
            put(w, " ");
            put_call(w, r, false);
        }
        else
        {
            const bool inside = what == 5;
            put(w, i && what < 8 ? "" : " ");
            put(w, inside ? "\\format(font-weight: 700){" : "");
            put(w, pick(r, mark_openings, MARK_OPENINGS));
            put(w, what == 8 ? " " : "");
            put_words(w, r, 1 + random_below(r, 3));
            put(w, what == 9 ? " }" : "}");
            put(w, inside ? " so}" : "");
        }
        put(w, random_below(r, 8) ? " " : ", ");
        put_words(w, r, 1 + random_below(r, 6));
    }
}

/* A paragraph with many of its words marked, most of them long enough to be realized in several
 * parts: in the text itself, in a list's item or a quote, in what sets it otherwise, in a heading,
 * in a note's body, or, as much as a column holds, in a cell or a caption, one in a cell of a
 * list's item too, and in a cell of a table in an endnote collected in an item; in a document of
 * calls at times handed to a command that shows it once or twice. */
static void put_marked(writer *w, random_state *r, note_use notes)
{
    static const char *const around[][2] = {
        {"\\list{\\item{The ", "}\n\\item{light}}"},
        {"\\quote{The ", "}"},
        {"\\format(font-size: 11pt){The ", "}"},
        {"The tide and \\emph{the ", "} harbour."},
        {"\\underline{\\color(gray){The ", "}}"},
        {"\\heading(level: 2, numbering: \"{n}.\"){The ", "}"},
        {"The harbour\\footnote{The ", "} is quiet."},
        {"The harbour\\endnote{The ", "} is quiet.\n\n\\endnotes"},
        {"\\table(column-widths: [1fr, 6fr]){\\row{light | \\cell{The ", "}}\n\\row{of | river}}"},
        {"\\table{\\caption{The ", "}\\row{stone | river}}"},
        {"\\table{\\row{stone | river}\n\\caption{The ", "}}"},
        {"\\figure{\\image(\"images/a.png\", height: 0.5in)\\caption{The ", "}}"},
        {"\\list{\\item{\\table(header-rows: 1, footer-rows: 1){\\row{stone | light}\n"
         "\\row{\\cell{\\figure{\\caption{The ",
         "}\\image(\"images/a.png\", height: 0.5in)}} | tide}\n\\row{of | river}\n"
         "\\row{mill | quiet}}}}"},
        {"The harbour\\endnote{\\table(header-rows: 1){\\row{stone | light}\n\\row{\\cell{The ",
         "} | tide}\n\\row{of | river}}} is quiet.\n\n\\list{\\item{\\endnotes}}"}};
    static const char *const called[][2] = {{"\\aside{The ", "}"},
                                            {"\\twice{The ", "}"},
                                            {"The tide \\said{the ", "} harbour."},
                                            {"\\list{\\item{\\twice{The ", "}}\n\\item{light}}"}};

    enum
    {
        AROUND = sizeof(around) / sizeof(around[0]),
        NOTED = 6, /* The first of them that no note stands in, */
        HELD = 8   /* and that no column parts. */
    };

    const size_t inside = random_below(r, 2 * AROUND);
    const bool handed = w->calls && inside >= AROUND && random_below(r, 2);
    const char *const *const round = inside < AROUND ? around[inside]
                                     : handed        ? called[random_below(r, 4)]
                                                     : NULL;
    put(w, round ? round[0] : "The ");
    put_words(w, r, 1 + random_below(r, 8));
    const bool held = round && !handed && inside >= HELD;
    const size_t least = held ? 34 : 10;
    put_marked_words(w, r,
                     least + random_below(r, held                 ? 8
                                             : random_below(r, 3) ? 60
                                                                  : 160),
                     !handed && (!round || inside < NOTED) ? notes : NOTES_NONE);
    put(w, ".");
    put(w, round ? round[1] : "");
}

/* Lines of code, `count` of them: blank, indented further, with braces that close on the line or a
 * later one, and with what is markup in prose. `brackets`: those of a literal group, where a brace
 * may stand alone. */
static void put_code_lines(writer *w, random_state *r, size_t count, bool brackets)
{
    static const char *const held[] = {
        "if tide > 2 {", "} else {",      "return {light, river}", "\\strong{no mark}",
        "-- no comment", "a = {b = {1}}", "\\(x\\) | \"stone\"",   "tide(harbour, 2)  -- twice"};
    const bool shared = random_below(r, 3) != 0; /* Every line is indented as far at the least. */
    size_t open = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t what = random_below(r, 24);
        put(w, i ? "\n" : "");
        if (what == 0)
        {
            put(w, random_below(r, 2) ? "" : "   ");
            continue;
        }
        put(w, shared ? "  " : "");
        put(w, random_below(r, 3) ? "" : random_below(r, 2) ? "    " : "\t");
        if (what > 8)
        {
            put_words(w, r, 1 + random_below(r, what == 9 ? 40 : 8));
            continue;
        }
        const char *const line = held[what - 1];
        if (what < 3 && !brackets && (what == 1 ? i + 1 == count : !open))
        {
            put(w, "end");
            continue;
        }
        open += what == 1;
        put(w, line);
    }
    for (; open && !brackets; --open)
    {
        put(w, "\n}");
    }
}

static const char *const code_openings[][2] = {{"\\verbatim{", "}"},
                                               {"\\verbatim[[", "]]"},
                                               {"\\verb{", "}"},
                                               {"\\strong[[", "]]"},
                                               {"\\format(font-size: 9pt)[=[", "]=]"},
                                               {"\\verbatim(font-size: 8pt){", "}"}};

enum
{
    CODE_OPENINGS = sizeof(code_openings) / sizeof(code_openings[0])
};

/* Code, most of it in as many lines as are realized in several parts: in the text itself, in a
 * list's item, a quote or a \\block, in a note's body, or, as much as a column holds, in a cell. */
static void put_coded(writer *w, random_state *r, note_use notes)
{
    static const char *const around[][2] = {{"\\list{\\item{The tide\n\n", "\n}\n\\item{light}}"},
                                            {"\\quote{The tide\n\n", "\n}"},
                                            {"\\block(align: start){\n", "\n}"},
                                            {"The harbour\\footnote{The tide\n\n", "\n} is quiet."},
                                            {"\\table{\\row{light | \\cell{", "}}}"}};

    enum
    {
        AROUND = sizeof(around) / sizeof(around[0]),
        NOTED = 3, /* The first of them that needs notes, */
        HELD = 4   /* and that no column parts. */
    };

    const size_t inside = random_below(r, 3 * AROUND);
    const char *const *const round =
        inside < AROUND && (inside != NOTED || notes) ? around[inside] : NULL;
    const char *const *const opening =
        code_openings[random_below(r, 2) ? 0 : random_below(r, CODE_OPENINGS)];
    const bool lined = random_below(r, 6) != 0; /* The delimiters stand on lines of their own. */
    const size_t lines = round && inside == HELD ? 1 + random_below(r, 12)
                         : random_below(r, 4)    ? 1 + random_below(r, 40)
                                                 : 60 + random_below(r, 160);
    put(w, round ? round[0] : random_below(r, 3) ? "" : "The river ");
    put(w, opening[0]);
    put(w, lined ? "\n" : "");
    put_code_lines(w, r, lines, opening[1][0] == ']');
    put(w, lined ? "\n" : "");
    put(w, lined && !random_below(r, 4) ? "  " : "");
    put(w, opening[1]);
    put(w, random_below(r, 4) || round ? "" : " and on.");
    put(w, round ? round[1] : "");
}

/* What a document holds besides paragraphs. */
typedef struct document_shape
{
    note_use notes;
    bool structure, contents;
    bool objects;    /* Text goes around some, in its paragraphs, on a page and on every page. */
    bool scoped;     /* Lists, \\blocks and \\quotes inside one another, */
    unsigned around; /* at times all of it inside one (arounds). */
    bool problems;   /* Some paragraphs end with a call in error, */
    bool calls;      /* or with one of the document's commands, others are one; */
    bool noting;     /* some of them make a note. */
    bool ligatures;  /* Set in a face that joins letters of its words. */
    bool texts;      /* Several texts, in paginates and through frames on pages between them. */
    bool settings;   /* Its \\document and its \\style set more, and some \\blocks do. */
    bool edges;      /* Some paragraphs hold an object at their column's top or foot. */
    bool pictures;   /* Pictures and an artwork that holds text stand in lines and off them. */
    bool styles;     /* Some paragraphs and words are made from the styles it declares. */
    bool tables;     /* Tables of every kind of row and cell stand between its paragraphs. */
    bool lined;      /* Most paragraphs have forced line breaks, some tabs. */
    bool marked;     /* Some have many of their words marked, and calls too in some documents. */
    bool coded;      /* Code stands between its paragraphs and in them, much of it long. */
    bool drawings;   /* Groups of boxes with lines between them stand in its text and on a page. */
    bool paged;      /* Its text holds numbers of its pages, so it is set again once they stand. */
    bool plates;     /* Pages are written in its text, and its contents takes several. */
    unsigned columns;
} document_shape;

/* What stands round a whole text, and what ends it. */
static const char *const arounds[][2] = {{"", ""},
                                         {"\\block(align: start){\n", "}\n"},
                                         {"\\list{\\item{\n", "}}\n"}};

/* How a construct is written: going on from what stands before it, on lines of its own indented as
 * the editor writes them, or with blank lines before each of these too. */
enum
{
    LINES_NONE,
    LINES_OWN,
    LINES_APART,
    LINE_USES
};

static void put_blanks(writer *w, random_state *r, size_t count)
{
    for (; count; --count)
    {
        put(w, random_below(r, 2) ? "\n" : "   \n");
    }
}

/* What stands before a line of a construct, `level` deep, that begins where a line ended (`begun`)
 * or in one. */
static void put_line(writer *w, random_state *r, size_t lines, size_t level, bool begun)
{
    if (lines == LINES_NONE)
    {
        return;
    }
    put(w, begun ? "" : "\n");
    put_blanks(w, r, lines == LINES_APART ? 1 + random_below(r, 2) : 0);
    put_indent(w, level);
}

/* A paragraph, or a list, a \\block or a \\quote of `depth` levels of them at most, SCOPED_DEPTH
 * outermost, its lines as `put_line` writes them. */
static void put_scoped(writer *w, random_state *r, note_use notes, unsigned depth)
{
    static const char *const openings[] = {"\\block(align: start){", "\\block(leading: 15pt){",
                                           "\\quote{", "\\align(end){"};
    const size_t at = depth ? random_below(r, 20) : 20;
    if (at >= 8)
    {
        put_paragraph(w, r, notes);
        return;
    }
    const bool list = at < 5;
    const size_t lines = random_below(r, LINE_USES);
    const size_t level = 2 * (size_t)(SCOPED_DEPTH - depth);
    if (w->length && w->bytes[w->length - 1] == '\n')
    {
        put_line(w, r, lines, level, true);
    }
    put(w, !list                ? openings[random_below(r, 4)]
           : random_below(r, 3) ? "\\list{"
                                : "\\list(kind: numbered){");
    for (size_t i = 0, n = list ? 1 + random_below(r, 5) : 1; i < n; ++i)
    {
        put(w, i && lines == LINES_NONE ? "\n" : "");
        put_line(w, r, lines, list ? level + 1 : 0, false);
        put(w, list ? "\\item{" : "");
        for (size_t k = 0, m = 1 + random_below(r, list ? 2 : 4); k < m; ++k)
        {
            /* A list or a \\block on the line after a paragraph's last, as the editor puts one
             * into an item; two paragraphs written so are one. */
            put(w, !k ? "" : random_below(r, 3) ? "\n\n" : "\n");
            put_scoped(w, r, notes, depth - 1);
        }
        put(w, list ? "}" : "");
    }
    put_line(w, r, lines, level, false);
    put(w, "}");
}

/* A call that makes blocks: a heading with a reference to it, a list, or paragraphs set at the
 * end, those written in it, with `noting` one with notes; or, `noting`, the endnotes so far between
 * two headings. */
static void put_blocks_call(writer *w, random_state *r, bool noting)
{
    const size_t at = random_below(r, noting ? 4 : 3);
    if (at == 0)
    {
        put_number(w, "\\sec(name: s", random_below(r, 12), "){");
        put_words(w, r, 1 + random_below(r, 4));
        put(w, "}");
    }
    else if (at == 1)
    {
        put_number(w, "\\steps(count: ", 1 + random_below(r, 4), "");
        put_number(w, ", by: ", random_below(r, 2), ")");
    }
    else if (at == 3)
    {
        put(w, "\\back");
    }
    else
    {
        put(w, random_below(r, 3) ? "\\aside{" : "\\twice{");
        put_paragraph(w, r, noting ? NOTES_SOME : NOTES_NONE);
        put(w, "\n\n");
        put_paragraph(w, r, NOTES_NONE);
        put(w, "}");
    }
}

/* What a document may be set by, each with the values a run gives it: first what a text takes, a
 * \\style's and a \\block's too, then what is the \\document's alone. */
enum
{
    TEXT_OPTIONS = 16,
    OPTIONS = 31
};

static const char *const options[OPTIONS][4] = {
    {"hyphenate-across", "false", "spread", "true"},
    {"tracking", "0.03em", "-0.02em", "0em"},
    {"word-spacing", "(min: 75%, desired: 110%, max: 150%)", "(max: 160%)", "(min: 90%)"},
    {"letter-spacing", "(min: -2%, desired: 1%, max: 3%)", "(max: 2%)", "(min: -3%)"},
    {"font-size", "11pt", "14pt", "10.5pt"},
    {"leading", "15pt", "1.4em", "18pt"},
    {"align", "start", "justify", "outside"},
    {"first-indent", "1em", "0.25in", "0pt"},
    {"start-indent", "0.4in", "1em", "0pt"},
    {"space-after", "3pt", "0pt", "12pt"},
    {"widows", "3", "1", "2"},
    {"orphans", "3", "1", "2"},
    {"keep-together", "true", "false", "true"},
    {"language", "\"da\"", "\"de\"", "\"en-us\""},
    {"composer", "line", "paragraph", "line"},
    {"color", "(r: 120, g: 20, b: 20)", "#1e5a8c", "black"},
    {"title", "\"One\"", "\"Two words\"", "\"\""},
    {"keywords", "[\"tide\"]", "[\"tide\", \"mill\"]", "[]"},
    {"binding", "left", "right", "none"},
    {"first-page", "left", "right", "left"},
    {"size", "a5", "letter", "a6"},
    {"margin", "0.5in", "(inside: 1in, outside: 0.5in)", "1in"},
    {"columns", "2", "3", "1"},
    {"header", "{Draft}", "{Page \\page-number}", "none"},
    {"footer", "{\\page-number of \\page-count}", "(left: {Left}, rest: {Right})", "none"},
    {"baseline-grid", "14pt", "16pt", "12pt"},
    {"footnote-space", "12pt", "4pt", "0pt"},
    {"footnote-rule", "none", "(width: 1pt, gap: 6pt)", "none"},
    {"date", "\"2026-12-14\"", "\"2025-01-02\"", "\"2026-12-14\""},
    {"hyphenate-exceptions", "(en-us: [\"har-bour\"])",
     "(en-us: [\"respon-sibility\", \"wa-ter\"])", "()"},
    {"decorations", "\\rectangle(x: 1in, y: 1in, width: 1in, height: 0.5in, wrap: bounds)", "none",
     "\\rectangle(x: 3in, y: 2in, width: 1in, height: 0.5in)"}};

static void put_option(writer *w, random_state *r, const char *const *option)
{
    put(w, option[0]);
    put(w, ": ");
    put(w, option[1 + random_below(r, 3)]);
}

/* Up to `most` of the first `of` options, behind others; at times one of them twice. */
static void put_options(writer *w, random_state *r, size_t most, size_t of)
{
    for (size_t i = 0, n = random_below(r, most + 1); i < n; ++i)
    {
        put(w, ", ");
        put_option(w, r, options[random_below(r, 2) ? random_below(r, 4) : random_below(r, of)]);
    }
}

/* What a styled document declares: two values, and styles of paragraphs, of words and of elements,
 * some built on others; an object is drawn by one of them too. */
static const char styles_declared[] =
    "\\let(wide: 0.25in)\n\\let(rust: (r: 180, g: 80, b: 40))\n"
    "\\style(plain, first-indent: 1em)\n\\style(quiet, base: plain, font-size: 10pt)\n"
    "\\style(loud, font-size: 14pt, color: rust)\n"
    "\\style(boxed, fill: (gray: 90%), inset: 4pt, start-indent: wide, box-width: text)\n"
    "\\style(marked, color: rust)\n\\style(framed, fill: (gray: 80%), space-after: 3pt)\n"
    "\\style(for: \\heading(level: 2), base: loud, numbering: \"{n}.\", label-style: marked)\n"
    "\\style(for: \\quote, start-indent: 0.4in)\n\\style(for: \\list, space-after: 3pt)\n"
    "\\style(for: \\strong, color: rust)\n\\style(for: \\footnote, font-size: 9pt)\n"
    "\\artwork(stamp){\\rectangle(style: framed, x: 0.2in, y: 0.2in, width: 0.5in, "
    "height: 0.3in)}\n";

enum
{
    STYLE_NAMES = 6
};

static const char *const style_names[STYLE_NAMES] = {"plain", "quiet",  "loud",
                                                     "boxed", "marked", "framed"};

/* Paragraphs, a list or words made from the styles, some inside others. */
static void put_styled(writer *w, random_state *r, note_use notes)
{
    const size_t what = random_below(r, 8);
    if (what == 5)
    {
        put(w, "\\list(style: ");
        put(w, pick(r, style_names, STYLE_NAMES));
        put(w, "){\\item{");
        put_words(w, r, 1 + random_below(r, 20));
        put(w, "}\n\\item{");
        put_words(w, r, 1 + random_below(r, 9));
        put(w, "}}\n\n");
        return;
    }
    if (what == 6)
    {
        put(w, "The \\format(marked){");
        put_words(w, r, 1 + random_below(r, 6));
        put(w, "} ");
        put_words(w, r, 1 + random_below(r, 30));
        put(w, ".\n\n");
        return;
    }
    put(w, what == 7 ? "\\quote{" : "\\block(");
    put(w, what == 7 ? "" : pick(r, style_names, STYLE_NAMES));
    put(w, what == 7 ? "" : what == 4 ? ", drop-cap: 2, drop-cap-style: marked){" : "){");
    put_paragraph(w, r, notes);
    for (size_t n = random_below(r, 3); n; --n)
    {
        const bool inside = !random_below(r, 3);
        put(w, "\n\n");
        put(w, inside ? "\\block(" : "");
        put(w, inside ? pick(r, style_names, STYLE_NAMES) : "");
        put(w, inside ? "){" : "");
        put_paragraph(w, r, notes);
        put(w, inside ? "}" : "");
    }
    put(w, "}\n\n");
}

static void put_block(writer *w, random_state *r, const document_shape *shape)
{
    if (shape->styles && !random_below(r, 3))
    {
        put_styled(w, r, shape->notes);
        return;
    }
    if (shape->lined && random_below(r, 3))
    {
        put_lined(w, r, shape->notes);
        put(w, "\n\n");
        return;
    }
    if (shape->coded && !random_below(r, 3))
    {
        put_coded(w, r, shape->notes);
        put(w, "\n\n");
        return;
    }
    if (shape->marked && !random_below(r, 3))
    {
        put_marked(w, r, shape->notes);
        if (shape->calls && random_below(r, 2))
        {
            put(w, " ");
            put_blocks_call(w, r, shape->noting);
            put(w, random_below(r, 2) ? " and on." : "");
        }
        put(w, "\n\n");
        return;
    }
    if (shape->columns > 1 && !shape->around && !shape->edges && !random_below(r, 8))
    {
        put(w, "\\block(span: all){");
        put_paragraph(w, r, shape->notes);
        put(w, "}\n\n");
        return;
    }
    if (shape->settings && !random_below(r, 8))
    {
        put(w, "\\block(");
        put_option(w, r, options[random_below(r, TEXT_OPTIONS)]);
        put(w, "){");
        put_paragraph(w, r, shape->notes);
        put(w, "}\n\n");
        return;
    }
    if (shape->scoped || (shape->calls && !random_below(r, 6)))
    {
        if (shape->scoped)
        {
            put_scoped(w, r, shape->notes, SCOPED_DEPTH);
        }
        else
        {
            put_blocks_call(w, r, shape->noting);
        }
        put(w, "\n\n");
        return;
    }
    if (shape->tables && !random_below(r, 3))
    {
        put_rich_table(w, r);
        put(w, random_below(r, 6) ? "\n\n" : "\n");
        return;
    }
    const size_t at = shape->structure ? random_below(r, 24) : 24;
    /* At times indented, a construct alone. */
    put_indent(w, at < 3 || (at == 3 && !shape->objects) ? random_below(r, 2) : 0);
    if (at < 2)
    {
        put(w, "\\heading(level: 2){");
        put_body(w, r, 2 + random_below(r, 5));
        put(w, "}");
    }
    else if (at == 2)
    {
        put_list(w, r);
    }
    else if (at == 3 && !shape->objects)
    {
        put_table(w, r);
    }
    else
    {
        if (shape->objects && !random_below(r, 6))
        {
            put_object(w, r, true);
            put(w, random_below(r, 12) ? "" : "\n\\break(page)\n");
        }
        if (shape->edges && !random_below(r, 4))
        {
            put_edge_object(w, r);
        }
        if (shape->pictures && !random_below(r, 3))
        {
            put_picture(w, r);
        }
        if (shape->drawings && !random_below(r, 4))
        {
            put_drawn(w, r);
        }
        put_paragraph(w, r, shape->notes);
        if (shape->pictures && !random_below(r, 4))
        {
            put(w, " ");
            put_picture_call(w, r, 30, "");
            put(w, random_below(r, 2) ? " and on." : "");
        }
        if (shape->problems && !random_below(r, 4))
        {
            put(w, " ");
            put_problem(w, r);
            put(w, random_below(r, 2) ? " and on." : "");
        }
        if (shape->calls && !random_below(r, 3))
        {
            put(w, " ");
            put_call(w, r, shape->noting);
            put(w, random_below(r, 2) ? " and on." : "");
        }
    }
    put(w, "\n\n");
}

/* What ends a document's text: a paragraph, at times with a call as others have one, the endnotes
 * where some are written, and at times blank lines. */
static void put_end(writer *w, random_state *r, const document_shape *shape)
{
    put(w, "The last words.");
    if (shape->problems && random_below(r, 2))
    {
        put(w, " ");
        put_problem(w, r);
    }
    if (shape->calls && random_below(r, 2))
    {
        put(w, " ");
        put_call(w, r, shape->noting);
    }
    put(w, "\n");
    if (shape->notes == NOTES_ENDS)
    {
        put_line(w, r, LINES_APART, random_below(r, 3), true);
        put(w, "\\endnotes\n");
    }
    put_blanks(w, r, random_below(r, 2) ? 1 + random_below(r, 3) : 0);
}

/* The marks between the edited ends and the text between them. */
static const char front_end[] = "\\heading(begins, level: 2){The middle begins}\n\n";
static const char back_start[] = "\\heading(level: 2){The end begins}\n\n";

/* A page written in a text, and the paragraph after it, which says its name (pages_follow). */
static void put_plate(writer *w, random_state *r)
{
    const size_t name = 100 + random_below(r, 9900);
    put_number(w, "\\page(p", name, ", size: a5)\n\nAfter p");
    put_number(w, "", name, " ");
    put_words(w, r, 1 + random_below(r, 40));
    put(w, ".\n\n");
}

/* A document of `front` blocks, `middle` and `back`: the ends are the same whatever `middle` is. */
static text document_make(uint64_t seed, const document_shape *shape, size_t front, size_t middle,
                          size_t back)
{
    static char buffer[TEXT_CAP];
    writer w = {.bytes = buffer,
                .room = sizeof(buffer),
                .calls = shape->calls || shape->problems,
                .paged = shape->paged};
    buffer[0] = '\0';
    put(&w, "\\style(basic, font-family: \"");
    put(&w, shape->ligatures ? "EB Garamond" : "Tinos");
    put(&w, "\", font-size: 12pt, language: \"en-us\", align: justify, hyphenate: true");
    random_state objects = {seed * 3 + 7};
    put_options(&w, &objects, shape->settings ? 2 : 0, TEXT_OPTIONS);
    put(&w, shape->calls && !random_below(&objects, 3)
                ? ")\n\\document(style: basic, "
                  "header: {A \\term{draft}, \\where \\turns(n: 2) \\box(k: 1)}"
                : ")\n\\document(style: basic");
    put_options(&w, &objects, shape->settings ? 5 : 0, OPTIONS);
    put(&w, ")\n");
    put(&w, shape->calls ? calls_declared : "");
    put(&w, shape->styles ? styles_declared : "");
    put(&w, shape->plates ? "\\style(for: \\contents(level: 2), leading: 5in)\n" : "");
    put(&w, shape->pictures ? "\\artwork(tag){\\frame(tag-words, x: 0in, y: 0in, width: 1.2in, "
                              "height: 0.3in){Tag}}\n"
                            : "");
    const bool repeated = shape->objects && !random_below(&objects, 3);
    if (repeated)
    {
        put_inches(&w, "\\artwork(plaque){\\rectangle(x: ", random_below(&objects, 600));
        put_inches(&w, ", y: ", random_below(&objects, 950));
        put(&w, ", width: 0.8in, height: 1.1in, fill: black)}\n");
    }
    put(&w, shape->settings ? "\\paginate(text" : "\\paginate(text, margin: 0.9in");
    if (shape->columns > 1)
    {
        put_number(&w, ", columns: ", shape->columns, "");
        put(&w, !shape->edges && random_below(&objects, 2) ? ", column-balance: true" : "");
    }
    put(&w, shape->styles ? ", header: {\\format(quiet){Draft} \\page-number}, "
                            "decorations: stamp"
                          : "");
    put(&w, repeated ? ", decorations: \\plaque(wrap: bounds)" : "");
    put(&w, "){\n");
    put(&w, arounds[shape->around][0]);
    if (shape->contents)
    {
        put(&w, shape->calls && random_below(&objects, 2) ? "\\listed\n\n"
                                                          : "\\contents(page-numbers: true)\n\n");
    }
    random_state plates = {seed * 3 + 13};
    if (shape->plates && random_below(&plates, 2))
    {
        put_plate(&w, &plates);
    }
    const size_t counts[3] = {front, middle, back};
    for (uint64_t part = 0; part < 3; ++part)
    {
        random_state r = {seed * 3 + part};
        for (size_t i = 0; i < counts[part]; ++i)
        {
            put_block(&w, &r, shape);
            if (shape->plates && !random_below(&plates, 8))
            {
                put_plate(&w, &plates);
            }
        }
        if (part < 2)
        {
            put(&w, part ? back_start : front_end);
        }
        else
        {
            put_end(&w, &r, shape);
        }
    }
    if (shape->objects && !random_below(&objects, 4))
    {
        put(&w, "\n");
        put_object(&w, &objects, true);
    }
    put(&w, arounds[shape->around][1]);
    put(&w, "}\n");
    if (shape->objects)
    {
        put(&w, "\\page(plate){\n\\frame(plate-text, x: 0.8in, y: 0.8in, width: 6.6in, "
                "height: 9.2in, columns: 2){\n");
        for (size_t i = 0; i < 9; ++i)
        {
            put_paragraph(&w, &objects, NOTES_NONE);
            put(&w, "\n\n");
        }
        put(&w, "The plate ends.\n}\n");
        for (size_t i = 0, n = 1 + random_below(&objects, 4); i < n; ++i)
        {
            put_object(&w, &objects, false);
        }
        put(&w, "}\n");
    }
    if (shape->drawings)
    {
        put(&w, "\\page(chart){\n");
        put_drawing(&w, &objects, ", x: 1in, y: 1in");
        put(&w, "}\n");
    }
    text t = {.bytes = malloc(w.length + 1), .length = w.length};
    CHECK(t.bytes);
    memcpy(t.bytes, buffer, w.length + 1);
    return t;
}

/* A frame's place and size on a page of a5, with room for a paragraph or two or for a few lines. */
static void put_frame_box(writer *w, random_state *r, bool roomy)
{
    put_inches(w, ", x: ", 30 + random_below(r, 220));
    put_inches(w, ", y: ", 30 + random_below(r, 420));
    put_inches(w, ", width: ", (roomy ? 200 : 130) + random_below(r, 220));
    put_inches(w, ", height: ",
               roomy ? 200 + random_below(r, 250)
                     : 30 + random_below(r, random_below(r, 3) ? 90 : 320));
}

/* Page `name` on one line, with some frames for the texts, named by their page and their place on
 * it, some of their own words, and shapes. */
static void put_page(writer *w, random_state *r, size_t name, bool roomy)
{
    static const char *const sizes[] = {", size: a5", ", size: a5", ", size: a5",
                                        ", width: 7in, height: 6in"};
    put_number(w, "\\page(p", name, pick(r, sizes, 4));
    put(w, random_below(r, 4) ? "" : ", margin: 0.25in");
    put(w, random_below(r, 8) ? "){" : ", header: {Its own}){");
    for (size_t i = 0, n = random_below(r, 4); i < n; ++i)
    {
        const bool own = !random_below(r, 3);
        put_number(w, own ? "\\frame(g" : "\\frame(f", name * 10 + i, "");
        put_frame_box(w, r, roomy);
        put(w, own ? "){Its own " : ")");
        if (own)
        {
            put_words(w, r, 1 + random_below(r, 12));
            put(w, ".}");
        }
    }
    if (!random_below(r, 4))
    {
        put_inches(w, "\\rectangle(x: ", random_below(r, 400));
        put_inches(w, ", y: ", random_below(r, 800));
        put_inches(w, ", width: ", 30 + random_below(r, 220));
        put_inches(w, ", height: ", 30 + random_below(r, 70));
        put(w, ", fill: black, wrap: bounds)");
    }
    put(w, "}\n");
}

static size_t find_from(const text *t, size_t at, size_t end, const char *needle)
{
    const size_t n = strlen(needle);
    for (; at + n <= end; ++at)
    {
        if (!memcmp(t->bytes + at, needle, n))
        {
            return at;
        }
    }
    return SIZE_MAX;
}

/* A frame of t for a text that no text goes through yet, at or after a random place of it, its name
 * written: false for none. */
static bool put_free_frame(writer *w, random_state *r, const text *t)
{
    static const char opening[] = "\\frame(";
    for (size_t at = random_below(r, t->length); at < t->length; ++at)
    {
        at = find_from(t, at, t->length, "\\frame(f");
        const size_t end = at == SIZE_MAX ? at : find_from(t, at, t->length, ",");
        if (end == SIZE_MAX || end - at > 24)
        {
            return false;
        }
        char name[32];
        char used[2][40];
        snprintf(name, sizeof(name), "%.*s", (int)(end - at - strlen(opening)),
                 t->bytes + at + strlen(opening));
        snprintf(used[0], sizeof(used[0]), "[%s", name);
        snprintf(used[1], sizeof(used[1]), " %s", name);
        if (find_from(t, 0, t->length, used[0]) == SIZE_MAX &&
            find_from(t, 0, t->length, used[1]) == SIZE_MAX)
        {
            put(w, name);
            return true;
        }
    }
    return false;
}

static const char *const headers[] = {"header: {Draft}", "header: {Page \\page-number}",
                                      "header: {\\page-number of \\page-count}",
                                      "header: {\\ref(\\heading(level: 2), show: title)}"};

/* A document of several texts: paginates, and stories through frames of the pages that stand
 * between them in any order; in half of them the frames hold their texts, which a PDF needs. Each
 * page is one line, and each declaration begins one. */
static text document_of_texts(uint64_t seed, const document_shape *shape)
{
    static char buffer[TEXT_CAP];
    writer w = {.bytes = buffer, .room = sizeof(buffer)};
    buffer[0] = '\0';
    random_state r = {seed * 3 + 11};
    put(&w, "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", "
            "align: justify, hyphenate: true)\n\\document(style: basic, binding: ");
    put(&w, random_below(&r, 2) ? "left" : "right");
    if (random_below(&r, 4))
    {
        put(&w, ", ");
        put(&w, pick(&r, headers, sizeof(headers) / sizeof(headers[0])));
    }
    put(&w, ")\n");
    const bool roomy = random_below(&r, 2) != 0;
    for (size_t k = 0, texts = 0, n = 4 + random_below(&r, 6); k < n || !texts; ++k)
    {
        const size_t what = random_below(&r, 5);
        if (what < 2)
        {
            put_page(&w, &r, k, roomy);
            continue;
        }
        if (what == 2)
        {
            put_number(&w, "\\paginate(t", k, ", size: a5, margin: 0.75in");
            put(&w, random_below(&r, 4) ? "" : ", columns: 2");
        }
        else
        {
            /* Its frames are those of the pages before it. */
            const text before = {.bytes = buffer, .length = w.length};
            char through[128];
            writer names = {.bytes = through, .room = sizeof(through)};
            through[0] = '\0';
            if (!put_free_frame(&names, &r, &before))
            {
                continue;
            }
            put_number(&w, "\\story(s", k, ", through: [");
            put(&w, through);
            put(&w, "]");
        }
        put(&w, "){\n");
        put(&w, texts ? "" : front_end); /* What `begins` names. */
        for (size_t i = 0, blocks = 1 + random_below(&r, what == 2 ? 14
                                                         : roomy   ? 1
                                                                   : 4);
             i < blocks; ++i)
        {
            const bool outward = !random_below(&r, 8);
            put(&w, outward ? "\\block(align: outside){" : "");
            if (outward)
            {
                put_paragraph(&w, &r, NOTES_NONE);
                put(&w, "}\n\n");
            }
            else
            {
                put_block(&w, &r, shape);
            }
        }
        put_end(&w, &r, shape);
        put(&w, "}\n");
        ++texts;
    }
    put(&w, "\\let(end: 1)\n"); /* What stands after the last text is no text's. */
    text t = {.bytes = malloc(w.length + 1), .length = w.length};
    CHECK(t.bytes);
    memcpy(t.bytes, buffer, w.length + 1);
    return t;
}

static bool lower(char c)
{
    return c >= 'a' && c <= 'z';
}

/* The first space between two words at or after a random place of [from, to). */
static size_t word_space(const text *t, random_state *r, size_t from, size_t to)
{
    for (size_t at = from + 1 + random_below(r, to - from); at + 1 < to; ++at)
    {
        if (t->bytes[at] == ' ' && lower(t->bytes[at - 1]) && lower(t->bytes[at + 1]))
        {
            return at;
        }
    }
    return SIZE_MAX;
}

/* The first paragraph separator at or after a random place of [from, to). */
static size_t separator(const text *t, random_state *r, size_t from, size_t to)
{
    return find_from(t, from + random_below(r, to - from), to, "\n\n");
}

/* The brace open at byte `at`, SIZE_MAX for none: a text here writes none that is not one. */
static size_t brace_open(const text *t, size_t at)
{
    for (size_t closed = 0; at > 0;)
    {
        const char c = t->bytes[--at];
        if (c == '{' && !closed)
        {
            return at;
        }
        closed += c == '}';
        closed -= c == '{';
    }
    return SIZE_MAX;
}

/* The first brace of [at, end) that closes one opened before `at`, SIZE_MAX for none; *opened how
 * many are left open there without one. */
static size_t brace_closed(const text *t, size_t at, size_t end, size_t *opened)
{
    *opened = 0;
    for (; at < end; ++at)
    {
        if (t->bytes[at] == '}' && !*opened)
        {
            return at;
        }
        *opened += t->bytes[at] == '{';
        *opened -= t->bytes[at] == '}';
    }
    return SIZE_MAX;
}

/* Whether [from, to) opens and closes the same braces. */
static bool balanced(const text *t, size_t from, size_t to)
{
    size_t opened;
    return brace_closed(t, from, to, &opened) == SIZE_MAX && !opened;
}

static void one_change(edit *e, size_t from, size_t to)
{
    e->count = 1;
    e->changes[0] =
        (change){.from = from, .to = to, .insert = e->inserted, .length = strlen(e->inserted)};
}

/* An object's call in [from, to), at or after a random place of it: SIZE_MAX for none. */
static size_t object_at(const text *t, random_state *r, size_t from, size_t to, size_t *end)
{
    const size_t start = from + random_below(r, to - from);
    const size_t ellipse = find_from(t, start, to, "\\ellipse(");
    const size_t rectangle = find_from(t, start, to, "\\rectangle(");
    const size_t at = ellipse < rectangle ? ellipse : rectangle;
    const size_t close = at == SIZE_MAX ? at : find_from(t, at, to, ")");
    *end = close == SIZE_MAX ? close : close + 1;
    return close == SIZE_MAX ? close : at;
}

/* A length a drag changes. */
static const char *dragged(random_state *r)
{
    static const char *const lengths[] = {" y: ", " y: ", " y: ", " x: ", " width: ", " height: "};
    return pick(r, lengths, 6);
}

/* The length `name` of the call at [at, end), mostly by a little, as a drag's steps are. */
static bool length_edit(edit *e, const text *t, random_state *r, const char *name, size_t at,
                        size_t end)
{
    const size_t number = find_from(t, at, end, name);
    const size_t unit = number == SIZE_MAX ? number : find_from(t, number, end, "in");
    if (unit == SIZE_MAX)
    {
        return false;
    }
    const double was = strtod(t->bytes + number + strlen(name), NULL);
    const size_t now = (size_t)(was * 100 + 0.5);
    const bool size = name[1] == 'w' || name[1] == 'h';
    const size_t step = random_below(r, 40);
    size_t next = random_below(r, 4) ? (random_below(r, 2) ? now + step
                                        : now > step       ? now - step
                                                           : 0)
                                     : random_below(r, size ? 260 : 950);
    next = size && next < 5 ? 5 : next;
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    put_inches(&w, name, next);
    one_change(e, number, unit + 2);
    return true;
}

/* Another edge, or none, for an object that stands off its line: false where [from, to) has none.
 */
static bool anchor_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const anchors[] = {"top", "bottom", "above"};
    static const char option[] = "anchor: ";
    const size_t at = find_from(t, from + random_below(r, to - from), to, option);
    const size_t word = at == SIZE_MAX ? at : at + strlen(option);
    if (word == SIZE_MAX)
    {
        return false;
    }
    size_t past = word;
    while (past < to && t->bytes[past] >= 'a' && t->bytes[past] <= 'z')
    {
        ++past;
    }
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    put(&w, pick(r, anchors, 3));
    one_change(e, word, past);
    return true;
}

/* An edit of an object text goes around: one of its lengths; how text goes around it; or its call
 * written at the start of another paragraph. */
static bool object_edit(edit *e, edit_kind kind, const text *t, random_state *r, size_t from,
                        size_t to)
{
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    size_t end;
    const size_t at = object_at(t, r, from, to, &end);
    if (at == SIZE_MAX)
    {
        return false;
    }
    if (kind == EDIT_WRAP)
    {
        static const char *const wraps[] = {"bounds", "jump", "jump-column", "none"};
        const size_t word = find_from(t, at, end, "wrap: ");
        const size_t stop = word == SIZE_MAX ? word : find_from(t, word, end, ", ");
        const size_t side = stop == SIZE_MAX ? stop : find_from(t, stop, end, ")");
        if (side == SIZE_MAX)
        {
            return false;
        }
        const char *now = pick(r, wraps, 4);
        put(&w, "wrap: ");
        put(&w, now);
        /* A side is the wrap's own. */
        put(&w, strcmp(now, "none") ? ", wrap-side: both" : "");
        one_change(e, word, side);
        return true;
    }
    if (kind == EDIT_DROP)
    {
        /* From one paragraph's first line to another's, both of text. */
        const size_t after = separator(t, r, from, to);
        const size_t line = end + 1;
        if (after == SIZE_MAX || after + 3 >= to || t->bytes[after + 2] != 'T' ||
            t->bytes[end] != '\n' || find_from(t, at, end, "(anchor: ") == SIZE_MAX)
        {
            return false;
        }
        CHECK(line - at < sizeof(e->inserted));
        memcpy(e->inserted, t->bytes + at, line - at);
        e->inserted[line - at] = '\0';
        const change gone = {.from = at, .to = line, .insert = "", .length = 0};
        const change there = {
            .from = after + 2, .to = after + 2, .insert = e->inserted, .length = line - at};
        e->count = 2;
        e->changes[at > after] = gone;
        e->changes[at <= after] = there;
        return true;
    }
    return length_edit(e, t, r, dragged(r), at, end);
}

/* An edit of the pictures and of the artwork that holds text: one put in a line or between two
 * paragraphs, one taken away, another height, or other words in the artwork. */
static bool picture_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const calls[] = {"\\image(", "\\tag(", "\\figure"};
    static const char *const tags[] = {"{Tag}", "{Two words}", "{Page \\page-number}"};
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 12);
    if (what < 3)
    {
        const size_t at = word_space(t, r, from, to);
        put(&w, " ");
        put_picture_call(&w, r, 30, "");
        one_change(e, at, at);
        return at != SIZE_MAX;
    }
    if (what < 6)
    {
        const size_t at = separator(t, r, from, to);
        put(&w, "\n\n");
        put_picture(&w, r);
        while (w.bytes[w.length - 1] == '\n')
        {
            w.bytes[--w.length] = '\0';
        }
        one_change(e, at, at);
        return at != SIZE_MAX;
    }
    if (what == 11)
    {
        size_t k = 0;
        size_t at = find_from(t, 0, t->length, tags[0]);
        while (at == SIZE_MAX && ++k < 3)
        {
            at = find_from(t, 0, t->length, tags[k]);
        }
        put(&w, tags[(k + 1 + random_below(r, 2)) % 3]);
        one_change(e, at, at == SIZE_MAX ? at : at + strlen(tags[k]));
        return at != SIZE_MAX;
    }
    const bool gone = what < 9;
    const char *call = pick(r, calls, gone ? 3 : 2);
    const bool figure = call == calls[2];
    const size_t at = find_from(t, from + random_below(r, to - from), to, call);
    if (at == SIZE_MAX)
    {
        return false;
    }
    size_t opened;
    const size_t open = figure ? find_from(t, at, to, "{") : at;
    const size_t close = open == SIZE_MAX ? open
                         : figure         ? brace_closed(t, open + 1, to, &opened)
                                          : find_from(t, open, to, ")");
    if (close == SIZE_MAX)
    {
        return false;
    }
    one_change(e, at, close + 1);
    return gone || length_edit(e, t, r, " height: ", at, close + 1);
}

/* An edit of a drawing: one put between two paragraphs or taken away; a box or a line put in, a
 * line taken out; or a length, a word of its options or a word in it changed. */
static bool drawing_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const lengths[] = {
        " gap: ", " inset: ", " width: ", " height: ", " turn-at: "};
    static const char *const swaps[][2] = {{"route: elbow", "route: straight"},
                                           {"route: straight", "route: elbow"},
                                           {"arrange: column", "arrange: row"},
                                           {"arrange: row", "arrange: column"},
                                           {"label-side: center", "label-side: left"},
                                           {"from: one", "from: two"},
                                           {"to: two", "to: three.left"},
                                           {"to: three", "to: four"},
                                           {"(one,", "(other,"},
                                           {"(other,", "(one,"}};
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 20);
    if (!what)
    {
        const size_t at = separator(t, r, from, to);
        put(&w, "\n\n");
        put_drawn(&w, r);
        while (w.bytes[w.length - 1] == '\n')
        {
            w.bytes[--w.length] = '\0';
        }
        one_change(e, at, at);
        return at != SIZE_MAX;
    }
    const size_t at = find_from(t, from + random_below(r, to - from), to, "\n\\group(");
    const size_t open = at == SIZE_MAX ? at : find_from(t, at, to, "){\n");
    size_t opened;
    const size_t close = open == SIZE_MAX ? open : brace_closed(t, open + 2, to, &opened);
    if (close == SIZE_MAX)
    {
        return false;
    }
    if (what == 1)
    {
        one_change(e, at + 1, close + 1);
        return true;
    }
    if (what < 5)
    {
        put_box(&w, r, pick(r, boxes, 4));
        one_change(e, open + 3, open + 3);
        return true;
    }
    if (what < 8)
    {
        put_tied_line(&w, r);
        one_change(e, close, close);
        return true;
    }
    const size_t within = at + random_below(r, close - at);
    if (what < 10)
    {
        const size_t line = find_from(t, within, close, "\n\\line(");
        const size_t end = line == SIZE_MAX ? line : find_from(t, line + 1, close, "\n");
        one_change(e, line, end);
        return end != SIZE_MAX;
    }
    if (what < 13)
    {
        return length_edit(e, t, r, pick(r, lengths, 5), within, close);
    }
    if (what < 17)
    {
        const size_t k = random_below(r, sizeof(swaps) / sizeof(swaps[0]));
        const size_t word = find_from(t, within, close, swaps[k][0]);
        put(&w, swaps[k][1]);
        one_change(e, word, word == SIZE_MAX ? word : word + strlen(swaps[k][0]));
        return word != SIZE_MAX;
    }
    const size_t body = find_from(t, within, close, "){");
    put_words(&w, r, 1 + random_below(r, 3));
    put(&w, " ");
    one_change(e, body == SIZE_MAX ? body : body + 2, body == SIZE_MAX ? body : body + 2);
    return body != SIZE_MAX && t->bytes[body + 2] != '\n';
}

/* The line of t that begins with `with`, at or after a random place of it, SIZE_MAX for none; *end
 * past its line end. */
static size_t line_at(const text *t, random_state *r, const char *with, size_t *end)
{
    char needle[32];
    snprintf(needle, sizeof(needle), "\n%s", with);
    const size_t at = find_from(t, random_below(r, t->length), t->length, needle);
    const size_t close = at == SIZE_MAX ? at : find_from(t, at + 1, t->length, "\n");
    *end = close == SIZE_MAX ? close : close + 1;
    return close == SIZE_MAX ? close : at + 1;
}

/* Where a declaration of t may stand: before a random one of them. */
static size_t root_place(const text *t, random_state *r)
{
    static const char *const before[] = {"\\paginate(", "\\story(", "\\page(p", "\\let(end"};
    size_t end;
    return line_at(t, r, pick(r, before, 4), &end);
}

/* A thread's frames in another order, one fewer, or one more. */
static bool thread_edit(edit *e, const text *t, random_state *r)
{
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    size_t line_end;
    const size_t at = line_at(t, r, "\\story(", &line_end);
    const size_t from = at == SIZE_MAX ? at : find_from(t, at, line_end, "[");
    const size_t to = from == SIZE_MAX ? from : find_from(t, from, line_end, "]");
    if (to == SIZE_MAX)
    {
        return false;
    }
    const size_t comma = find_from(t, from, to, ", ");
    if (comma == SIZE_MAX || random_below(r, 2))
    {
        const bool first = random_below(r, 2) != 0;
        put(&w, first ? "" : ", ");
        if (!put_free_frame(&w, r, t))
        {
            return false;
        }
        put(&w, first ? ", " : "");
        one_change(e, first ? from + 1 : to, first ? from + 1 : to);
        return true;
    }
    if (random_below(r, 2))
    {
        one_change(e, from + 1, comma + 2);
        return true;
    }
    /* Its first frame behind the others. */
    e->count = 2;
    const size_t name = comma - from - 1;
    CHECK(name + 3 < sizeof(e->inserted));
    memcpy(e->inserted, ", ", 2);
    memcpy(e->inserted + 2, t->bytes + from + 1, name);
    e->inserted[name + 2] = '\0';
    e->changes[0] = (change){.from = from + 1, .to = comma + 2, .insert = e->inserted};
    e->changes[1] =
        (change){.from = to, .to = to, .insert = e->inserted, .length = strlen(e->inserted)};
    return true;
}

/* An edit of what several texts stand on: a page more, one fewer or one in another place, a frame
 * drawn elsewhere, a thread's frames, a page written in a text, a break to the next page, or what
 * all pages take from the document. */
static bool page_edit(edit *e, const text *t, random_state *r)
{
    static const char *const settings[][2] = {{"binding: left", "binding: right"},
                                              {"size: a5, margin: 0.75in", "size: a5, margin: 1in"},
                                              {"margin: 0.25in", "margin: 0.5in"},
                                              {"{Its own}", "{\\page-number}"}};
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 12);
    size_t end;
    if (what < 2)
    {
        const size_t at = root_place(t, r);
        const size_t name = 100 + random_below(r, 9900);
        put_page(&w, r, name, random_below(r, 2) != 0);
        one_change(e, at, at);
        return at != SIZE_MAX;
    }
    if (what < 5)
    {
        const size_t at = line_at(t, r, "\\page(", &end);
        const size_t to = root_place(t, r);
        if (at == SIZE_MAX)
        {
            return false;
        }
        if (what == 2 || to == SIZE_MAX || (to >= at && to <= end))
        {
            one_change(e, at, end);
            return true;
        }
        CHECK(end - at < sizeof(e->inserted));
        memcpy(e->inserted, t->bytes + at, end - at);
        e->inserted[end - at] = '\0';
        e->count = 2;
        e->changes[at > to] = (change){.from = at, .to = end, .insert = ""};
        e->changes[at <= to] =
            (change){.from = to, .to = to, .insert = e->inserted, .length = end - at};
        return true;
    }
    if (what < 7)
    {
        const size_t at = find_from(t, random_below(r, t->length), t->length, "\\frame(");
        const size_t close = at == SIZE_MAX ? at : find_from(t, at, t->length, ")");
        return close != SIZE_MAX && length_edit(e, t, r, dragged(r), at, close + 1);
    }
    if (what < 9)
    {
        return thread_edit(e, t, r);
    }
    if (what == 9)
    {
        const size_t at = separator(t, r, 0, t->length);
        put(&w, "\n\n");
        if (random_below(r, 2))
        {
            put(&w, "\\break(page)");
        }
        else
        {
            const size_t name = 100 + random_below(r, 9900);
            put_page(&w, r, name, random_below(r, 2) != 0);
            put_number(&w, "\nAfter p", name, " it goes on.");
        }
        one_change(e, at, at);
        return at != SIZE_MAX;
    }
    const size_t now = random_below(r, 2);
    const char *of[2] = {pick(r, headers, 4)};
    of[1] = pick(r, headers, 4);
    if (what == 11)
    {
        const char *const *setting = settings[random_below(r, 4)];
        of[0] = setting[0];
        of[1] = setting[1];
    }
    const size_t at = find_from(t, 0, t->length, of[now]);
    put(&w, of[!now]);
    one_change(e, at, at == SIZE_MAX ? at : at + strlen(of[now]));
    return at != SIZE_MAX;
}

/* The option of this name in the call of t at [at, end), from its name to its value's end: false
 * for none. */
static bool option_at(const text *t, size_t at, size_t end, const char *name, size_t *from,
                      size_t *to)
{
    char needle[40];
    snprintf(needle, sizeof(needle), ", %s: ", name);
    const size_t found = find_from(t, at, end, needle);
    if (found == SIZE_MAX)
    {
        return false;
    }
    size_t inside = 0;
    size_t k = found + strlen(needle);
    for (; k < end && (inside || !strchr(",)", t->bytes[k])); ++k)
    {
        inside += strchr("([{", t->bytes[k]) != NULL;
        inside -= strchr(")]}", t->bytes[k]) != NULL;
    }
    *from = found;
    *to = k;
    return k < end;
}

/* An option of the call of t at [at, end) put in, written otherwise or taken out, or with `what` 11
 * one that is there written again, or a value without its name. At times a word is typed in the
 * text with it. */
static void option_put(edit *e, const text *t, random_state *r, size_t at, size_t end,
                       const char *const *option, size_t what)
{
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    size_t from = end;
    size_t to = end;
    const bool written = option_at(t, at, end + 1, option[0], &from, &to);
    if (!written || what > 4)
    {
        put(&w, ", ");
        put_option(&w, r, option);
    }
    if (what == 11)
    {
        /* Again, or without its name. */
        from = to = end;
        memmove(w.bytes + 2, w.bytes + (written ? 2 : strlen(option[0]) + 4),
                w.length - (written ? 2 : strlen(option[0]) + 4) + 1);
    }
    one_change(e, from, to);
    const size_t word = random_below(r, 3) ? SIZE_MAX : find_from(t, end, t->length, " tide");
    if (word != SIZE_MAX)
    {
        e->changes[e->count++] =
            (change){.from = word, .to = word, .insert = " word", .length = strlen(" word")};
    }
}

/* An edit of one of the styles a styled document declares: of an option of it, mostly; of a value
 * they name; of which of them a \\block takes; or one of them taken away whole. */
static bool style_edit(edit *e, const text *t, random_state *r)
{
    static const char *const of[] = {
        "\\style(plain",          "\\style(quiet",          "\\style(loud",
        "\\style(boxed",          "\\style(marked",         "\\style(framed",
        "\\style(for: \\heading", "\\style(for: \\quote",   "\\style(for: \\list",
        "\\style(for: \\strong",  "\\style(for: \\footnote"};
    static const char *const own[][4] = {
        {"fill", "(gray: 90%)", "rust", "none"},   {"inset", "4pt", "wide", "0pt"},
        {"base", "plain", "marked", "loud"},       {"font-size", "0.9em", "1.2em", "13pt"},
        {"color", "rust", "black", "(gray: 40%)"}, {"start-indent", "wide", "0.4in", "0pt"},
        {"font-weight", "700", "400", "700"},      {"numbering", "\"{n}.\"", "none", "\"{n:I}. \""},
        {"box-width", "text", "column", "2in"}};
    static const char *const values[][4] = {
        {"\\let(wide: ", "0.25in", "0.4in", "12pt"},
        {"\\let(rust: ", "(r: 180, g: 80, b: 40)", "black", "#1e5a8c"}};
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 12);
    const char *const *value = values[random_below(r, 2)];
    const char *call = what ? pick(r, of, sizeof(of) / sizeof(of[0])) : value[0];
    if (what == 1)
    {
        call = "\\block(";
    }
    const size_t start = what == 1 ? random_below(r, t->length) : 0;
    const size_t at = find_from(t, start, t->length, call);
    const size_t end = at == SIZE_MAX ? at : find_from(t, at, t->length, what == 1 ? ")" : ")\n");
    if (end == SIZE_MAX)
    {
        return false;
    }
    if (what > 2)
    {
        const bool any = random_below(r, 2) != 0;
        option_put(e, t, r, at, end,
                   any ? options[random_below(r, TEXT_OPTIONS)]
                       : own[random_below(r, sizeof(own) / sizeof(own[0]))],
                   what);
        return true;
    }
    if (what == 2)
    {
        one_change(e, at, end + 2);
        return !random_below(r, 3);
    }
    put(&w, what ? pick(r, style_names, STYLE_NAMES) : value[1 + random_below(r, 3)]);
    one_change(e, at + strlen(call), end);
    return true;
}

/* An edit of what the document is set by, in one of its \\documents or in the \\style they name: an
 * option put in, written otherwise or taken out, one that is there written again, or a value
 * without its name; another \\document, at the root or where none may stand; or one taken away. At
 * times a word is typed in the text with it. */
static bool option_edit(edit *e, const text *t, random_state *r)
{
    static const char *const others[] = {"\\document(title: \"Another\")\n", "\\document\n",
                                         "\\document(style: basic, size: a5, columns: 2)\n"};
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 12);
    const bool style = what > 1 && !random_below(r, 4);
    const char *const call = style ? "\\style(basic" : "\\document(";
    const size_t start = random_below(r, 3) ? 0 : random_below(r, t->length);
    size_t at = find_from(t, start, t->length, call);
    at = at == SIZE_MAX ? find_from(t, 0, t->length, call) : at;
    const size_t end = at == SIZE_MAX ? at : find_from(t, at, t->length, ")\n");
    if (!what || end == SIZE_MAX)
    {
        const size_t between = separator(t, r, 0, t->length);
        const size_t places[] = {0, t->length, between == SIZE_MAX ? 0 : between + 2};
        const size_t place = places[random_below(r, 3)];
        put(&w, pick(r, others, 3));
        one_change(e, place, place);
        return true;
    }
    if (what == 1)
    {
        one_change(e, at, end + 2);
        return true;
    }
    option_put(e, t, r, at, end, options[random_below(r, style ? TEXT_OPTIONS : OPTIONS)], what);
    return true;
}

/* Paragraphs put into a \\block or a list of one item, or the braces of what holds some taken away:
 * one edit of two places, or of one where nothing stands between them. */
static bool scope_edit(edit *e, edit_kind kind, const text *t, random_state *r, size_t from,
                       size_t to)
{
    if (kind == EDIT_PUT_INSIDE)
    {
        const size_t at = separator(t, r, from, to);
        size_t end = at == SIZE_MAX ? at : find_from(t, at + 2, to, "\n\n");
        for (size_t n = random_below(r, 4); n && end != SIZE_MAX; --n)
        {
            const size_t next = find_from(t, end + 2, to, "\n\n");
            end = next == SIZE_MAX ? end : next;
        }
        if (end == SIZE_MAX || !balanced(t, at, end))
        {
            return false;
        }
        const char *const *around = arounds[1 + random_below(r, 2)];
        const size_t opener = strlen(around[0]);
        const size_t closer = strlen(around[1]) - 1;
        if (end == at + 2)
        {
            writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
            put(&w, around[0]);
            put(&w, around[1]);
            e->inserted[opener + closer] = 0;
            one_change(e, end, end);
            return true;
        }
        e->count = 2;
        e->changes[0] =
            (change){.from = at + 2, .to = at + 2, .insert = around[0], .length = opener};
        e->changes[1] = (change){.from = end, .to = end, .insert = around[1], .length = closer};
        return true;
    }
    const size_t start = from + random_below(r, to - from);
    const size_t at = find_from(t, start, to, random_below(r, 3) ? "\\block(" : "\\quote{");
    const size_t open = at == SIZE_MAX ? at : find_from(t, at, to, "{");
    size_t opened;
    const size_t close = open == SIZE_MAX ? open : brace_closed(t, open + 1, to, &opened);
    if (close == SIZE_MAX)
    {
        return false;
    }
    e->count = 2;
    e->changes[0] = (change){.from = at, .to = open + 1, .insert = e->inserted};
    e->changes[1] = (change){.from = close, .to = close + 1, .insert = e->inserted};
    return true;
}

/* A \\block or an \\align given another alignment, which what stands on its own lines in it
 * follows: one that says a place, or one that says none. */
static bool align_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const openings[] = {"\\align(", "\\block(align: "};
    static const char *const values[] = {"start", "center", "end", "justify"};
    const char *opening = pick(r, openings, 2);
    const size_t at = find_from(t, from + random_below(r, to - from), to, opening);
    const size_t end = at == SIZE_MAX ? at : find_from(t, at, to, ")");
    if (end == SIZE_MAX)
    {
        return false;
    }
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    put(&w, pick(r, values, 4));
    one_change(e, at + strlen(opening), end);
    return true;
}

/* A call or a value in error made one its command takes, or one it takes put in error. */
static bool problem_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const turned[][2] = {{"nocolour", "black"},
                                            {"3zz", "13pt"},
                                            {"\\nosuch{", "\\emph{"},
                                            {"\\strong(weight: heavy){", "\\strong{"}};
    const char *const *of = turned[random_below(r, 4)];
    const size_t now = random_below(r, 2);
    const size_t at = find_from(t, from + random_below(r, to - from), to, of[now]);
    if (at == SIZE_MAX)
    {
        return false;
    }
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    put(&w, of[!now]);
    one_change(e, at, at + strlen(of[now]));
    return true;
}

/* Whether calls make or show notes in the text, as few do: such a text is made whole at every
 * edit. */
static bool notes_by_calls(const text *t)
{
    return find_from(t, 0, t->length, "\\noted{") != SIZE_MAX;
}

/* A call written as a format of its body or a format as a call, or another value, style or Lua for
 * all that name it. */
static bool call_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const turned[][2] = {{"\\term{", "\\strong{"},
                                            {"\\aside{", "\\quote{"},
                                            {"(w: wide)", "(w: 2mm)"},
                                            {"(count: 2)", "(count: 4)"},
                                            {"\\turns(n: 1)", "\\turns(n: 2)"},
                                            {"\\box(k: 1)", "\\box(k: 2)"},
                                            {"\\breadth(w: 2)", "\\breadth(w: 3)"},
                                            {"\\noted{", "\\emph{"}};
    static const char *const declared[][2] = {{"r: 180", "r: 90"},
                                              {"wide: 3mm", "wide: 7mm"},
                                              {"quiet, font-size: 9pt", "quiet, font-size: 13pt"},
                                              {"'!'", "' once'"},
                                              {"while n > 1", "while n > 2"},
                                              {"while k > 1", "while k > 2"},
                                              {"while w > 2", "while w > 3"},
                                              {"'On '", "'About '"}};
    const bool all = !random_below(r, 3);
    const char *const *of =
        all ? declared[random_below(r, 8)] : turned[random_below(r, notes_by_calls(t) ? 8 : 7)];
    const size_t now = random_below(r, 2);
    const size_t at = all ? find_from(t, 0, t->length, of[now])
                          : find_from(t, from + random_below(r, to - from), to, of[now]);
    if (at == SIZE_MAX)
    {
        return false;
    }
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    put(&w, of[!now]);
    one_change(e, at, at + strlen(of[now]));
    return true;
}

/* An edit of marked words: their mark or all of it taken away, words marked, or a letter, a space,
 * a mark or a paragraph's end put on one of the four sides of its braces, or the space there taken
 * away. */
static bool mark_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 8);
    if (!what)
    {
        const size_t at = word_space(t, r, from, to);
        const size_t end = at == SIZE_MAX ? at : find_from(t, at + 1, to, " ");
        const char *const mark = pick(r, mark_openings, MARK_OPENINGS);
        if (end == SIZE_MAX || !balanced(t, at, end))
        {
            return false;
        }
        put(&w, mark);
        put(&w, "}");
        e->count = 2;
        e->changes[0] =
            (change){.from = at + 1, .to = at + 1, .insert = e->inserted, .length = strlen(mark)};
        e->changes[1] =
            (change){.from = end, .to = end, .insert = e->inserted + strlen(mark), .length = 1};
        return true;
    }
    const char *const mark = pick(r, mark_openings, MARK_OPENINGS);
    const size_t at = find_from(t, from + random_below(r, to - from), to, mark);
    size_t opened;
    const size_t inner = at == SIZE_MAX ? at : at + strlen(mark);
    const size_t end = at == SIZE_MAX ? at : brace_closed(t, inner, to, &opened);
    if (end == SIZE_MAX)
    {
        return false;
    }
    if (what == 1)
    {
        e->count = 2;
        e->changes[0] = (change){.from = at, .to = inner, .insert = e->inserted};
        e->changes[1] = (change){.from = end, .to = end + 1, .insert = e->inserted};
        return true;
    }
    if (what == 2)
    {
        one_change(e, at, end + 1);
        return true;
    }
    const size_t sides[4] = {at, inner, end, end + 1};
    const size_t side = random_below(r, 4);
    const size_t space = sides[side] - (t->bytes[sides[side]] != ' ');
    if (what == 3)
    {
        one_change(e, space, space + 1);
        return t->bytes[space] == ' ';
    }
    static const char *const put_there[] = {"x", " ", ", ", "\\emph{so}", "\n\nThe"};
    put(&w, pick(r, put_there, side == 1 || side == 2 ? 4 : 5));
    one_change(e, sides[side], sides[side]);
    return true;
}

/* An edit of code: a letter, a line's end, a pair of braces or one alone put at a place in it, more
 * or less indentation at a line's start, a line joined to the one before it or some taken out, the
 * closer taken away, or its text turned to prose or prose to code. */
static bool code_edit(edit *e, const text *t, random_state *r, size_t from)
{
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 14);
    if (what == 13)
    {
        const size_t at = find_from(t, from, t->length, "\\quote{");
        put(&w, "\\verbatim{");
        one_change(e, at, at + strlen("\\quote{"));
        return at != SIZE_MAX;
    }
    const char *const *const opening = code_openings[random_below(r, CODE_OPENINGS)];
    const size_t at = find_from(t, from, t->length, opening[0]);
    const size_t start = at == SIZE_MAX ? at : at + strlen(opening[0]);
    size_t opened;
    const size_t end = at == SIZE_MAX         ? at
                       : opening[1][0] == '}' ? brace_closed(t, start, t->length, &opened)
                                              : find_from(t, start, t->length, opening[1]);
    if (end == SIZE_MAX)
    {
        return false;
    }
    if (what == 12)
    {
        put(&w, "\\quote{");
        one_change(e, at, start);
        return opening[1][0] == '}';
    }
    if (what == 11)
    {
        one_change(e, end, end + 1);
        return true;
    }
    size_t place = start + random_below(r, end - start + 1);
    while (place > start && ((unsigned char)t->bytes[place] & 0xc0u) == 0x80u)
    {
        --place;
    }
    if (what < 6)
    {
        static const char *const put_there[] = {"x", "\n", "\n  ", "{}", "{", "}"};
        put(&w, put_there[what]);
        one_change(e, place, place);
        return true;
    }
    const size_t line = find_from(t, place, end, "\n");
    const size_t after = line == SIZE_MAX ? line : find_from(t, line + 1, end, "\n");
    if (line == SIZE_MAX || (what == 10 && after == SIZE_MAX))
    {
        return false;
    }
    const size_t first = line + 1;
    if (what < 8)
    {
        put(&w, what == 6 ? "  " : "\t");
        one_change(e, first, first);
        return true;
    }
    if (what == 8)
    {
        one_change(e, first, first + 1);
        return t->bytes[first] == ' ' || t->bytes[first] == '\t';
    }
    one_change(e, line, what == 9 ? first : after);
    return true;
}

/* Where from `from` on, and before `to`, an item ends and the next begins on a line after it: *end
 * past the second's opening, both SIZE_MAX for nowhere. */
static size_t between_items(const text *t, size_t from, size_t to, size_t *end)
{
    static const char item[] = "\\item{";
    size_t at = find_from(t, from, to, "}\n");
    *end = SIZE_MAX;
    while (at != SIZE_MAX && *end == SIZE_MAX)
    {
        size_t opening = at + 2;
        while (opening < to && (t->bytes[opening] == ' ' || t->bytes[opening] == '\n'))
        {
            ++opening;
        }
        if (opening + strlen(item) <= to && !memcmp(t->bytes + opening, item, strlen(item)))
        {
            *end = opening + strlen(item);
        }
        else
        {
            at = find_from(t, opening, to, "}\n");
        }
    }
    return at;
}

/* A random edit of `kind` within [from, to) of t; false where the text there offers none. */
/* A table's `column-align` changed, or written where its options open. */
static bool columns_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char opened[] = "\\table(", option[] = ", column-align: ";
    const size_t table = find_from(t, from + random_below(r, to - from), to, opened);
    const size_t body = table == SIZE_MAX ? table : find_from(t, table, to, "){");
    if (body == SIZE_MAX)
    {
        return false;
    }
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t written = find_from(t, table, body, option);
    put(&w, aligned_columns(r));
    one_change(e, written == SIZE_MAX ? body : written, body);
    return written != SIZE_MAX || e->inserted[0];
}

/* A table's row put in, taken out, split in two, joined with the next or put after it, or the
 * number of its header or footer rows or of the rows or columns a cell spans changed. */
static bool row_edit(edit *e, const text *t, random_state *r, size_t from, size_t to)
{
    static const char *const counts[] = {"header-rows: ", "footer-rows: ", "row-span: ", "span: "};
    static const char row[] = "\\row";
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    const size_t what = random_below(r, 13);
    size_t at = from + random_below(r, to - from);
    if (what == 12)
    {
        return columns_edit(e, t, r, from, to);
    }
    if (what < 4)
    {
        at = find_from(t, at, to, counts[what]);
        if (at == SIZE_MAX)
        {
            return false;
        }
        at += strlen(counts[what]);
        put_number(&w, "", random_below(r, 4), "");
        one_change(e, at, at + 1);
        return true;
    }
    at = find_from(t, at, to, row);
    size_t opened;
    const size_t open = at == SIZE_MAX ? at : find_from(t, at, to, "{");
    const size_t close = open == SIZE_MAX ? open : brace_closed(t, open + 1, to, &opened);
    if (close == SIZE_MAX)
    {
        return false;
    }
    const size_t next = find_from(t, close, to, row);
    const size_t next_open = next == SIZE_MAX ? next : find_from(t, next, to, "{");
    const bool follows = next_open != SIZE_MAX && next < close + 8;
    if (what < 6)
    {
        size_t down[TABLE_COLUMNS] = {0};
        put_row(&w, r, down, 1);
        put(&w, random_below(r, 4) ? "\n" : "");
        one_change(e, at, at);
        return true;
    }
    if (what < 8)
    {
        one_change(e, at, follows ? next : close + 1);
        return true;
    }
    if (what < 10)
    {
        const size_t bar = find_from(t, open, close, " | ");
        put(&w, random_below(r, 4) ? "}\n\\row{" : "}\\row{");
        one_change(e, bar, bar + strlen(" | "));
        return bar != SIZE_MAX;
    }
    if (what == 10)
    {
        put(&w, random_below(r, 2) ? " | " : " ");
        one_change(e, close, next_open + 1);
        return follows;
    }
    if (!follows || close + 1 - at >= sizeof(e->inserted))
    {
        return false;
    }
    /* The row goes after the next one: gone here and written there, one edit of two places. */
    const size_t end = brace_closed(t, next_open + 1, to, &opened);
    memcpy(e->inserted, t->bytes + at, close + 1 - at);
    e->inserted[close + 1 - at] = 0;
    e->count = 2;
    e->changes[0] = (change){.from = at, .to = next, .insert = e->inserted};
    e->changes[1] =
        (change){.from = end + 1, .to = end + 1, .insert = e->inserted, .length = close + 1 - at};
    return end != SIZE_MAX;
}

static bool edit_make(edit *e, edit_kind kind, const text *t, random_state *r, size_t from,
                      size_t to)
{
    e->kind = kind;
    e->count = 0;
    e->inserted[0] = '\0';
    writer w = {
        .bytes = e->inserted, .room = sizeof(e->inserted), .calls = e->calls, .paged = e->paged};
    if (kind == EDIT_UNDO || kind == EDIT_REDO)
    {
        return true;
    }
    if (kind == EDIT_END)
    {
        /* From a place near its end on the document is taken away and typed again, as one that is
         * written from its beginning, whose bodies have no closer yet; two characters or more, as
         * one typed over itself is no edit. */
        size_t at = t->length;
        for (size_t k = 2 + random_below(r, 299); k && at; --k)
        {
            do
            {
                --at;
            } while (at && ((unsigned char)t->bytes[at] & 0xc0u) == 0x80u);
        }
        put(&w, t->bytes + at);
        one_change(e, at, t->length);
        return at != 0;
    }
    if (to < from + 8)
    {
        return false;
    }
    if (kind == EDIT_DRAG || kind == EDIT_WRAP || kind == EDIT_DROP)
    {
        return object_edit(e, kind, t, r, from, to);
    }
    if (kind == EDIT_ANCHOR)
    {
        return anchor_edit(e, t, r, from, to);
    }
    if (kind == EDIT_PICTURE)
    {
        return picture_edit(e, t, r, from, to);
    }
    if (kind == EDIT_DRAWING)
    {
        return drawing_edit(e, t, r, from, to);
    }
    if (kind == EDIT_TAKE_OUT && !random_below(r, 3))
    {
        return align_edit(e, t, r, from, to);
    }
    if (kind == EDIT_PUT_INSIDE || kind == EDIT_TAKE_OUT)
    {
        return scope_edit(e, kind, t, r, from, to);
    }
    if (kind == EDIT_PAGE)
    {
        return page_edit(e, t, r);
    }
    if (kind == EDIT_OPTION)
    {
        return option_edit(e, t, r);
    }
    if (kind == EDIT_STYLE)
    {
        return style_edit(e, t, r);
    }
    if (kind == EDIT_ROW)
    {
        return row_edit(e, t, r, from, to);
    }
    if (kind == EDIT_MARK)
    {
        return mark_edit(e, t, r, from, to);
    }
    if (kind == EDIT_CODE)
    {
        return code_edit(e, t, r, from + random_below(r, to - from));
    }
    if (kind == EDIT_PROBLEM && random_below(r, 3))
    {
        return problem_edit(e, t, r, from, to);
    }
    const size_t calling = kind == EDIT_CALL ? random_below(r, 6) : 0;
    if (calling > 2)
    {
        return call_edit(e, t, r, from, to);
    }
    if (kind == EDIT_ITEM_JOIN)
    {
        size_t end = SIZE_MAX;
        const size_t at = between_items(t, from + random_below(r, to - from), to, &end);
        put(&w, random_below(r, 2) ? " " : "\n\n");
        one_change(e, at, end);
        return at != SIZE_MAX;
    }
    if (kind == EDIT_CUT || kind == EDIT_PASTE || kind == EDIT_HEADING || kind == EDIT_LIST ||
        kind == EDIT_TABLE || kind == EDIT_JOIN || calling == 2)
    {
        /* What is put in stands behind the last paragraph of a body at times, where its closer
         * alone follows. */
        const bool last = kind != EDIT_CUT && kind != EDIT_JOIN && !random_below(r, 4);
        const size_t at = last ? find_from(t, from + random_below(r, to - from), to, "\n}\n")
                               : separator(t, r, from, to);
        if (at == SIZE_MAX)
        {
            return false;
        }
        if (kind == EDIT_JOIN)
        {
            /* Two paragraphs, not a paragraph and a command. */
            if (t->bytes[at - 1] != '.' || at + 2 >= to || t->bytes[at + 2] != 'T')
            {
                return false;
            }
            put(&w, " ");
            one_change(e, at, at + 2);
            return true;
        }
        if (kind == EDIT_CUT)
        {
            size_t end = at;
            for (size_t i = 0, n = 1 + random_below(r, 5); i < n; ++i)
            {
                const size_t next = find_from(t, end + 2, to, "\n\n");
                end = next == SIZE_MAX ? end : next;
            }
            one_change(e, at, end);
            return end > at && balanced(t, at, end);
        }
        put(&w, "\n\n");
        if (kind == EDIT_PASTE)
        {
            for (size_t i = 0, n = 1 + random_below(r, 12); i < n; ++i)
            {
                put(&w, i ? "\n\n" : "");
                put_paragraph(&w, r, false);
            }
        }
        else if (kind == EDIT_HEADING)
        {
            put(&w, "\\heading(level: 2){");
            put_body(&w, r, 1 + random_below(r, 5));
            put(&w, "}");
        }
        else if (kind == EDIT_LIST)
        {
            put_list(&w, r);
        }
        else if (kind == EDIT_CALL)
        {
            put_blocks_call(&w, r, notes_by_calls(t));
        }
        else
        {
            put_table(&w, r);
        }
        if (last && random_below(r, 2))
        {
            put(&w, "\n");
            put_blanks(&w, r, 1 + random_below(r, 3)); /* They end the body. */
        }
        one_change(e, at, at);
        return true;
    }
    if (kind == EDIT_NOTE_DELETE)
    {
        static const char *const marks[] = {"\\footnote{", "\\endnote{"};
        const char *mark = pick(r, marks, sizeof(marks) / sizeof(marks[0]));
        const size_t at = find_from(t, from + random_below(r, to - from), to, mark);
        size_t opened = 0;
        const size_t end = at == SIZE_MAX ? at : brace_closed(t, at + strlen(mark), to, &opened);
        if (end == SIZE_MAX)
        {
            return false;
        }
        one_change(e, at, end + 1);
        return true;
    }
    if (kind == EDIT_SETTING)
    {
        const size_t at = find_from(t, 0, t->length, "font-size: 1");
        if (at == SIZE_MAX)
        {
            return false;
        }
        put(&w, (const char *[]){"0", "1", "2", "3"}[random_below(r, 4)]);
        one_change(e, at + strlen("font-size: 1"), at + strlen("font-size: 1") + 1);
        return true;
    }
    if (kind == EDIT_BROKEN)
    {
        static const char *const pieces[] = {"{",
                                             "}",
                                             "\\",
                                             "|",
                                             "[[",
                                             "]]",
                                             "\\unknown{x}",
                                             "\\(",
                                             ")",
                                             "\n",
                                             "\\footnote{",
                                             "\\strong",
                                             "\xf0\x9f\x9b\xb6" /* No face here has it. */};
        size_t at = from + random_below(r, to - from);
        while (at > from && ((unsigned char)t->bytes[at] & 0xc0u) == 0x80u)
        {
            --at;
        }
        put(&w, pieces[random_below(r, sizeof(pieces) / sizeof(pieces[0]))]);
        one_change(e, at, at);
        return true;
    }
    if (kind == EDIT_REPLACE)
    {
        const char *needle = words[1 + random_below(r, 5)];
        const size_t n = strlen(needle);
        put(&w, words[random_below(r, sizeof(words) / sizeof(words[0]))]);
        for (size_t at = from + 1; e->count < CHANGES && at + n < to; ++at)
        {
            at = find_from(t, at, to, needle);
            if (at == SIZE_MAX || at + n >= to)
            {
                break;
            }
            if (t->bytes[at - 1] == ' ' && t->bytes[at + n] == ' ')
            {
                e->changes[e->count++] =
                    (change){.from = at, .to = at + n, .insert = e->inserted, .length = w.length};
                at += n;
            }
        }
        return e->count != 0;
    }
    if (kind == EDIT_LINE && random_below(r, 2))
    {
        const char *what = random_below(r, 3) ? forced_break : tab;
        const size_t at = find_from(t, from + random_below(r, to - from), to, what);
        put(&w, " ");
        one_change(e, at, at == SIZE_MAX ? at : at + strlen(what));
        return at != SIZE_MAX;
    }
    const size_t at = word_space(t, r, from, to);
    if (at == SIZE_MAX)
    {
        return false;
    }
    size_t end = at;
    switch (kind)
    {
        case EDIT_LETTER:
            put(&w, (const char *[]){"x", "e", "W", "\xc3\xa9"}[random_below(r, 4)]);
            break;
        case EDIT_WORD:
            put(&w, " ");
            put_words(&w, r, 1 + random_below(r, 4));
            break;
        case EDIT_ENTER:
            put(&w, "\n\nThe");
            break;
        case EDIT_ITEM_SPLIT:
        {
            static const char item[] = "\\item";
            const size_t open = brace_open(t, at);
            if (open == SIZE_MAX || open < strlen(item) ||
                memcmp(t->bytes + open - strlen(item), item, strlen(item)))
            {
                return false;
            }
            put(&w, random_below(r, 3) ? "}\n" : "}\n\n");
            put_indent(&w, random_below(r, 3));
            put(&w, "\\item{The");
            break;
        }
        case EDIT_NOTE:
            put_note(&w, r, find_from(t, at, t->length, "\\endnotes") != SIZE_MAX);
            break;
        case EDIT_PROBLEM:
            put(&w, " ");
            put_problem(&w, r);
            break;
        case EDIT_CALL:
            put(&w, " ");
            put_call(&w, r, notes_by_calls(t));
            break;
        case EDIT_STRONG:
            put(&w, " \\strong{");
            put_words(&w, r, 1 + random_below(r, 3));
            put(&w, "}");
            break;
        case EDIT_LINE:
            put(&w, random_below(r, 3) ? forced_break : tab);
            one_change(e, at, at + 1);
            return true;
        case EDIT_ERASE:
            one_change(e, at - 1, at);
            return true;
        default: /* EDIT_DELETE: up to eight words, all of them ordinary letters. */
            for (size_t i = at + 1, spaces = 0; i < to && spaces < 8; ++i)
            {
                if (t->bytes[i] != ' ' && !lower(t->bytes[i]))
                {
                    break;
                }
                if (t->bytes[i] == ' ')
                {
                    end = i;
                    ++spaces;
                }
            }
            one_change(e, at, end);
            return end > at;
    }
    one_change(e, at, at);
    return true;
}

static text text_copy(const text *t)
{
    text copy = {.bytes = malloc(t->length + 1), .length = t->length};
    CHECK(copy.bytes);
    memcpy(copy.bytes, t->bytes, t->length + 1);
    return copy;
}

static void text_free(text *t)
{
    free(t->bytes);
    *t = (text){0};
}

static text text_edited(const text *t, const edit *e)
{
    size_t length = t->length;
    for (size_t i = 0; i < e->count; ++i)
    {
        length = length - (e->changes[i].to - e->changes[i].from) + e->changes[i].length;
    }
    text out = {.bytes = malloc(length + 1)};
    CHECK(out.bytes);
    size_t at = 0;
    for (size_t i = 0; i <= e->count; ++i)
    {
        const size_t end = i < e->count ? e->changes[i].from : t->length;
        memcpy(out.bytes + out.length, t->bytes + at, end - at);
        out.length += end - at;
        if (i < e->count)
        {
            memcpy(out.bytes + out.length, e->changes[i].insert, e->changes[i].length);
            out.length += e->changes[i].length;
            at = e->changes[i].to;
        }
    }
    out.bytes[out.length] = '\0';
    CHECK(out.length == length);
    return out;
}

/* What stands beside the text under test in the document's folder: the picture, and the other files
 * of a book (book_cut). The main one is the text under test, or a file here that has it: `within`,
 * where the text under test is the file at own_path. */
enum
{
    BESIDE = 12,
    STATEMENTS = 256
};

static struct
{
    litryn_live_file files[BESIDE];
    char paths[BESIDE][24];
    size_t count;
    bool within;
} beside;

static const char book_path[] = "book.litryn";
static const char own_path[] = "own.litryn";

static void picture_read(void)
{
    static unsigned char bytes[4096];
    FILE *f = fopen(LITRYN_TEST_ROOT "/examples/resources/fade.png", "rb");
    CHECK(f);
    const size_t length = fread(bytes, 1, sizeof(bytes), f);
    CHECK(!fclose(f) && length && length < sizeof(bytes));
    beside.files[0] = (litryn_live_file){.path = picture_path,
                                         .path_length = sizeof(picture_path) - 1,
                                         .bytes = bytes,
                                         .length = length};
    beside.count = 1;
}

/* `t` as the file at `path`, which has its bytes from now on. */
static void beside_add(const char *path, text t)
{
    const size_t i = beside.count++;
    CHECK(i < BESIDE && strlen(path) < sizeof(beside.paths[i]));
    strcpy(beside.paths[i], path);
    beside.files[i] = (litryn_live_file){.path = beside.paths[i],
                                         .path_length = strlen(path),
                                         .bytes = (unsigned char *)t.bytes,
                                         .length = t.length};
}

/* The picture alone. */
static void beside_clear(void)
{
    while (beside.count > 1)
    {
        free((void *)(uintptr_t)beside.files[--beside.count].bytes);
    }
    beside.within = false;
}

/* The bytes each root statement of `t` stands over, in `from` and `to`: how many, STATEMENTS at
 * most. */
static size_t root_statements(const text *t, size_t from[STATEMENTS], size_t to[STATEMENTS])
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {9};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_handle content;
    litryn_authored_node_info info;
    CHECK(litryn_source_create(a, t->bytes, t->length, &source) == LITRYN_OK &&
          litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
          litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
          litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK &&
          litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK &&
          litryn_authored_lower_full(a, source, syntax, id, &result) == LITRYN_OK &&
          litryn_authored_result_root_content(result, &content) == LITRYN_OK &&
          litryn_authored_result_node(result, content, &info) == LITRYN_OK);
    size_t count = 0;
    for (; count < info.child_count && count < STATEMENTS; ++count)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        CHECK(litryn_authored_result_child(result, content, count, &child) == LITRYN_OK &&
              litryn_authored_result_whole(result, child, &whole) == LITRYN_OK);
        from[count] = whole.start;
        to[count] = whole.start + whole.length;
    }
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return count;
}

/* \\document belongs to a book's main file. */
static bool of_main(const text *t, size_t at)
{
    static const char document[] = "\\document";
    return t->length - at > sizeof(document) &&
           !memcmp(t->bytes + at, document, sizeof(document) - 1);
}

static text text_written(const writer *w)
{
    text t = {.bytes = malloc(w->length + 1), .length = w->length};
    CHECK(t.bytes);
    memcpy(t.bytes, w->bytes, w->length + 1);
    return t;
}

static void put_part(writer *w, const text *t, size_t from, size_t to)
{
    CHECK(to - from < w->room - w->length);
    memcpy(w->bytes + w->length, t->bytes + from, to - from);
    w->length += to - from;
    w->bytes[w->length] = '\0';
}

/* At times an \\include that takes no file in: a missing file's, one's that is there already, the
 * main file's, or one that names none. */
static void put_unread(writer *w, random_state *r)
{
    static const char *const unread[] = {
        "\n\\include(\"none.litryn\")",     "\n\\include(\"part-0.litryn\")",
        "\n\\include(\"book.litryn\")",     "\n\\include(\"../part.litryn\")",
        "\n\\include(\"part-0.litryn\"){}", "\n\\include(5)"};
    if (!random_below(r, 6))
    {
        put(w, unread[random_below(r, sizeof(unread) / sizeof(unread[0]))]);
    }
}

/* `t` as a book (LANGUAGE §7): some of its root statements, or a few of them together, each in a
 * file that stands where they did, and at times another of those in it. The text under test is
 * returned: the main file's, or that of the file with the longest statement. */
static text book_cut(const text *t, random_state *r)
{
    static char buffers[2][TEXT_CAP];
    static size_t from[STATEMENTS];
    static size_t to[STATEMENTS];
    const size_t count = root_statements(t, from, to);
    size_t longest = 0;
    for (size_t i = 1; i < count; ++i)
    {
        longest = to[i] - from[i] > to[longest] - from[longest] ? i : longest;
    }
    beside.within = !random_below(r, 3);
    writer main = {.bytes = buffers[0], .room = TEXT_CAP};
    writer file = {.bytes = buffers[1], .room = TEXT_CAP};
    buffers[0][0] = '\0';
    size_t at = 0;
    text own = {0};
    random_state apart = *r; /* What takes no file in leaves the rest of the book as it is. */
    for (size_t i = 0; i < count;)
    {
        const bool held = i == longest;
        /* Room is left for one in it, and for the main file. */
        if (held ? !beside.within
                 : of_main(t, from[i]) || random_below(r, 2) || beside.count + 3 > BESIDE)
        {
            ++i;
            continue;
        }
        size_t end = i + 1;
        while (!held && end < count && end != longest && !of_main(t, from[end]) &&
               random_below(r, 3))
        {
            ++end;
        }
        char path[24];
        (void)snprintf(path, sizeof(path), "part-%zu.litryn", beside.count);
        const size_t inner = !held && end - i > 1 && random_below(r, 2) ? end - 1 : end;
        file.length = 0;
        put_part(&file, t, from[i], to[inner - 1]);
        put_unread(&file, &apart);
        put(&file, "\n");
        if (inner < end)
        {
            put(&file, "\\include(\"inner-");
            put(&file, path);
            put(&file, "\")\n");
        }
        put_part(&main, t, at, from[i]);
        put(&main, "\\include(\"");
        put(&main, held ? own_path : path);
        put(&main, "\")");
        put_unread(&main, &apart);
        if (held)
        {
            own = text_written(&file);
        }
        else
        {
            beside_add(path, text_written(&file));
        }
        if (inner < end)
        {
            char within[32];
            (void)snprintf(within, sizeof(within), "inner-%s", path);
            file.length = 0;
            put_part(&file, t, from[inner], to[inner]);
            put(&file, "\n");
            beside_add(within, text_written(&file));
        }
        at = to[end - 1];
        i = end;
    }
    put_part(&main, t, at, t->length);
    const text whole = text_written(&main);
    if (!own.bytes)
    {
        beside.within = false;
        return whole;
    }
    beside_add(book_path, whole);
    return own;
}

/* A session of the text under test with what stands beside it. */
static litryn_editor_session *session_open(litryn_allocator a, litryn_u64 id,
                                           const litryn_live_policy *policy, const text *source)
{
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(a, id, policy, source->bytes, source->length,
                                                  beside.files, beside.count, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(!beside.within ||
          litryn_editor_session_book_context(s, book_path, own_path) == LITRYN_OK);
    return s;
}

/* Filled memory (test_allocator_filled), and how many blocks of it are held. */
typedef struct held_memory
{
    litryn_allocator of;
    size_t blocks;
} held_memory;

static void *held_allocate(void *user, size_t size, size_t alignment)
{
    held_memory *m = user;
    void *memory = NULL;
    m->blocks += litryn_allocate(m->of, size, alignment, &memory) == LITRYN_OK;
    return memory;
}

static void held_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    held_memory *m = user;
    m->blocks -= memory != NULL;
    litryn_deallocate(m->of, memory, size, alignment);
}

/* The session under test with the text it should hold and the texts Undo and Redo go to. */
typedef struct subject
{
    held_memory memory; /* Its session's. */
    litryn_live_native_policy native;
    litryn_live_policy policy;
    litryn_editor_session *s;
    litryn_live_report report;
    litryn_u64 sequence;
    bool trusts; /* Whatever Lua the text holds. */
    text now;
    text undo[HISTORY], redo[HISTORY];
    size_t undos, redos;
} subject;

/* The pages the editor would have in view: two at the edited end, or every page. */
static void view_set(subject *t, bool view, bool at_end)
{
    t->native.demand.built[0].first = 0;
    some_pages(&t->native.demand, view ? 2 : 0);
    litryn_live_snapshot snap;
    litryn_native_edit_view edits;
    if (view && at_end && litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
        snap.interaction && litryn_native_edit_get(snap.interaction, &edits) == LITRYN_OK &&
        edits.pages > 2)
    {
        t->native.demand.built[0].first = edits.pages - 2;
        some_pages(&t->native.demand, edits.pages);
    }
}

/* The Lua the session holds trusted, if it holds any that is not. */
static void session_trusts(litryn_editor_session *s, litryn_u64 *sequence)
{
    if (!litryn_editor_session_authorized(s))
    {
        const litryn_editor_command trust = {.sequence = ++*sequence,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && litryn_editor_session_authorized(s));
    }
}

static void subject_open(subject *t, const text *source, bool verify, bool trusts)
{
    *t = (subject){.memory.of = test_allocator_filled(false),
                   .native = session_native,
                   .trusts = trusts,
                   .now = text_copy(source)};
    const litryn_allocator memory = {&t->memory, held_allocate, held_deallocate};
    t->native.reuse_plans = t->native.update_sections = true;
    t->native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t->native.glyph_runs = true;
    t->native.publication_reuse =
        verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
    t->native.retention_allocator = memory;
    t->policy = session_policy();
    t->policy.native = &t->native;
    t->s = session_open(memory, 8, &t->policy, source);
    if (trusts)
    {
        session_trusts(t->s, &t->sequence);
    }
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
}

static void texts_free(text *texts, size_t *count)
{
    while (*count)
    {
        text_free(&texts[--*count]);
    }
}

static void subject_close(subject *t)
{
    litryn_editor_session_destroy(t->s);
    CHECK(!t->memory.blocks); /* A session closed after its edits holds nothing. */
    texts_free(t->undo, &t->undos);
    texts_free(t->redo, &t->redos);
    text_free(&t->now);
}

static void text_push(text *texts, size_t *count, text t)
{
    if (*count == HISTORY)
    {
        text_free(&texts[0]);
        memmove(texts, texts + 1, (HISTORY - 1) * sizeof(*texts));
        --*count;
    }
    texts[(*count)++] = t;
}

/* The UTF-16 units of the text before byte `at`, counted on from an earlier place. */
static size_t units_to(const text *t, size_t *byte, size_t *units, size_t at)
{
    for (; *byte < at; ++*byte)
    {
        const unsigned char b = (unsigned char)t->bytes[*byte];
        *units += (b & 0xc0u) == 0x80u ? 0 : b >= 0xf0u ? 2 : 1;
    }
    return *units;
}

/* The command and, `published`, its publication: what a key costs, in a function of its own for a
 * profiler to count (callgrind --toggle-collect=measured_edit --dump-after=measured_edit). */
__attribute__((noinline)) static litryn_result measured_edit(subject *t,
                                                             const litryn_editor_command *command,
                                                             bool published,
                                                             litryn_editor_receipt *receipt)
{
    const litryn_result r = litryn_editor_session_execute(t->s, command, receipt);
    if (r != LITRYN_OK || receipt->status != LITRYN_OK)
    {
        return r;
    }
    if (t->trusts)
    {
        session_trusts(t->s, &t->sequence);
    }
    return published ? litryn_editor_session_prepare(t->s, &t->report) : LITRYN_OK;
}

static double now_ms(void)
{
    struct timespec t;
    CHECK(timespec_get(&t, TIME_UTC));
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* One edit made and, `published`, published. False with a reason where the session does not take it
 * as this test's own text does. */
static bool subject_edit(subject *t, const edit *e, bool published, double *ms, const char **why)
{
    litryn_editor_source_change changes[CHANGES];
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = litryn_editor_session_state(t->s).revision,
                                     .kind = e->kind == EDIT_UNDO   ? LITRYN_EDITOR_UNDO
                                             : e->kind == EDIT_REDO ? LITRYN_EDITOR_REDO
                                                                    : LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = changes,
                                     .count = e->count};
    text next;
    if (e->kind == EDIT_UNDO || e->kind == EDIT_REDO)
    {
        const bool undo = e->kind == EDIT_UNDO;
        text *from = undo ? t->undo : t->redo;
        size_t *count = undo ? &t->undos : &t->redos;
        CHECK(*count);
        next = from[--*count];
        text_push(undo ? t->redo : t->undo, undo ? &t->redos : &t->undos, t->now);
        command.changes = NULL;
    }
    else
    {
        size_t byte = 0, units = 0;
        for (size_t i = 0; i < e->count; ++i)
        {
            const change *c = &e->changes[i];
            changes[i].from = units_to(&t->now, &byte, &units, c->from);
            changes[i].to = units_to(&t->now, &byte, &units, c->to);
            changes[i].text = c->insert;
            changes[i].length = c->length;
        }
        next = text_edited(&t->now, e);
        text_push(t->undo, &t->undos, t->now);
        texts_free(t->redo, &t->redos);
    }
    t->now = next;
    litryn_editor_receipt receipt = {0};
    const double before = now_ms();
    const litryn_result r = measured_edit(t, &command, published, &receipt);
    *ms = now_ms() - before;
    if (r != LITRYN_OK || receipt.status != LITRYN_OK)
    {
        *why = "the session refused the edit";
        return false;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &length);
    if (length != t->now.length || memcmp(bytes, t->now.bytes, length))
    {
        *why = "the source is not the edited text";
        return false;
    }
    return true;
}

static bool same_bytes(litryn_vector *a, litryn_vector *b)
{
    const bool same =
        a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length));
    litryn_vector_destroy(a);
    litryn_vector_destroy(b);
    return same;
}

/* A session's caret stops, one text's after another's. */
typedef struct stops_read
{
    const litryn_live_session *of;
    litryn_native_scene_ref next;
    litryn_native_edit_source_reader reader; /* Of the text `next` stands in, once it is read. */
} stops_read;

/* The next stop and where in the source what is typed there is written, SIZE_MAX where nothing can
 * be; false past the last. */
static bool stop_next(stops_read *s, litryn_native_scene_ref *stop, litryn_native_edit_source *to)
{
    while (!s->reader.capture || s->next.local == s->reader.capture->stop_count)
    {
        const litryn_native_presentation *of = NULL;
        if (s->reader.capture)
        {
            s->next = (litryn_native_scene_ref){.story = s->next.story + 1};
        }
        if (litryn_native_scene_child(snapshot_scene(&s->of->good), s->next.story, &of) !=
            LITRYN_OK)
        {
            return false;
        }
        s->reader = (litryn_native_edit_source_reader){.capture = &of->interaction};
    }
    *stop = s->next;
    CHECK(litryn_native_edit_source_read(&s->reader, s->next.local++, to) == LITRYN_OK);
    to->position +=
        to->position == SIZE_MAX
            ? 0
            : (size_t)litryn_native_publication_story_moved(s->of->good.complete, stop->story).by;
    return true;
}

/* Whether what is typed at each caret stop is written at the same byte. */
static bool same_stops(const litryn_editor_session *warm, const litryn_editor_session *cold)
{
    stops_read xs = {.of = warm->live};
    stops_read ys = {.of = cold->live};
    litryn_native_scene_ref a, b;
    litryn_native_edit_source x, y;
    while (stop_next(&xs, &a, &x))
    {
        CHECK(stop_next(&ys, &b, &y) && a.story == b.story && a.local == b.local);
        if (x.position != y.position || (x.position != SIZE_MAX && x.affinity != y.affinity))
        {
            fprintf(stderr,
                    "what is typed at stop %zu of text %zu goes to byte %zd (%d), a new session's "
                    "to %zd (%d)\n",
                    a.local, a.story, (ptrdiff_t)x.position, (int)x.affinity, (ptrdiff_t)y.position,
                    (int)y.affinity);
            return false;
        }
    }
    CHECK(!stop_next(&ys, &b, &y));
    return true;
}

static bool same_cells(const litryn_editor_session *of_warm, const litryn_editor_session *of_cold)
{
    litryn_live_snapshot ws, cs;
    CHECK(litryn_editor_session_snapshot(of_warm, &ws) == LITRYN_OK &&
          litryn_editor_session_snapshot(of_cold, &cs) == LITRYN_OK);
    const litryn_native_edit *const warm = ws.interaction;
    const litryn_native_edit *const cold = cs.interaction;
    litryn_native_edit_view w, c;
    if (!warm || !cold)
    {
        return !warm == !cold;
    }
    CHECK(litryn_native_edit_get(warm, &w) == LITRYN_OK &&
          litryn_native_edit_get(cold, &c) == LITRYN_OK);
    if (w.count != c.count || w.targets != c.targets || w.lines != c.lines || w.pages != c.pages)
    {
        return false;
    }
    for (size_t i = 0; i < w.count; ++i)
    {
        litryn_native_edit_cell a, b;
        CHECK(litryn_native_edit_read_cell(warm, i, &a) == LITRYN_OK &&
              litryn_native_edit_read_cell(cold, i, &b) == LITRYN_OK);
        if (a.target != b.target || a.cluster != b.cluster || a.start != b.start ||
            a.navigation_group != b.navigation_group || a.left != b.left || a.top != b.top ||
            a.right != b.right || a.bottom != b.bottom || a.page != b.page || a.line != b.line ||
            a.length != b.length || a.kind != b.kind ||
            a.logical_before_word != b.logical_before_word ||
            a.logical_after_word != b.logical_after_word || a.rtl != b.rtl ||
            a.suppressed != b.suppressed || a.singleton_right != b.singleton_right)
        {
            const litryn_native_edit_cell *const both[2] = {&a, &b};
            for (size_t k = 0; k < 2; ++k)
            {
                const litryn_native_edit_cell *x = both[k];
                fprintf(stderr,
                        "%s cell %zu: page %zu line %zu start %zu length %zu kind %d left %lld "
                        "right %lld top %lld bottom %lld target %zu cluster %zu group %zu word %zu "
                        "to %zu rtl %d suppressed %d alone %d\n",
                        k ? "new session's" : "session's", i, (size_t)x->page, (size_t)x->line,
                        (size_t)x->start, (size_t)x->length, (int)x->kind, (long long)x->left,
                        (long long)x->right, (long long)x->top, (long long)x->bottom,
                        (size_t)x->target, (size_t)x->cluster, (size_t)x->navigation_group,
                        (size_t)x->logical_before_word, (size_t)x->logical_after_word, (int)x->rtl,
                        (int)x->suppressed, (int)x->singleton_right);
            }
            return false;
        }
    }
    return same_stops(of_warm, of_cold);
}

/* Whether the report says that a text may not go around an object: it is set as if no wrap
 * reached it (3091 where no column leaves it room, 3122, 3160 to 3164), or the texts' places had
 * not settled before the last pass. */
static bool wraps_refused(const litryn_editor_session *s, const litryn_live_report *report)
{
    litryn_editor_problem problem;
    bool refused = false;
    for (size_t i = 0; !refused && litryn_editor_session_problems_from(s, i, &problem, 1); ++i)
    {
        const size_t code = problem.code;
        refused = code == 3091 || code == 3122 || (code >= 3160 && code <= 3164);
    }
    return refused || report->wrap_passes >= LITRYN_PUBLISHING_WRAP_PASSES;
}

/* Whether the file that `page` is written in goes on behind it with a paragraph that says its name
 * (put_plate), and in `begins` the blank line there and what that one begins with. */
static bool named_behind(const litryn_editor_session *s, const litryn_publishing_page *page,
                         char begins[40])
{
    char call[40];
    (void)snprintf(call, sizeof(call), "\\page(%s,", page->own_id);
    (void)snprintf(begins, 40, "\n\nAfter %s ", page->own_id);
    const size_t from = page->declaration.start;
    const size_t to = from + page->declaration.length;
    size_t length = 0;
    const void *bytes = litryn_editor_session_bytes(s, &length);
    for (size_t i = 0;; ++i)
    {
        if (length > to && length - to > strlen(begins) &&
            !memcmp((const char *)bytes + from, call, strlen(call)) &&
            !memcmp((const char *)bytes + to, begins, strlen(begins)))
        {
            return true;
        }
        if (i == beside.count)
        {
            return false;
        }
        bytes = beside.files[i].bytes;
        length = beside.files[i].length;
    }
}

/* The text's page that holds the line before the one that begins with `begins`, or this one where
 * it is the first; false where there is none or that page is not made. An empty paragraph's line
 * begins at the byte the next one does, and is not that one. */
static bool line_before(const litryn_text_display_view *d, const char *begins, size_t *page)
{
    litryn_line_compose_line_reader reader = litryn_line_compose_lines_read(d->composition);
    size_t at = 0;
    for (; at < d->composition->line_count; ++at)
    {
        /* An object's own line and an empty paragraph's show no text, and begin where the next
         * one's does. */
        const litryn_line_compose_line line = litryn_line_compose_read_line(&reader, at);
        if (line.display_length &&
            litryn_text_display_text_is(d, line.display_start, (const unsigned char *)begins,
                                        strlen(begins)))
        {
            break;
        }
    }
    for (size_t l = 0; at < d->composition->line_count && l < d->line_count; ++l)
    {
        if (litryn_text_display_line_composition_line(d, l) == at - (at != 0))
        {
            *page = litryn_text_display_line_page(d, l);
            return litryn_text_display_page_exact(d, *page);
        }
    }
    return false;
}

/* Whether each page written in a text follows the text's page that holds the line before it
 * (LANGUAGE §4 rule 3): the paragraph behind it says its name, so that no place of the source is
 * asked where that line came from. */
static bool pages_follow(const char *name, const litryn_editor_session *s,
                         const litryn_native_scene *scene, const litryn_publishing *graph)
{
    litryn_publishing_view g;
    CHECK(litryn_publishing_get(graph, &g) == LITRYN_OK);
    for (size_t k = 0; k < g.insertion_count; ++k)
    {
        const litryn_publishing_page *page =
            litryn_publishing_page_definition_at(graph, g.insertions[k]);
        char begins[40];
        const litryn_native_presentation *of = NULL;
        const bool named =
            page->own_id && strlen(page->own_id) < 24 && named_behind(s, page, begins);
        for (size_t story = 0; named && litryn_native_scene_child(scene, story, &of) == LITRYN_OK;
             ++story)
        {
            litryn_text_display_view d;
            size_t at = 0;
            CHECK(litryn_text_display_get(litryn_render_frame_display(of->frame), &d) == LITRYN_OK);
            if (!d.composition || !line_before(&d, begins + 2, &at))
            {
                continue;
            }
            const size_t before =
                litryn_text_stand_before(litryn_native_scene_stand(scene, story), g.insertions[k]);
            if (before != at + 1)
            {
                fprintf(stderr,
                        "%s: page %s follows page %zu of its text, whose text before it ends on "
                        "page %zu\n",
                        name, page->own_id, before, at + 1);
                return false;
            }
        }
    }
    return true;
}

/* Whether the lines of every text stand as a reader expects them (layout_checks.h), and the pages
 * written in it where they are to. */
static bool lines_stand(const char *name, litryn_editor_session *s,
                        const litryn_live_report *report)
{
    litryn_publishing_report graph = {0};
    if (!wraps_refused(s, report))
    {
        CHECK(litryn_editor_session_publishing(s, report->revision, &graph) == LITRYN_OK);
    }
    const litryn_native_scene *const scene = snapshot_scene(&s->live->good);
    const bool stand = !scene_faults(name, scene, graph.result) &&
                       (!graph.result || pages_follow(name, s, scene, graph.result));
    litryn_publishing_destroy(graph.result);
    return stand;
}

/* Why a document is refused: the phase and the status its report gives, and the code of its first
 * problem that is no warning, 0 for none; and how often. */
typedef struct refusal
{
    litryn_live_phase phase;
    litryn_result status;
    size_t code, count;
} refusal;

enum
{
    REFUSALS = 8 /* The reasons told of one document; more are counted with the last. */
};

/* What was compared with a new session's: publications, those of them written as a PDF, those that
 * showed the pages in view first, others pending, and the documents both refuse, each reason once.
 */
typedef struct tally
{
    size_t compared, written, in_view, refused;
    refusal reasons[REFUSALS];
    size_t reason_count;
} tally;

/* Counts a document the session refuses, as a new one does. False where none of its problems is one
 * that refuses a document (LANGUAGE "Problems and their stand-ins"): whatever else is wrong in a
 * text, and whatever layout fails at, stands in. */
static bool refusal_counted(const litryn_editor_session *s, const litryn_live_report *report,
                            tally *done)
{
    refusal is = {.phase = report->phase, .status = report->status};
    bool meant = false;
    litryn_editor_problem problem;
    for (size_t i = 0; litryn_editor_session_problems_from(s, i, &problem, 1); ++i)
    {
        is.code =
            !is.code && problem.code < LITRYN_PUBLISHING_WARNING_BASE ? problem.code : is.code;
        meant |= litryn_problem_class_of((unsigned)problem.code) == LITRYN_PROBLEM_CLASS_DOCUMENT;
    }
    size_t k = 0;
    while (k < done->reason_count &&
           (done->reasons[k].phase != is.phase || done->reasons[k].status != is.status ||
            done->reasons[k].code != is.code))
    {
        ++k;
    }
    if (k == done->reason_count && k < REFUSALS)
    {
        done->reasons[done->reason_count++] = is;
    }
    ++done->reasons[k < REFUSALS ? k : REFUSALS - 1].count;
    ++done->refused;
    return meant;
}

/* Says how many documents both refused and, in brackets, of what. */
static void refusals_print(const tally *done)
{
    static const char *const phases[] = {"none",          "frontend", "evaluation", "projection",
                                         "serialization", "layout",   "outlines",   "inspection"};
    printf("%zu refused as its are", done->refused);
    for (size_t i = 0; i < done->reason_count; ++i)
    {
        const refusal *of = &done->reasons[i];
        printf("%s%zu by the %s, %s", i ? "; " : " (", of->count, phases[of->phase],
               litryn_result_string(of->status));
        if (of->code)
        {
            printf(", problem %zu", of->code);
        }
    }
    printf("%s\n", done->reason_count ? ")" : "");
}

/* The PDF a session writes of its publication, every page and each problem standing in: true when
 * it is written. Refused, preflight must name a story for it that no stand-in mends, set overset,
 * unplaced or overfull, or say that there are no pages: a PDF asked for wrongly is refused too, and
 * would be the same nothing in any two sessions. */
static bool pdf_written(litryn_editor_session *s, const litryn_live_report *r, litryn_vector *out)
{
    litryn_native_preflight checked = {0};
    CHECK(litryn_editor_session_preflight(s, r->revision, r->publication, &checked) == LITRYN_OK);
    bool refused = !checked.pages;
    for (size_t i = 0; i < checked.stories; ++i)
    {
        refused = refused || (checked.flags[i] & ~(unsigned)LITRYN_NATIVE_PROOF_PROBLEM);
    }
    litryn_native_preflight_release(&checked);
    CHECK(litryn_editor_session_proof(s, r->revision, r->publication, true, SIZE_MAX,
                                      (size_t)1 << 30, true, out) ==
          (refused ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
    CHECK(refused == !out->length);
    return !refused;
}

/* Whether both sessions write the same PDF, or neither one. */
static bool same_pdf(litryn_editor_session *a, const litryn_live_report *ra,
                     litryn_editor_session *b, const litryn_live_report *rb, size_t *written)
{
    litryn_vector of_a = {0}, of_b = {0};
    const bool x = pdf_written(a, ra, &of_a);
    const bool y = pdf_written(b, rb, &of_b);
    *written += x;
    return same_bytes(&of_a, &of_b) && x == y;
}

/* The facts round byte `at`, a dot for each byte that prints nothing. */
static void facts_print(const char *whose, const litryn_vector *facts, size_t at)
{
    const unsigned char *const bytes = facts->data;
    fprintf(stderr, "%s facts round byte %zu of %zu: ", whose, at, facts->length);
    for (size_t i = at < 120 ? 0 : at - 120; i < facts->length && i < at + 80; ++i)
    {
        fputc(bytes[i] < 32 || bytes[i] > 126 ? '.' : bytes[i], stderr);
    }
    fputc('\n', stderr);
}

/* Whether both hold the same facts; where they first differ is printed. */
static bool same_facts(const litryn_vector *a, const litryn_vector *b)
{
    const unsigned char *const x = a->data, *const y = b->data;
    size_t at = 0;
    while (at < a->length && at < b->length && x[at] == y[at])
    {
        ++at;
    }
    if (at == a->length && at == b->length)
    {
        return true;
    }
    facts_print("its", a, at);
    facts_print("a new session's", b, at);
    return false;
}

/* One of the caret stops shown, drawn by `at`: any, or as often the next one where a body begins
 * that is empty or has a command first, as one has that holds nothing written there. */
static size_t stop_drawn(const litryn_editor_session *s, const litryn_native_edit_view *shown,
                         uint64_t at)
{
    const litryn_native_scene *scene = snapshot_scene(&s->live->good);
    size_t drawn = (size_t)(at / 2 % (2 * shown->count));
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    stops_read of = {.of = s->live};
    litryn_native_scene_ref stop;
    litryn_native_edit_source to;
    /* From a cell that takes no caret, from the first. */
    (void)litryn_native_scene_stop(scene, shown->identity, drawn, &of.next);
    while (at % 2 && stop_next(&of, &stop, &to))
    {
        const size_t p = to.position;
        if (p && p < length && memchr("{|\n", bytes[p - 1], 3) && memchr("\\}", bytes[p], 2) &&
            litryn_native_scene_locate_stop(scene, shown->identity, stop, &drawn) == LITRYN_OK)
        {
            break;
        }
    }
    return drawn;
}

/* A letter typed with the caret at one of the stops shown, drawn by `at`, as the page sends it. */
static void letter_typed(litryn_editor_session *s, litryn_u64 *sequence, uint64_t at,
                         litryn_result results[2])
{
    litryn_live_snapshot now;
    litryn_native_edit_view shown;
    litryn_native_edit_stop stop;
    results[0] = results[1] = LITRYN_OK;
    CHECK(litryn_editor_session_snapshot(s, &now) == LITRYN_OK);
    if (!now.interaction || litryn_native_edit_get(now.interaction, &shown) != LITRYN_OK ||
        !shown.count)
    {
        return;
    }
    const size_t i = stop_drawn(s, &shown, at);
    if (litryn_native_edit_stop_get(now.interaction, shown.identity, i, &stop) != LITRYN_OK)
    {
        return;
    }
    const litryn_editor_command typed = {.sequence = ++*sequence,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = {.epoch = now.epoch,
                                                    .generation = now.generation,
                                                    .revision = now.revision,
                                                    .attempt = now.attempt,
                                                    .publication = now.publication,
                                                    .evaluation = shown.identity.evaluation,
                                                    .resources = shown.identity.resources,
                                                    .target = stop.target,
                                                    .anchor = i,
                                                    .focus = i},
                                         .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                         .text = "x",
                                         .length = 1};
    litryn_editor_receipt receipt = {0};
    results[0] = litryn_editor_session_execute(s, &typed, &receipt);
    results[1] = receipt.status;
}

/* Whether a letter typed where one of the carets stands is written, or refused, alike by both
 * sessions, which it changes. */
static bool typed_alike(litryn_editor_session *warm, litryn_u64 *sequence,
                        litryn_editor_session *cold, litryn_u64 *other, uint64_t at)
{
    litryn_result x[2], y[2];
    size_t n = 0, m = 0;
    letter_typed(warm, sequence, at, x);
    letter_typed(cold, other, at, y);
    const unsigned char *a = litryn_editor_session_bytes(warm, &n);
    const unsigned char *b = litryn_editor_session_bytes(cold, &m);
    return x[0] == y[0] && x[1] == y[1] && n == m && !memcmp(a, b, n);
}

/* The publication is the one a new session composes from the same bytes, trusted alike: the facts,
 * every editing cell and where what is typed there goes, the PDF and the problems, or the same
 * refusal; of a text with Lua not trusted, which has neither facts nor PDF, the cells and the
 * problems. With `typing`, a letter is typed at one of the carets shown too, and stays. Says what
 * differs. */
static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm, const text *t,
                        bool trusts, litryn_u64 *typed_as, uint64_t typing, tally *done,
                        const char **why)
{
    litryn_u64 sequence = 0;
    litryn_live_policy policy = session_policy();
    litryn_editor_session *const cold = session_open(test_allocator_filled(true), 7, &policy, t);
    litryn_live_report report;
    if (trusts)
    {
        session_trusts(cold, &sequence);
    }
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    const bool shown = report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
    *why = NULL;
    if (warm->phase != report.phase || warm->status != report.status)
    {
        fprintf(stderr, "phase %d status %d, new session: phase %d status %d\n", (int)warm->phase,
                (int)warm->status, (int)report.phase, (int)report.status);
        *why = "the outcome is not a new session's";
    }
    else if (shown)
    {
        ++done->compared;
        const size_t cap = (size_t)1 << 30;
        litryn_vector a = {0}, b = {0};
        const litryn_result ra =
            litryn_editor_session_facts(s, warm->revision, warm->publication, cap, &a);
        const litryn_result rb =
            litryn_editor_session_facts(cold, report.revision, report.publication, cap, &b);
        *why = !same_facts(&a, &b) || ra != rb ? "the facts differ" : NULL;
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
        *why = !*why && !same_cells(s, cold) ? "the editing cells differ" : *why;
        const bool painted = !litryn_editor_session_authorized(cold) ||
                             same_pdf(s, warm, cold, &report, &done->written);
        *why = !*why && !painted ? "the PDF differs" : *why;
        *why =
            !*why && !lines_stand("a new session", cold, &report) ? "its lines stand wrong" : *why;
    }
    else if (!refusal_counted(cold, &report, done))
    {
        *why = "it is refused, a new session's too, for no problem that refuses a document";
    }
    *why = !*why && !same_problems(s, cold) ? "the problems differ" : *why;
    if (!*why && shown && typing && !typed_alike(s, typed_as, cold, &sequence, typing))
    {
        *why = "a letter typed where the caret stands is written otherwise";
    }
    litryn_editor_session_destroy(cold);
    return !*why;
}

/* Every page of the current text exact, as the editor completes a publication made for a view. */
static void subject_complete(subject *t)
{
    view_set(t, false, false);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
}

static bool subject_ready(const subject *t)
{
    return t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK;
}

/* Whether an edit of `set` would say little about what the set is for: the text is refused, or a
 * list or block of a text of them may stand in it as its own source, one long paragraph. */
static bool subject_says_little(const subject *t, edit_set set)
{
    litryn_editor_problem problem;
    return !subject_ready(t) ||
           (set == EDITS_SCOPED && litryn_editor_session_problems_from(t->s, 0, &problem, 1));
}

static edit_kind kind_draw(random_state *r, const subject *t, edit_set set)
{
    /* It is mostly undone at once. */
    if (t->undos && subject_says_little(t, set) && random_below(r, 4))
    {
        return EDIT_UNDO;
    }
    if (!random_below(r, 30))
    {
        return EDIT_END;
    }
    for (;;)
    {
        size_t total = 0;
        for (size_t k = 0; k < EDIT_KINDS; ++k)
        {
            total += kind_weights[set][k];
        }
        size_t at = random_below(r, total);
        size_t k = 0;
        for (; at >= kind_weights[set][k]; ++k)
        {
            at -= kind_weights[set][k];
        }
        if ((k != EDIT_UNDO || t->undos) && (k != EDIT_REDO || t->redos))
        {
            return (edit_kind)k;
        }
    }
}

/* A change to the bytes already there makes no step Undo could take back, but where they are typed
 * again. */
static bool edit_is_nothing(const text *t, const edit *e)
{
    bool nothing = e->count != 0 && e->kind != EDIT_END;
    for (size_t i = 0; i < e->count; ++i)
    {
        const change *c = &e->changes[i];
        nothing = nothing && c->to - c->from == c->length &&
                  !memcmp(t->bytes + c->from, c->insert, c->length);
    }
    return nothing;
}

/* The next edit of t within the text's start or its end. */
static void edit_draw(edit *e, random_state *r, const subject *t, edit_set set, bool *at_end)
{
    for (;;)
    {
        *at_end = random_below(r, 2) != 0;
        const text *now = &t->now;
        const size_t body = find_from(now, 0, now->length, "){\n");
        const size_t middle = find_from(now, 0, now->length, front_end);
        const size_t end = find_from(now, 0, now->length, back_start);
        /* A text whose marks an edit broke is edited anywhere. */
        size_t from = body == SIZE_MAX ? 0 : body + 3, to = now->length;
        if (middle != SIZE_MAX && end != SIZE_MAX && middle < end && from < middle)
        {
            to = *at_end ? to : middle;
            from = *at_end ? end + strlen(back_start) : from;
        }
        if (edit_make(e, kind_draw(r, t, set), now, r, from, to) && !edit_is_nothing(now, e))
        {
            *at_end = *at_end || e->kind == EDIT_END;
            return;
        }
    }
}

static void keep_text(const char *directory, uint64_t seed, size_t number, const char *name,
                      const text *t)
{
    char path[1024];
    const int n = snprintf(path, sizeof(path), "%s/random-%llu-%zu-%s.litryn", directory,
                           (unsigned long long)seed, number, name);
    CHECK(n > 0 && (size_t)n < sizeof(path));
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(t->bytes, 1, t->length, f) == t->length && !fclose(f));
    fprintf(stderr, "  %s\n", path);
}

/* The text of a file. */
static text file_read(const char *path)
{
    static char buffer[TEXT_CAP];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    text of = {.bytes = buffer, .length = fread(buffer, 1, sizeof(buffer) - 1, f)};
    CHECK(!fclose(f));
    buffer[of.length] = '\0';
    return text_copy(&of);
}

/* The other files of a book, named as they stand there. */
static void beside_keep(const char *directory, uint64_t seed)
{
    for (size_t i = 1; i < beside.count; ++i)
    {
        text held = {.bytes = (char *)(uintptr_t)beside.files[i].bytes,
                     .length = beside.files[i].length};
        char name[24];
        (void)snprintf(name, sizeof(name), "%.*s", (int)strcspn(beside.paths[i], "."),
                       beside.paths[i]);
        keep_text(directory, seed, i, name, &held);
    }
}

/* The other files of a book that failed, from LITRYN_RANDOM_BESIDE: "PATH=FILE PATH=FILE ...", the
 * path in the book and the file kept; one at book_path has the text under test. */
static void beside_read(void)
{
    const char *listed = getenv("LITRYN_RANDOM_BESIDE");
    while (listed && *listed)
    {
        const size_t length = strcspn(listed, " ");
        const size_t named = strcspn(listed, "=");
        char path[24];
        char file[1024];
        CHECK(named < length && named < sizeof(path) && length - named - 1 < sizeof(file));
        (void)snprintf(path, sizeof(path), "%.*s", (int)named, listed);
        (void)snprintf(file, sizeof(file), "%.*s", (int)(length - named - 1), listed + named + 1);
        beside_add(path, file_read(file));
        beside.within |= !strcmp(path, book_path);
        listed += length + strspn(listed + length, " ");
    }
}

/* Whether the last build went on from the one before, failed, and was composed whole instead: its
 * publication is right and shows nothing of the fault. */
static bool subject_fell_back(const subject *t)
{
    if (!subject_ready(t) || t->report.flow_speculation_failure == LITRYN_OK)
    {
        return false;
    }
    fprintf(stderr, "a build's own attempt failed with status %d\n",
            (int)t->report.flow_speculation_failure);
    return true;
}

enum
{
    VIEW_PAGES = 1024
};

/* The pages a publication shows, each with its state, and its whole output. */
typedef struct view_shown
{
    litryn_vector output;
    size_t pages, pending;
    unsigned char states[VIEW_PAGES];
} view_shown;

/* What the session shows of its text, nothing where it is refused or its Lua is not trusted. */
static void view_read(const subject *t, view_shown *out)
{
    *out = (view_shown){0};
    litryn_live_snapshot snap;
    if (!subject_ready(t) || litryn_editor_session_snapshot(t->s, &snap) != LITRYN_OK ||
        !snap.segment_count)
    {
        return;
    }
    CHECK(snapshot_whole(&snap, &out->output));
    out->pages = sections_pages(&out->output);
    CHECK(out->pages <= VIEW_PAGES && page_states(&out->output, out->pages, out->states));
    for (size_t p = 0; p < out->pages; ++p)
    {
        out->pending += !(out->states[p] & 1);
    }
}

/* Whether every page shown exact while others were pending is painted so in the completed text. */
static bool view_stands(const view_shown *seen, const view_shown *whole)
{
    bool same = seen->pages == whole->pages;
    const char *from[2] = {0};
    for (size_t p = 0; same && p < seen->pages; ++p)
    {
        const unsigned char *a, *b;
        size_t an, bn;
        CHECK(page_paint_from(&seen->output, &from[0], p, &a, &an) &&
              page_paint_from(&whole->output, &from[1], p, &b, &bn));
        same = !(seen->states[p] & 1) || (an == bn && !memcmp(a, b, an));
        if (!same)
        {
            size_t at = 0;
            while (at < an && at < bn && a[at] == b[at])
            {
                ++at;
            }
            const size_t before = at < 160 ? at : 160;
            fprintf(stderr, "page %zu in view, from byte %zu:\n%.*s\nwhole:\n%.*s\n", p, at,
                    (int)(an - at < 160 ? an - at + before : before + 160), a + at - before,
                    (int)(bn - at < 160 ? bn - at + before : before + 160), b + at - before);
        }
    }
    return same;
}

/* The publication after an edit, all its pages composed, compared with a new session's, and what
 * it showed before that with what those pages show then. What a build that goes on from the last
 * one refuses, as a verified one does what it finds wrong, a later build composes whole and takes:
 * the edit's own must have been taken too. With `typing`, a letter is typed at one of the carets
 * then, an edit of its own. */
static void edit_compared(subject *t, uint64_t typing, tally *done, const char **why)
{
    const bool edited = subject_ready(t);
    bool whole = subject_fell_back(t);
    static view_shown seen, all;
    view_read(t, &seen);
    subject_complete(t);
    bool stands = true;
    if (seen.pending)
    {
        ++done->in_view;
        view_read(t, &all);
        stands = !all.pages || view_stands(&seen, &all);
        litryn_vector_destroy(&all.output);
    }
    litryn_vector_destroy(&seen.output);
    whole = whole || subject_fell_back(t);
    if (whole)
    {
        *why = "a build going on from the last one failed and was composed whole";
        return;
    }
    if (!edited && subject_ready(t))
    {
        *why = "only a build after the edit's own takes it";
        return;
    }
    if (!stands)
    {
        *why = "a page in view is painted otherwise once every page is composed";
        return;
    }
    if (!equals_cold(t->s, &t->report, &t->now, t->trusts, &t->sequence, typing, done, why))
    {
        return;
    }
    text typed = {0};
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &typed.length);
    if (typed.length != t->now.length || memcmp(bytes, t->now.bytes, typed.length))
    {
        typed.bytes = malloc(typed.length + 1);
        CHECK(typed.bytes);
        memcpy(typed.bytes, bytes, typed.length);
        typed.bytes[typed.length] = '\0';
        text_push(t->undo, &t->undos, t->now);
        texts_free(t->redo, &t->redos);
        t->now = typed;
        if (t->trusts)
        {
            session_trusts(t->s, &t->sequence);
        }
    }
}

/* The documents a run makes: of anything; with a footnote in every paragraph and nothing but
 * paragraphs about them, where the edits are to their words and nearly every build goes on from
 * the last; with objects their text goes around, which the edits move; of lists and blocks inside
 * one another, which the edits split, join, make and take away; with calls in error, which the
 * edits put and make right; with calls of the document's own commands, which the edits put and
 * change, and what they read, most of them trusted; or of several texts, whose pages, frames and
 * headers the edits change too; or of anything in EB Garamond, which draws the ffi of "office",
 * the ff of "waffle" and the fi of "field" as one glyph; or with more of the settings of a text,
 * its pages and the document, which the edits change, write twice and take out; or with objects at
 * their columns' tops and feet, whose size, edge and place the edits change; or with pictures and
 * uses of an artwork that holds text, in lines, off them and in figures, which the edits put,
 * change and take away; or made from styles of its own, which the edits change; or of paragraphs
 * with forced line breaks and tabs, which the edits put and take out; or of long ones with many
 * marked words; or with code between them and in them, which the edits change, open and close; or
 * with drawings in the text and on a page, whose boxes, lines and words the edits change. */
typedef enum document_kind
{
    DOCUMENT_ANY,
    DOCUMENT_NOTED,
    DOCUMENT_WRAPPED,
    DOCUMENT_SCOPED,
    DOCUMENT_PROBLEMS,
    DOCUMENT_CALLS,
    DOCUMENT_LIGATURES,
    DOCUMENT_TEXTS,
    DOCUMENT_SETTINGS,
    DOCUMENT_EDGED,
    DOCUMENT_PICTURED,
    DOCUMENT_STYLED,
    DOCUMENT_TABLED,
    DOCUMENT_LINED,
    DOCUMENT_MARKED,
    DOCUMENT_CODED,
    DOCUMENT_DRAWN,
    DOCUMENT_KINDS
} document_kind;

static const char *const document_names[DOCUMENT_KINDS] = {
    "",           " noted", " wrapped",  " scoped", " problems", " calls",
    " ligatures", " texts", " settings", " edged",  " pictured", " styled",
    " tabled",    " lined", " marked",   " coded",  " drawn"};

/* What a run did up to a failure that only the edits before the last one show: the text each edit
 * left, or each key of one, the first the one that was opened, and how each was made
 * (steps_replayed). */
typedef struct run_steps
{
    bool kept;                 /* Else nothing is added. */
    litryn_vector texts, hows; /* text; char[4]. */
} run_steps;

static void steps_add(run_steps *steps, const text *t, const char how[4])
{
    if (!steps->kept)
    {
        return;
    }
    const text copy = text_copy(t);
    CHECK(litryn_vector_append(&steps->texts, &copy, 1) == LITRYN_OK &&
          litryn_vector_append(&steps->hows, how, 1) == LITRYN_OK);
}

/* From `first`, the text that was opened; only what is to be kept is noted. */
static void steps_begin(run_steps *steps, const text *first)
{
    *steps = (run_steps){.kept = getenv("LITRYN_RANDOM_KEEP") != NULL};
    CHECK(litryn_vector_init(&steps->texts, litryn_allocator_system(), sizeof(text),
                             _Alignof(text)) == LITRYN_OK &&
          litryn_vector_init(&steps->hows, litryn_allocator_system(), 4, 1) == LITRYN_OK);
    steps_add(steps, first, "all");
}

static void steps_free(run_steps *steps)
{
    text *texts = steps->texts.data;
    for (size_t i = 0; i < steps->texts.length; ++i)
    {
        text_free(&texts[i]);
    }
    litryn_vector_destroy(&steps->texts);
    litryn_vector_destroy(&steps->hows);
}

static void steps_keep(const run_steps *steps, const char *directory, uint64_t seed)
{
    const text *const texts = steps->texts.data;
    const char (*const hows)[4] = steps->hows.data;
    fprintf(stderr, "  --steps\n");
    for (size_t i = 0; i < steps->texts.length; ++i)
    {
        char name[16];
        (void)snprintf(name, sizeof(name), "step-%.3s", hows[i]);
        keep_text(directory, seed, i, name, &texts[i]);
    }
}

/* The same, its text typed a character at a time where it has a pace: faster than pages are made,
 * so that few keys have a publication of their own, drawn by it. `view` is how the pages in view
 * are (steps_replayed), for the keys but the last, which `steps` gets. */
static bool subject_type(subject *t, const edit *e, bool published, char view, run_steps *steps,
                         const char **why)
{
    double ms;
    if (!e->pace)
    {
        return subject_edit(t, e, published, &ms, why);
    }
    static edit key;
    random_state r = {e->pace};
    const change all = e->changes[0];
    size_t at = all.from;
    size_t to = all.to;
    for (size_t done = 0; done < all.length;)
    {
        size_t end = done + 1;
        while (end < all.length && ((unsigned char)all.insert[end] & 0xc0u) == 0x80u)
        {
            ++end;
        }
        key.kind = e->kind;
        one_change(&key, at, to);
        key.changes[0].insert = all.insert + done;
        key.changes[0].length = end - done;
        const bool last = end == all.length;
        const bool own = last ? published : !random_below(&r, 8);
        if (!subject_edit(t, &key, own, &ms, why))
        {
            return false;
        }
        if (!last)
        {
            steps_add(steps, &t->now, (const char[4]){view, 'w', own ? 'n' : 'k'});
        }
        at += end - done;
        to = at;
        done = end;
    }
    return true;
}

/* `edits` random edits of the document of `kind` that `seed` makes, or of one of the files of a
 * book of it, compared with a new session. */
static bool check_seed(uint64_t seed, size_t edits, document_kind kind, bool book)
{
    static const edit_set sets[DOCUMENT_KINDS] = {
        EDITS_ANY,    EDITS_LOCAL, EDITS_WRAPPED,  EDITS_SCOPED, EDITS_PROBLEMS, EDITS_CALLS,
        EDITS_ANY,    EDITS_TEXTS, EDITS_SETTINGS, EDITS_EDGED,  EDITS_PICTURED, EDITS_STYLED,
        EDITS_TABLED, EDITS_LINED, EDITS_MARKED,   EDITS_CODED,  EDITS_DRAWN};
    const edit_set set = sets[kind];
    const bool scoped = kind == DOCUMENT_SCOPED;
    random_state r = {seed ^ 0x5bd1e995u};
    /* One draw to a statement: within one, each compiler orders them its own way and would make
     * another document of the seed. */
    document_shape shape = {0};
    static const note_use noted[] = {NOTES_NONE, NOTES_NONE, NOTES_SOME, NOTES_ENDS};
    shape.notes = noted[random_below(&r, sizeof(noted) / sizeof(noted[0]))];
    shape.structure = random_below(&r, 3) != 0;
    shape.contents = !random_below(&r, 4);
    shape.columns = 1 + (unsigned)random_below(&r, 3) / 2;
    if (kind == DOCUMENT_NOTED)
    {
        shape = (document_shape){.notes = NOTES_EVERYWHERE, .columns = shape.columns};
    }
    if (kind == DOCUMENT_EDGED)
    {
        /* A note or the contents' lines at times. */
        shape.notes = random_below(&r, 12) ? NOTES_NONE : NOTES_SOME;
        shape.edges = true;
    }
    shape.objects = kind == DOCUMENT_WRAPPED;
    shape.pictures = kind == DOCUMENT_PICTURED;
    shape.problems = kind == DOCUMENT_PROBLEMS;
    shape.calls = kind == DOCUMENT_CALLS || (kind == DOCUMENT_MARKED && seed % 4 == 3);
    shape.noting = shape.calls && !random_below(&r, 4);
    const bool trusts = shape.calls && random_below(&r, 4);
    shape.ligatures = kind == DOCUMENT_LIGATURES;
    shape.scoped = scoped;
    shape.around = scoped ? (unsigned)random_below(&r, sizeof(arounds) / sizeof(arounds[0])) : 0;
    /* A block of the scoped text holds several paragraphs, and a table many. */
    const size_t part = scoped ? 4 : kind == DOCUMENT_TABLED ? 3 : 1;
    const size_t middle = random_below(&r, 60 / part);
    const size_t before_it = 4 + random_below(&r, 30 / part);
    const size_t after_it = 2 + random_below(&r, 20 / part);
    shape.texts = kind == DOCUMENT_TEXTS;
    shape.settings = kind == DOCUMENT_SETTINGS;
    shape.styles = kind == DOCUMENT_STYLED;
    shape.tables = kind == DOCUMENT_TABLED;
    shape.lined = kind == DOCUMENT_LINED;
    shape.marked = kind == DOCUMENT_MARKED;
    shape.coded = kind == DOCUMENT_CODED;
    shape.drawings = kind == DOCUMENT_DRAWN;
    shape.paged = seed % 4 == 2;
    shape.plates = seed % 4 == 1 && !shape.around;
    text source = shape.texts ? document_of_texts(seed, &shape)
                              : document_make(seed, &shape, before_it, middle, after_it);
    if (book)
    {
        text whole = source;
        source = book_cut(&whole, &r);
        text_free(&whole);
    }
    static subject t;
    const char *asked = getenv("LITRYN_RANDOM_VERIFY");
    /* A book of any documents too: what stands in its other files must not move with an edit. */
    const bool verified =
        asked ? *asked != '0'
              : kind == DOCUMENT_NOTED || (book && kind == DOCUMENT_ANY) || seed % 4 == 3;
    subject_open(&t, &source, verified, trusts);
    text_free(&source);
    /* A document neither session sets would agree with anything. */
    if (!subject_ready(&t) || !lines_stand("the document", t.s, &t.report))
    {
        fprintf(stderr, "FAIL seed %llu%s: %s: phase %d status %d\n", (unsigned long long)seed,
                document_names[kind],
                subject_ready(&t) ? "its lines stand wrong" : "the document does not open",
                (int)t.report.phase, (int)t.report.status);
        const char *directory = getenv("LITRYN_RANDOM_KEEP");
        if (directory)
        {
            keep_text(directory, seed, 0, "opened", &t.now);
            beside_keep(directory, seed);
        }
        subject_close(&t);
        beside_clear();
        return false;
    }
    tally done = {0};
    static edit e;
    e.calls = shape.calls || shape.problems;
    e.paged = shape.paged;
    const char *why = NULL;
    size_t k = 0;
    run_steps steps;
    steps_begin(&steps, &t.now);
    for (; k < edits && !why; ++k)
    {
        bool at_end = false;
        edit_draw(&e, &r, &t, set, &at_end);
        /* Mostly as the editor publishes, two pages exact and then the rest; some edits leave the
         * rest to a later one, as keys typed faster than the pages are completed do. */
        const bool view = random_below(&r, 4) != 0;
        view_set(&t, view, at_end);
        const char shown = !view ? 'a' : at_end ? 'e' : 's';
        /* Half of what is put in is typed, and some edits have no publication of their own either.
         * A drawing half written leaves little of the last one to go on from: a box of it is typed,
         * not all of it. */
        const size_t most = e.kind == EDIT_DRAWING ? 100 : 400;
        const bool typed = e.count == 1 && e.changes[0].length > 1 && e.changes[0].length <= most &&
                           (e.kind == EDIT_END || random_below(&r, 2));
        e.pace = typed ? random_next(&r) | 1u : 0;
        const bool published = k + 1 == edits || random_below(&r, 6);
        text before = text_copy(&t.now);
        /* One that sets nothing is always compared: a new session refuses it too. */
        const bool compared = subject_type(&t, &e, published, shown, &steps, &why) && published &&
                              (k + 1 == edits || random_below(&r, 3) || !subject_ready(&t));
        const uint64_t typing = random_below(&r, 2) ? random_next(&r) : 0;
        const char how[4] = {shown,
                             (char)(e.kind == EDIT_UNDO   ? 'u'
                                    : e.kind == EDIT_REDO ? 'r'
                                                          : 'w'),
                             (char)(!published ? 'k'
                                    : compared ? 'c'
                                               : 'n'),
                             0};
        steps_add(&steps, &t.now, how);
        const size_t length = t.now.length;
        if (compared)
        {
            edit_compared(&t, typing, &done, &why);
        }
        if (t.now.length != length)
        {
            steps_add(&steps, &t.now, "awk");
        }
        if (why)
        {
            /* Whether the last edit alone shows it, on a session opened at the text before it. */
            const char *alone = NULL;
            static subject again;
            run_steps keys;
            subject_open(&again, &before, verified, trusts);
            steps_begin(&keys, &before);
            const bool made = e.count && subject_type(&again, &e, true, shown, &keys, &alone);
            steps_add(&keys, &again.now, (const char[4]){shown, 'w', 'c'});
            if (made)
            {
                edit_compared(&again, typing, &done, &alone);
            }
            subject_close(&again);
            fprintf(stderr, "FAIL seed %llu%s%s edit %zu (%s%s): %s; %s\n",
                    (unsigned long long)seed, document_names[kind], book ? " book" : "", k,
                    kind_names[e.kind], e.pace ? ", typed" : "", why,
                    alone ? "this edit alone shows it" : "only after the edits before it");
            for (size_t i = 0; i < e.count && i < 3; ++i)
            {
                fprintf(stderr, "  bytes %zu to %zu become \"%.*s\"\n", e.changes[i].from,
                        e.changes[i].to, (int)e.changes[i].length, e.changes[i].insert);
            }
            const char *directory = getenv("LITRYN_RANDOM_KEEP");
            if (directory)
            {
                keep_text(directory, seed, k, "before", &before);
                keep_text(directory, seed, k, "after", &t.now);
                beside_keep(directory, seed);
                if (!alone || e.pace)
                {
                    steps_keep(alone ? &keys : &steps, directory, seed);
                }
            }
            steps_free(&keys);
        }
        text_free(&before);
    }
    steps_free(&steps);
    subject_close(&t);
    beside_clear();
    if (!why)
    {
        printf(
            "PASS seed %llu%s%s: %zu edits, %zu publications a new session's (%zu PDFs, %zu shown "
            "with pages pending), ",
            (unsigned long long)seed, document_names[kind], book ? " book" : "", k, done.compared,
            done.written, done.in_view);
        refusals_print(&done);
    }
    return !why;
}

/* The same `edits` local edits in documents whose middles hold 0 blocks, `middle` and three times
 * that: a line for each, the milliseconds and the capacity passes at each length.
 * An edit is made in the shortest text and carried to the others by its distance from the nearer
 * end, where all three are the same. */
static bool cost_seed(uint64_t seed, size_t edits, size_t middle, const document_shape *shape)
{
    static subject t[SIZES];
    random_state r = {seed ^ 0x5bd1e995u};
    for (size_t i = 0; i < SIZES; ++i)
    {
        text source = document_make(seed, shape, 90, (size_t[]){150, middle, middle * 3}[i], 60);
        subject_open(&t[i], &source, false, false);
        text_free(&source);
        CHECK(t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
        printf("%s%zu", i ? " " : "pages ", view.pages);
    }
    printf("\n");
    static edit e;
    static edit carried;
    for (size_t k = 0; k < edits; ++k)
    {
        bool at_end = false;
        do
        {
            edit_draw(&e, &r, &t[0], EDITS_LOCAL, &at_end);
        } while (e.kind == EDIT_END); /* It costs what it types. */
        const size_t shortest = t[0].now.length;
        printf("edit %zu %s %s", k, kind_names[e.kind], at_end ? "end" : "start");
        for (size_t i = 0; i < SIZES; ++i)
        {
            carried = e;
            for (size_t c = 0; c < e.count; ++c)
            {
                const size_t moved =
                    at_end ? t[i].now.length - (i ? shortest : t[i].now.length) : 0;
                carried.changes[c].from += moved;
                carried.changes[c].to += moved;
                carried.changes[c].insert = e.inserted;
            }
            view_set(&t[i], true, at_end);
            double ms;
            const char *why = NULL;
            const bool made = subject_edit(&t[i], &carried, true, &ms, &why);
            if (!made)
            {
                fprintf(stderr, "\nseed %llu edit %zu: %s\n", (unsigned long long)seed, k, why);
            }
            CHECK(made && t[i].report.phase == LITRYN_LIVE_READY);
            printf(" | %.2f %zu", ms, t[i].report.flow_passes);
        }
        printf("\n");
        fflush(stdout);
    }
    for (size_t i = 0; i < SIZES; ++i)
    {
        subject_close(&t[i]);
    }
    return true;
}

/* A publication compared with a new session's of a text one letter apart: must be found to differ.
 */
static bool difference_found(void)
{
    const document_shape shape = {.notes = true, .columns = 1};
    text source = document_make(1, &shape, 12, 0, 4);
    static subject t;
    subject_open(&t, &source, false, false);
    tally done = {0};
    const char *why = NULL;
    CHECK(equals_cold(t.s, &t.report, &source, false, NULL, 0, &done, &why) && done.compared == 1 &&
          done.written == 1);
    const size_t at = find_from(&source, 0, source.length, "The last words.");
    CHECK(at != SIZE_MAX);
    source.bytes[at + 4] = 'm';
    CHECK(!equals_cold(t.s, &t.report, &source, false, NULL, 0, &done, &why) && done.compared == 2);
    text_free(&source);
    subject_close(&t);
    printf("PASS a difference of one letter is found: %s\n", why);
    return true;
}

/* Lines with nothing typed in them but a number smaller or larger than their text is to be: planned
 * as high as they are measured, which the self-check asks of every line. */
static bool empty_lines_are_planned_as_measured(void)
{
    static const char *const numbers[] = {"0.3em", "0.9em", "1em", "2em"};
    for (size_t i = 0; i < sizeof(numbers) / sizeof(*numbers); ++i)
    {
        char bytes[256];
        const text source = {
            .bytes = bytes,
            .length = (size_t)snprintf(bytes, sizeof(bytes),
                                       "\\style(number, font-size: %s)\n"
                                       "\\style(for: \\heading, numbering: \"{n}.\", "
                                       "label-style: number)\n"
                                       "\\paginate(){\n\\heading(){}\n\n\\heading(){Text}\n}\n",
                                       numbers[i])};
        CHECK(source.length < sizeof(bytes));
        static subject t;
        subject_open(&t, &source, true, false);
        const bool opened = subject_ready(&t);
        subject_close(&t);
        if (!opened)
        {
            printf("a number of %s before no text is not planned as it is measured\n", numbers[i]);
            return false;
        }
    }
    puts("PASS an empty line is planned as high as it is measured");
    return true;
}

/* Pages written behind an empty paragraph and a heading, empty and with text, each at a page's foot
 * and kept with the paragraph behind the page: they stand where they are to. */
static bool pages_behind_empty_stand(void)
{
    static const char *const before[] = {"\\heading(level: 2){Head}", "\\heading(level: 2){}",
                                         "\\block{}"};
    for (size_t i = 0; i < sizeof(before) / sizeof(*before); ++i)
    {
        /* Up to more lines than its first page holds, and more behind the page. */
        for (size_t lines = 10; lines < 18; ++lines)
        {
            char bytes[1024];
            size_t length =
                (size_t)snprintf(bytes, sizeof(bytes), "%s",
                                 "\\paginate(text, width: 5in, height: 5in, margin: 0.5in){\n");
            for (size_t k = 0; k < lines + 24; ++k)
            {
                length +=
                    k == lines
                        ? (size_t)snprintf(bytes + length, sizeof(bytes) - length,
                                           "%s\n\\page(p1, size: a5)\n\nAfter p1 of it.\n\n",
                                           before[i])
                        : (size_t)snprintf(bytes + length, sizeof(bytes) - length, "Line.\n\n");
            }
            length += (size_t)snprintf(bytes + length, sizeof(bytes) - length, "}\n");
            CHECK(length < sizeof(bytes));
            const text source = {.bytes = bytes, .length = length};
            static subject t;
            subject_open(&t, &source, false, false);
            CHECK(subject_ready(&t) && lines_stand(before[i], t.s, &t.report));
            subject_close(&t);
        }
    }
    puts("PASS a page behind an empty paragraph stands where it is to");
    return true;
}

/* The one change that makes `next` of `now`, whole characters. */
static void change_between(edit *e, const text *now, const text *next)
{
    size_t from = 0;
    size_t tail = 0;
    const size_t least = now->length < next->length ? now->length : next->length;
    while (from < least && now->bytes[from] == next->bytes[from])
    {
        ++from;
    }
    while (tail < least - from &&
           now->bytes[now->length - 1 - tail] == next->bytes[next->length - 1 - tail])
    {
        ++tail;
    }
    /* Whole characters. */
    while (from && ((now->bytes[from] & 0xc0) == 0x80 || (next->bytes[from] & 0xc0) == 0x80))
    {
        --from;
    }
    while (tail && (now->bytes[now->length - tail] & 0xc0) == 0x80)
    {
        --tail;
    }
    const size_t length = next->length - tail - from;
    CHECK(length < INSERT_CAP);
    memcpy(e->inserted, next->bytes + from, length);
    e->inserted[length] = '\0';
    one_change(e, from, now->length - tail);
}

/* Whether each of the texts is after its edit what a new session makes of it, and its lines stand
 * where they are to; its Lua trusted where it declares a command. */
static bool edits_stand(const char *const (*all)[2], size_t count, bool verify)
{
    for (size_t i = 0; i < count; ++i)
    {
        char bytes[2][4096];
        text of[2];
        for (size_t k = 0; k < 2; ++k)
        {
            of[k] = (text){.bytes = bytes[k],
                           .length = (size_t)snprintf(bytes[k], sizeof(bytes[k]), "%s", all[i][k])};
            CHECK(of[k].length < sizeof(bytes[k]));
        }
        static subject t;
        static edit e;
        subject_open(&t, &of[0], verify, strstr(bytes[0], "\\command(") != NULL);
        CHECK(subject_ready(&t));
        change_between(&e, &of[0], &of[1]);
        double ms;
        tally done = {0};
        const char *why = "its lines stand wrong";
        const bool same = lines_stand("before", t.s, &t.report) &&
                          subject_edit(&t, &e, true, &ms, &why) &&
                          equals_cold(t.s, &t.report, &t.now, t.trusts, NULL, 0, &done, &why);
        subject_close(&t);
        if (!same)
        {
            printf("%s, then %s: %s\n", all[i][0], all[i][1], why);
            return false;
        }
    }
    return true;
}

/* Problems an edit elsewhere leaves are told as a new session tells them. */
static bool problems_stand(void)
{
    static const char *const all[][2] = {
        /* In what ends in a gap, a note or the text itself, words written behind it: the unknown
         * command is where it was, shown as before. */
        {"\\paginate(){\\footnote{\\unknown{}\n\n} word}\n",
         "\\paginate(){\\footnote{\\unknown{}\n\n} word and more}\n"},
        {"\\paginate(){\\endnote{\\unknown{}\n\n} word}\n",
         "\\paginate(){\\endnote{\\unknown{}\n\n} word and more}\n"},
        {"\\paginate(){\\unknown{}\n\nword}\n", "\\paginate(){\\unknown{}\n\nword and more}\n"},
        /* A row becomes a call to no command, which no table can hold. */
        {"\\paginate(){\\table{\\row{Water}\nharbour", "\\paginate(){\\table{\\rowharbour"},
        {"\\paginate(){{{}}\\table{\\row{Water}\nharbour", "\\paginate(){{{}}\\table{\\rowharbour"},
    };
    if (!edits_stand(all, sizeof(all) / sizeof(*all), false))
    {
        return false;
    }
    puts("PASS a problem is told alike after an edit elsewhere");
    return true;
}

/* All that what a list, a table or a block is called with says is told to everything it holds, also
 * where more than one of it changes and nothing held does. */
static bool calls_tell_all(void)
{
    static const char *const all[][2] = {
        {"\\paginate(a){\\list(kind: numbered, start: 4, marker-gap: 9pt){"
         "\\item{One}\\item{Two}\\item{Three}}}\n",
         "\\paginate(a){\\list(kind: numbered, start: 3, marker-gap: 0pt){"
         "\\item{One}\\item{Two}\\item{Three}}}\n"},
        {"\\paginate(a){\\table(column-widths: [1in, 2in], column-align: [start, end]){"
         "\\row{\\cell{a}\\cell{b}}\\row{\\cell{c}\\cell{d}}\\row{\\cell{e}\\cell{f}}}}\n",
         "\\paginate(a){\\table(column-widths: [1in, 1in], column-align: [end, end]){"
         "\\row{\\cell{a}\\cell{b}}\\row{\\cell{c}\\cell{d}}\\row{\\cell{e}\\cell{f}}}}\n"},
        {"\\paginate(a){\\block(start-indent: 9pt, space-after: 4pt){One\n\nTwo\n\nThree}}\n",
         "\\paginate(a){\\block(start-indent: 4pt, space-after: 9pt){One\n\nTwo\n\nThree}}\n"},
    };
    if (!edits_stand(all, sizeof(all) / sizeof(*all), false))
    {
        return false;
    }
    puts("PASS what a list, a table or a block is called with is told to all it holds");
    return true;
}

/* A note in text that a command shows twice has a mark and a body in each showing, which follow one
 * another with no other note between them. */
static bool notes_stand_twice(void)
{
#define TWICE(words) \
    "\\command(twice, takes: blocks, returns: blocks){ return doc.content{doc.forward(body), " \
    "doc.forward(body)} }\n\\paginate(a){\\twice{" words "}}\n"
    static const char *const all[][2] = {
        {TWICE("The water."), TWICE("The\\footnote{Of the mill.} water.")},
        {TWICE("The\\footnote{Of the mill.} water."), TWICE("The\\footnote{Of a mill.} water.")},
        {TWICE("The\\footnote{Of the mill.} water."),
         TWICE("The\\footnote{Of the mill.} water\\footnote{Cold.}.")},
    };
#undef TWICE
    for (int verify = 0; verify < 2; ++verify)
    {
        if (!edits_stand(all, sizeof(all) / sizeof(*all), verify != 0))
        {
            return false;
        }
    }
    puts("PASS a note in text shown twice has a mark and a body in each");
    return true;
}

/* Of two markers on one line, an edit of the inner one moves the outer one as in a new session:
 * its number grows from 9 to 10, so that it stands over the outer one now or further over it, and
 * the gap of either list changes; in a text and in a note. */
static bool markers_stand_apart(void)
{
#define INNER(start, gap) \
    "\\list(kind: numbered, numbering: \"{n}.1\", start: " start ", marker-gap: " gap \
    "){\\item{One}\\item{Two}}"
#define TEXT(outer, inner) \
    "\\paginate(a, margin: 1in){Words\n\n\\list(kind: numbered, numbering: \"{n}\", " \
    "marker-gap: " outer "){\\item{" inner "}\\item{Next}}}\n"
#define NOTE(inner) "\\paginate(a, margin: 1in){Words\\footnote{" inner "}}\n"
    static const char *const all[][2] = {
        {TEXT("8pt", INNER("9", "9pt")), TEXT("8pt", INNER("10", "9pt"))},
        {TEXT("3pt", INNER("9", "9pt")), TEXT("3pt", INNER("10", "9pt"))},
        {TEXT("3pt", INNER("10", "9pt")), TEXT("3pt", INNER("10", "14pt"))},
        {TEXT("3pt", INNER("10", "9pt")), TEXT("5pt", INNER("10", "9pt"))},
        {TEXT("3pt", INNER("10", "9pt")), TEXT("3pt", INNER("9", "0pt"))},
        {NOTE(INNER("9", "9pt")), NOTE(INNER("1000", "9pt"))},
    };
#undef INNER
#undef TEXT
#undef NOTE
    for (int verify = 0; verify < 2; ++verify)
    {
        if (!edits_stand(all, sizeof(all) / sizeof(*all), verify != 0))
        {
            return false;
        }
    }
    puts("PASS markers of one line stand apart after an edit of either");
    return true;
}

/* A caption so long that it is parted, written to `to`; its length. */
static size_t parted_caption(char *to, size_t capacity)
{
    size_t length = (size_t)snprintf(to, capacity, "\\caption{");
    for (size_t k = 0; k < 100; ++k)
    {
        CHECK(length < capacity);
        length += (size_t)snprintf(to + length, capacity - length, "\\strong{m%zu,} w%zu, ", k, k);
    }
    CHECK(length < capacity);
    length += (size_t)snprintf(to + length, capacity - length, "end.}");
    CHECK(length < capacity);
    return length;
}

/* The picture of a figure whose caption is written first, and so long that it is parted: the object
 * is made behind its parts, from what the figure found before them, as large as the picture is
 * after an edit of it, or of what its words are made from. */
static bool pictures_stand_below(void)
{
#define DRAWING(options, words) \
    "\\group(arrange: column, gap: 3mm){\\frame(a){Save}\\frame(b" options "){" words "}}"
#define LABEL(size) "\\style(label, font-size: " size ")\n"
#define COUNTED "\\heading(numbering: \"{n}\", start: 9){One}\n\n"
#define NAMED "\\heading(there, numbering: \"{n}\"){Two}\n\n"

    /* What is declared, what the text begins with, and the picture. */
    static const struct
    {
        const char *declared, *before, *picture;
    } texts[][2] = {
        {{"", "", "\\rectangle(width: 1in, height: 1in)"},
         {"", "", "\\rectangle(width: 1in, height: 2in)"}},
        {{"", "", "\\image(\"images/a.png\", height: 0.5in)"},
         {"", "", "\\image(\"images/a.png\", height: 0.7in)"}},
        {{"", "", DRAWING("", "Some words")}, {"", "", DRAWING("", "Some more words")}},
        {{"", "", ""}, {"", "", "\\rectangle(width: 1in, height: 1in)"}},
        {{"", "", "\\rectangle(width: 1in, height: 1in)"}, {"", "", ""}},
        /* No byte of the figure's is another, but its drawing's words are: larger, or a number. */
        {{LABEL("9pt"), "", DRAWING(", text-style: label", "Some words")},
         {LABEL("12pt"), "", DRAWING(", text-style: label", "Some words")}},
        {{"", NAMED, DRAWING("", "See part \\ref(there)")},
         {"", COUNTED NAMED, DRAWING("", "See part \\ref(there)")}},
    };

#undef NAMED
#undef COUNTED
#undef LABEL
#undef DRAWING

    for (size_t i = 0; i < 2 * sizeof(texts) / sizeof(*texts); ++i)
    {
        static char bytes[2][4096];
        for (size_t k = 0; k < 2; ++k)
        {
            size_t length =
                (size_t)snprintf(bytes[k], sizeof(bytes[k]), "%s\\paginate(){%s\\figure{",
                                 texts[i / 2][k].declared, texts[i / 2][k].before);
            length += parted_caption(bytes[k] + length, sizeof(bytes[k]) - length);
            length += (size_t)snprintf(bytes[k] + length, sizeof(bytes[k]) - length,
                                       "%s}\n\nAfter it.}\n", texts[i / 2][k].picture);
            CHECK(length < sizeof(bytes[k]));
        }
        const char *const edited[][2] = {{bytes[0], bytes[1]}};
        if (!edits_stand(edited, 1, i % 2 != 0))
        {
            return false;
        }
    }
    puts("PASS a picture below its caption is as large as an edit makes it");
    return true;
}

/* A drawing in text is as wide as its frames' text, which only the pages set after the first ones
 * may know: with another drawing before it shown on the first pages alone, a letter in its frame
 * moves it as in a new session. */
static bool drawings_stand_resized(void)
{
    static const char *const steps[][2] = {
        {"", "The wide and wide label"},
        {"\\group(arrange: column, gap: 3mm){\\frame(a){Save}\\frame(b){Some words}}\n\n",
         "The wide and wide label"},
        {"\\group(arrange: column, gap: 3mm){\\frame(a){Save}\\frame(b){Some words}}\n\n",
         "Th wide and wide label"},
    };

    enum
    {
        STEPS = sizeof(steps) / sizeof(*steps)
    };

    static char bytes[STEPS][8192];
    text source[STEPS];
    for (size_t i = 0; i < STEPS; ++i)
    {
        size_t length = (size_t)snprintf(bytes[i], sizeof(bytes[i]), "%s",
                                         "\\paginate(a, size: a5, margin: 0.7in){\n");
        for (size_t k = 0; k < 60; ++k)
        {
            length += (size_t)snprintf(bytes[i] + length, sizeof(bytes[i]) - length,
                                       "%sWords of a paragraph that fill a line of the page and "
                                       "go on to another.\n\n",
                                       k == 2 ? steps[i][0] : "");
        }
        length += (size_t)snprintf(bytes[i] + length, sizeof(bytes[i]) - length,
                                   "\\group(arrange: column, gap: 3mm){\\frame(c, width: 20mm)"
                                   "{Save}\\frame(d){%s}}\n\nLast.\n}\n",
                                   steps[i][1]);
        CHECK(length < sizeof(bytes[i]));
        source[i] = (text){.bytes = bytes[i], .length = length};
    }
    for (int verify = 0; verify < 2; ++verify)
    {
        static subject t;
        static edit e;
        const char *why = NULL;
        subject_open(&t, &source[0], verify != 0, false);
        CHECK(subject_ready(&t));
        for (size_t i = 1; i < STEPS && !why; ++i)
        {
            double ms;
            tally done = {0};
            const bool last = i + 1 == STEPS;
            change_between(&e, &source[i - 1], &source[i]);
            e.kind = EDIT_STYLE;
            e.count = 1;
            view_set(&t, true, last);
            if (subject_edit(&t, &e, true, &ms, &why) && last)
            {
                edit_compared(&t, 0, &done, &why);
            }
        }
        subject_close(&t);
        if (why)
        {
            printf("FAIL a drawing resized: %s\n", why);
            return false;
        }
    }
    puts("PASS a drawing stands by the size its text gives it");
    return true;
}

/* One edit of the text in the file at `path`: bytes [from, to) become `insert`. A failure the
 * random edits found, made small enough to read. */
static bool replay(const char *path, size_t from, size_t to, const char *insert)
{
    static char buffer[TEXT_CAP];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    text source = {.bytes = buffer, .length = fread(buffer, 1, sizeof(buffer) - 1, f)};
    CHECK(!fclose(f) && from <= to && to <= source.length && strlen(insert) < INSERT_CAP);
    buffer[source.length] = '\0';
    static subject t;
    static edit e;
    const char *asked = getenv("LITRYN_RANDOM_VERIFY");
    subject_open(&t, &source, asked && *asked != '0', getenv("LITRYN_RANDOM_TRUST") != NULL);
    if (!subject_ready(&t))
    {
        printf("the document does not open: phase %d status %d, layout phase %zu, flow outcome %u, "
               "story %zu\n",
               (int)t.report.phase, (int)t.report.status, t.report.layout_phase,
               t.report.flow_outcome, t.report.flow_failed);
        subject_close(&t);
        return false;
    }
    strcpy(e.inserted, insert);
    one_change(&e, from, to);
    double ms;
    tally done = {0};
    const char *why = NULL;
    const bool same = subject_edit(&t, &e, true, &ms, &why) &&
                      equals_cold(t.s, &t.report, &t.now, t.trusts, NULL, 0, &done, &why);
    printf("%s\n", same ? "a new session's" : why);
    subject_close(&t);
    return same;
}

/* A run's steps again (steps_keep), from the texts they left: a file's name ends in how it came to
 * be. `a`, `s` or `e`: every page exact, or the first two or the last two and then the rest; `w`,
 * `u` or `r`: what differs from the text before it is written, undone or redone; `c`, `n` or `k`:
 * compared with a new session or not, or not published. The last always is compared. */
static bool steps_replayed(char **paths, size_t count)
{
    static subject t;
    static edit e;
    const char *asked = getenv("LITRYN_RANDOM_VERIFY");
    text now = file_read(paths[0]);
    subject_open(&t, &now, asked && *asked != '0', getenv("LITRYN_RANDOM_TRUST") != NULL);
    const char *why = subject_ready(&t) ? NULL : "the document does not open";
    size_t k = 1;
    for (; k < count && !why; ++k)
    {
        const char *const point = strrchr(paths[k], '.');
        CHECK(point && point - paths[k] > 3);
        const char *const how = point - 3;
        text next = file_read(paths[k]);
        change_between(&e, &now, &next);
        e.kind = how[1] == 'u' ? EDIT_UNDO : how[1] == 'r' ? EDIT_REDO : EDIT_STYLE;
        e.count = e.kind == EDIT_STYLE;
        double ms;
        tally done = {0};
        view_set(&t, how[0] != 'a', how[0] == 'e');
        const bool published = k + 1 == count || how[2] != 'k';
        if (subject_edit(&t, &e, published, &ms, &why))
        {
            CHECK(t.now.length == next.length && !memcmp(t.now.bytes, next.bytes, next.length));
            if (published && (k + 1 == count || how[2] == 'c' || !subject_ready(&t)))
            {
                edit_compared(&t, 0, &done, &why);
            }
        }
        text_free(&now);
        now = next;
    }
    text_free(&now);
    printf("%s%s\n", why ? why : "a new session's", why && k < count ? ", before the last" : "");
    subject_close(&t);
    return !why;
}

/* The faces of every family a text may name. */
static litryn_font_resource *every_family_open(void)
{
    const char *families[64];
    size_t named = 0;
    for (size_t k = 0; k < litryn_font_catalogue_family_count(); ++k)
    {
        const litryn_font_catalogue_family *family = litryn_font_catalogue_family_at(k);
        CHECK(named < sizeof(families) / sizeof(families[0]));
        families[named] = family->name;
        named += family->kind != LITRYN_FONT_CATALOGUE_FALLBACK;
    }
    return session_families_open(families, named);
}

/* Opens each file, its Lua trusted, and says what stands wrong on its pages, or why it is refused.
 * How many do not stand as they should. */
static size_t files_opened(char **paths, size_t count)
{
    static char buffer[TEXT_CAP];
    size_t wrong = 0;
    for (size_t i = 0; i < count; ++i)
    {
        FILE *f = fopen(paths[i], "rb");
        CHECK(f);
        const text source = {.bytes = buffer, .length = fread(buffer, 1, sizeof(buffer) - 1, f)};
        CHECK(!fclose(f));
        static subject t;
        subject_open(&t, &source, false, true);
        tally done = {0};
        if (!subject_ready(&t))
        {
            wrong += !refusal_counted(t.s, &t.report, &done);
            printf("%s: ", paths[i]);
            refusals_print(&done);
        }
        else
        {
            const bool stand = lines_stand(paths[i], t.s, &t.report);
            wrong += !stand;
            printf("%s: %s\n", paths[i], stand ? "stands" : "its lines stand wrong");
        }
        fflush(stdout);
        subject_close(&t);
    }
    return wrong;
}

/* The kind of documents an option names, DOCUMENT_KINDS for none. */
static unsigned kind_named(const char *option)
{
    static const char *const kinds[DOCUMENT_KINDS] = {
        "--seeds",     "--noted", "--wrapped",  "--scoped", "--problems", "--calls",
        "--ligatures", "--texts", "--settings", "--edged",  "--pictured", "--styled",
        "--tabled",    "--lined", "--marked",   "--coded",  "--drawn"};
    unsigned kind = 0;
    while (kind < DOCUMENT_KINDS && strcmp(option, kinds[kind]))
    {
        ++kind;
    }
    return kind;
}

/* No arguments: the fixed seeds of every kind of documents (document_kind); --seeds, --noted,
 * --wrapped, --scoped, --problems, --calls, --ligatures, --texts, --settings, --edged, --pictured,
 * --styled, --tabled, --lined, --marked, --coded, --drawn, one or more: of those kinds.
 * --book: those as a book (book_cut), every kind where none is named.
 * LITRYN_FUZZ_ROUNDS=N makes them N times as many. One of these with FROM COUNT EDITS: those seeds
 * of its documents, going on past a failure. LITRYN_RANDOM_VERIFY=0 or 1: no session, or each,
 * checks its own work as it goes on (else some).
 * --replay FILE FROM TO TEXT: one edit of a file, compared with a new session; its Lua trusted with
 * LITRYN_RANDOM_TRUST set, a book's other files named by LITRYN_RANDOM_BESIDE (beside_read).
 * --steps FILE FILE...: a run's edits again up to the one that failed (steps_replayed).
 * --open FILE...: each file opened, to see how its lines stand.
 * --cost SEED EDITS MIDDLE plain|notes|structure: what the same edits cost at three lengths. */
int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    const bool opens = argc > 2 && !strcmp(argv[1], "--open");
    litryn_font_resource *const faces =
        opens ? every_family_open() : session_families_open(session_usual_families, 2);
    CHECK(faces);
    text maths =
        file_read(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf");
    session_native.math_font =
        (litryn_font_resource){.bytes = (const unsigned char *)maths.bytes, .length = maths.length};
    picture_read();
    beside_read();
    size_t failed = 0;
    if (opens)
    {
        failed = files_opened(argv + 2, (size_t)argc - 2);
    }
    else if (argc > 3 && !strcmp(argv[1], "--steps"))
    {
        failed = !steps_replayed(argv + 2, (size_t)argc - 2);
    }
    else if (argc == 6 && !strcmp(argv[1], "--cost"))
    {
        const document_shape shape = {.notes = strcmp(argv[5], "notes") ? NOTES_NONE : NOTES_SOME,
                                      .structure = !strcmp(argv[5], "structure"),
                                      .columns = 1};
        failed = !cost_seed(strtoull(argv[2], NULL, 10), (size_t)strtoull(argv[3], NULL, 10),
                            (size_t)strtoull(argv[4], NULL, 10), &shape);
    }
    else if (argc == 6 && !strcmp(argv[1], "--replay"))
    {
        failed = !replay(argv[2], (size_t)strtoull(argv[3], NULL, 10),
                         (size_t)strtoull(argv[4], NULL, 10), argv[5]);
    }
    else
    {
        const bool book = argc > 1 && !strcmp(argv[1], "--book");
        argc -= book;
        argv += book;
        const bool given = argc == 5 && kind_named(argv[2]) == DOCUMENT_KINDS;
        bool run[DOCUMENT_KINDS] = {0};
        for (int i = 1; i < (given ? 2 : argc); ++i)
        {
            const unsigned kind = kind_named(argv[i]);
            CHECK(kind < DOCUMENT_KINDS);
            run[kind] = true;
        }
        const char *rounds = getenv("LITRYN_FUZZ_ROUNDS");
        const uint64_t from = given ? strtoull(argv[2], NULL, 10) : 1;
        const uint64_t count =
            given ? strtoull(argv[3], NULL, 10)
                  : (test_size_reduced() ? 2u : 12u) * (rounds ? strtoull(rounds, NULL, 10) : 1u);
        const size_t edits = given ? (size_t)strtoull(argv[4], NULL, 10) : 25;
        CHECK(difference_found() && empty_lines_are_planned_as_measured() &&
              pages_behind_empty_stand() && problems_stand() && calls_tell_all() &&
              notes_stand_twice() && markers_stand_apart() && pictures_stand_below() &&
              drawings_stand_resized());
        size_t documents = 0;
        for (uint64_t seed = from; seed < from + count; ++seed)
        {
            for (unsigned kind = 0; kind < DOCUMENT_KINDS; ++kind)
            {
                if (argc == 1 || run[kind])
                {
                    ++documents;
                    failed += !check_seed(seed, edits, (document_kind)kind, book);
                }
            }
            fflush(stdout);
        }
        printf("%zu of %zu documents failed\n", failed, documents);
    }
    session_families_close(faces);
    litryn_font_opentype_destroy(session_native.fonts);
    text_free(&maths);
    return failed ? 1 : 0;
}
