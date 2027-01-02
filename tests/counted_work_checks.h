#ifndef LITRYN_COUNTED_WORK_CHECKS_H
#define LITRYN_COUNTED_WORK_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits. */

/* Counted work: what each stage of a publication made, copied, compared, encoded and walked for one
 * edit at 17, 103 and 264 pages, with two pages in view and with every page exact. A letter, an
 * Enter and a Backspace near the start of prose
 *   - alone,
 *   - with a blank line after its twentieth paragraph, which has a caret and no text,
 *   - with a note on every third paragraph,
 *   - with a heading every twentieth and a contents before it listing them with their pages (where
 *     a letter in a heading is counted too),
 *   - through a fixed frame per page with the last page's worth left overset,
 *   - with a long table after its eleventh paragraph whose rows each edit moves across frames,
 *   - with a numbered list after every tenth paragraph whose first item is empty (where that item's
 *     style, which sets only its marker, is counted too, the empty item's line floored by its
 *     marker's),
 *   - with an endnote on every third paragraph, whose bodies follow the text,
 *   - whose every paragraph shows one shared value,
 *   - whose every paragraph has a word in a colour, one underlined, and one struck and stroked,
 *   - in two columns a page, those of the last page balanced, two in five of whose paragraphs have
 * a styled first line, a drop cap or lanes (where each edit is inside such a one, which an Enter
 *     splits and a Backspace joins again),
 *   - set as a book is: no hyphen ends a page that is turned, and two in ten of its paragraphs have
 *     letter or word spacing of their own; its \\document writes an option twice,
 *   - a tenth of whose paragraphs is each in a \\block with an option in error (where an Enter is
 *     inside one),
 *   - in EB Garamond, whose letters join (fi, ff, fl, ffi), in words that have them,
 *   - whose every paragraph calls one of ten commands it declares, which shows its body again
 *     (counted near its end too, as the documents named below),
 *   - whose every paragraph has a mistake, a call to no command or an option without a value,
 * in the middle of prose that is
 *   - all the items of one list,
 *   - a list with lists inside its items, one of them half the text,
 *   - all in a \block,
 *   - in the cells of one table, all but its first paragraph,
 * near the start of
 *   - one paragraph of 24, 154 and 395 sentences (where an Enter and a Backspace split it and join
 *     it again, its long tail taking its kept search),
 *   - one paragraph of as many sentences of long and short words drawn at random, whose tolerance
 *     passes die near its start and park the starts before (PARAGRAPH_OPTIMIZATION "Dead starts"),
 *   - one paragraph of as many sentences in EB Garamond, of words whose letters join,
 * near the start of prose in a document of several texts:
 *   - with a header on every page showing its number, a text a page,
 *   - with the headings and the contents of the third in a paginate of its own after the prose,
 * and near the end of prose alone, with the blank line, with notes, with headings and contents (in
 * the same text and apart), with small tables or lists all through it, with endnotes, under
 * headers, in the columns, as the book and in EB Garamond, where a cost that grows with the text
 * before an edit is seen: a letter and an Enter in a last part that begins on a new page and reads
 * the same at every length; and, near the start of prose alone, the letter once more after one was
 * typed into every second paragraph of it (work_worn), where a cost that grows with the places a
 * text was edited in is seen. Near the start of the documents counted near their end too, a changed
 * style that one paragraph wears and an added footnote; and a frame moved to one side on its page,
 * one the text runs through or one on a page after prose, prose with a shared value or prose in
 * columns. Also a Replace All of 200 matches spread
 * through the text, and a reveal of the last paragraph set and, in a document of its own, of a
 * blank line in a run of them before it (a reveal's compared records are the pages whose cells it
 * searched). Glyph geometry's walks never read every line for their change, and never make a walk
 * whole. Each edit and each publication is told to a host that holds the document's problems, which
 * is told only what changed of them. Every stage's counts must be equal at every length but
 * pagination's and the scene's, which may grow by a few records per page added and never with a
 * page's lines, and a reveal's, which halves over the text, its lines, its pages and a page's cells
 * and so may grow by a few records each time the document doubles. tests/counted_work.txt lists
 * today's exceptions, each a stage's counts at the three lengths, which a run may not exceed; a row
 * whose stage now passes, or one a run no longer needs, fails until it is taken out. */
enum
{
    WORK_LENGTHS = 3,
    WORK_DOCUMENTS = 25,
    WORK_DRESSED = 10,  /* Prose in columns, with styled first lines, drop caps and lanes, */
    WORK_LISTED = 11,   /* that is the items of a numbered list, */
    WORK_NESTED = 12,   /* of lists inside another's, */
    WORK_BLOCK = 13,    /* or all in a \\block, */
    WORK_CELLS = 24,    /* or, but the first, in a table's rows of two cells; */
    WORK_HEADERS = 14,  /* under a header on every page, */
    WORK_APART = 15,    /* or listed by a contents in a text of its own; */
    WORK_BOOK = 16,     /* or set as a book is, */
    WORK_FAULTY = 17,   /* or with a mistake in every tenth paragraph, */
    WORK_BLANK = 18,    /* or with a blank line in it, */
    WORK_COLOURED = 19, /* or with words in a colour and with lines in every paragraph. */
    WORK_JOINED = 20,   /* Prose in a face whose letters join, */
    WORK_JOINED_PARAGRAPH = 21, /* and one long paragraph in it. */
    WORK_CALLS = 22,            /* Prose with a declared command's call in every paragraph. */
    WORK_COMMANDS = 10,         /* The commands it declares. */
    WORK_WRONG = 23,            /* Prose with a mistake in every paragraph. */
    WORK_CHAPTER = 40, /* The first's paragraphs from a new page to the next, three pages on. */
    WORK_CLOSING = 60, /* The paragraphs of a text's last part (WORK_LATE), four pages of them. */
    WORK_EDITS = 14,
    WORK_REVEAL = 6,    /* The first of the edits' two reveals, */
    WORK_LAST = 8,      /* and of the two in a last part. */
    WORK_STYLE = 10,    /* The changed style; the added footnote is after it. */
    WORK_FRAME = 12,    /* The moved frame. */
    WORK_WORN = 13,     /* The letter in a text typed in all over. */
    WORK_MATCHES = 200, /* A Replace All's, at every length. */
    WORK_MODES = 2,
    WORK_FIELDS = 5,
    WORK_PAGE_RECORDS = 2,    /* Pagination's per page added: a column and its footnote area. */
    WORK_SCENE_RECORDS = 4,   /* The scene's per page added. */
    WORK_REVEAL_RECORDS = 16, /* A reveal's records each time the pages double. */
    WORK_CHECKED_CELLS = 9200 /* Two pages' editing cells. */
};

static const char *const work_stages[LITRYN_STAGES] = {
    "realization", "view",        "graph",         "projection", "layout-inputs",  "shaping",
    "line-breaks", "composer",    "line-geometry", "pagination", "glyph-geometry", "decorations",
    "display",     "page-pieces", "semantics",     "targets",    "page-moves",     "tables",
    "inspection",  "scene",       "serialization", "html",       "reveal",         "problems"};
static const char *const work_documents[WORK_DOCUMENTS] = {
    "prose",  "notes",      "contents", "overset",          "table",   "paragraph",
    "list",   "long-words", "endnotes", "shared",           "dressed", "listed",
    "nested", "block",      "headers",  "contents-apart",   "book",    "mistakes",
    "blank",  "coloured",   "joined",   "joined-paragraph", "calls",   "wrong",
    "cells"};
static const char *const work_edits[WORK_EDITS] = {
    "letter",       "enter",       "backspace",  "heading", "replace-all", "marker", "reveal",
    "reveal-blank", "late-letter", "late-enter", "style",   "footnote",    "frame",  "worn-letter"};

/* What a document's text is written for: its edits, or one kind of them that needs a text of its
 * own, so that what it adds changes no other edit's counts. */
typedef enum work_text
{
    WORK_TEXT,
    WORK_BLANKS, /* The reveal of a blank line: a run of them before the paragraph revealed. */
    WORK_LATE,   /* The edits near its end: its last part, and its tables all through it. */
    WORK_STYLED, /* The changed style, which its second paragraph wears, and the added footnote. */
    WORK_FRAMED, /* The moved frame: of a page behind the text, where that runs through none. */
    WORK_KINDS
} work_text;

/* The blank lines before the paragraph a reveal finds, some pages of them: a reveal of one is
 * searched for on the pages from the text before them to the text after them. */
enum
{
    WORK_BLANK_LINES = 120
};

/* The paragraph a reveal finds: the story's last, or, that being alone in a \\block, the one before
 * it; with text overset one three quarters in, on a page. */
static size_t work_revealed(size_t document, size_t paragraphs)
{
    return document == 3              ? paragraphs * 3 / 4
           : document == WORK_DRESSED ? paragraphs - 2
                                      : paragraphs - 1;
}

static const char *const work_modes[WORK_MODES] = {"view", "whole"};

/* Whether a document's prose is all in lists, a \\block or a table, and whether it holds other
 * texts too. */
static bool work_enclosed(size_t document)
{
    return (document >= WORK_LISTED && document <= WORK_BLOCK) || document == WORK_CELLS;
}

static bool work_texts(size_t document)
{
    return document == WORK_HEADERS || document == WORK_APART;
}

/* Whether a document is one long paragraph, and whether it is in EB Garamond. */
static bool work_one_paragraph(size_t document)
{
    return document == 5 || document == 7 || document == WORK_JOINED_PARAGRAPH;
}

static bool work_joined(size_t document)
{
    return document == WORK_JOINED || document == WORK_JOINED_PARAGRAPH;
}

/* The tests the counts are taken in: of documents of one text, of those of several, and of the
 * letter in a worn text. */
typedef enum work_kind
{
    WORK_ONE_TEXT,
    WORK_SEVERAL_TEXTS,
    WORK_WORN_TEXT
} work_kind;

static work_kind work_kind_of(size_t document, size_t edit)
{
    return edit == WORK_WORN      ? WORK_WORN_TEXT
           : work_texts(document) ? WORK_SEVERAL_TEXTS
                                  : WORK_ONE_TEXT;
}

/* A test of the counts, or the one of its `parts` that takes every parts-th document from the
 * part-th, so that each is taken once. */
typedef struct work_test
{
    work_kind kind;
    size_t part, parts;
} work_test;

static bool work_takes(const work_test *test, size_t document, size_t edit)
{
    return work_kind_of(document, edit) == test->kind && document % test->parts == test->part - 1;
}

/* Paragraphs giving 17, 103 and 264 pages of prose (a contents' pages come before them); for one
 * long paragraph, its sentences. */
static const size_t work_paragraphs[WORK_DOCUMENTS][WORK_LENGTHS] = {
    {247, 1545, 3955}, {221, 1337, 3423}, {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955},
    {24, 154, 395},    {231, 1445, 3700}, {24, 154, 395},    {221, 1337, 3423}, {247, 1545, 3955},
    {225, 1365, 3515}, {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955},
    {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955},
    {221, 1337, 3423}, {24, 154, 395},    {247, 1545, 3955}, {247, 1545, 3955}, {247, 1545, 3955}};

/* Whether a letter and an Enter near a document's end are counted too, and a changed style and an
 * added footnote near its start: of prose with one thing or another all through it, or in it and
 * round it. */
static bool work_late(size_t document)
{
    return document <= 2 || document == 4 || document == 6 || document == 8 ||
           document == WORK_DRESSED || document == WORK_BOOK || document == WORK_BLANK ||
           document == WORK_JOINED || document == WORK_CALLS || work_texts(document);
}

/* Whether a frame moved on its page is counted: where the text runs through it, and behind prose,
 * one with a shared value all through it and one in columns. */
static bool work_framed(size_t document)
{
    return document == 0 || document == 3 || document == 9 || document == WORK_DRESSED;
}

/* Whether paragraph `p` of the nested lists' text begins an item of the outer one, those after it a
 * list inside it: every tenth, but in the middle half, which is one list. */
static bool work_outer(size_t p, size_t paragraphs)
{
    const size_t tens = paragraphs / 10;
    return p % 10 == 0 && (p / 10 <= tens / 4 || p / 10 > tens - tens / 4);
}

/* Whether the Backspaces join again what the Enters split, rather than two paragraphs. */
static bool work_splits(size_t document)
{
    return work_one_paragraph(document) || document == WORK_DRESSED || document == WORK_CELLS;
}

/* What opens the \\block that paragraph `p` is alone in; NULL for none. */
static const char *work_dress(size_t document, size_t p)
{
    static const char *const dress[10] = {[2] = "\\block(first-line-style: opening){",
                                          [4] = "\\block(drop-cap: 3){",
                                          [6] = "\\block(split: 2, split-gutter: 4mm){",
                                          [8] = "\\block(drop-cap: 3, first-line-style: opening){"};
    static const char *const spaced[10] = {[5] = "\\block(tracking: 0.05em){",
                                           [7] = "\\block(word-spacing: (desired: 105%)){"};
    return document == WORK_DRESSED                 ? dress[p % 10]
           : document == WORK_BOOK                  ? spaced[p % 10]
           : document == WORK_FAULTY && p % 10 == 8 ? "\\block(start-indent: red){"
                                                    : NULL;
}

/* What stands between two items of a list, each on a line of its own, indented as the editor writes
 * them: of the nested lists' text, two of an inner one. */
static const char *work_between_items(size_t document)
{
    return document == WORK_NESTED ? "}\n      \\item{" : "}\n  \\item{";
}

/* What stands before paragraph `p` of a text all in lists, a \\block or a table, and with `p` its
 * number of paragraphs after the last. */
static const char *work_enclosure(size_t document, size_t p, size_t paragraphs)
{
    const bool nested = document == WORK_NESTED;
    if (document == WORK_BLOCK)
    {
        return !p ? "\n\\block(align: start){\n" : p < paragraphs ? "\n" : "}\n";
    }
    if (document == WORK_CELLS)
    {
        return !p                ? "\n"
               : p == paragraphs ? "}\n}\n"
               : p == 1          ? "\n\n\\table{\n  \\row{"
               : p % 2           ? "}\n  \\row{"
                                 : " | ";
    }
    if (p == paragraphs)
    {
        return nested ? "}\n    }\n  }\n}\n" : "}\n}\n";
    }
    if (!p)
    {
        return nested ? "\n\\list{\n  \\item{" : "\n\\list(kind: numbered){\n  \\item{";
    }
    return nested && work_outer(p - 1, paragraphs) ? "\n    \\list{\n      \\item{"
           : nested && work_outer(p, paragraphs)   ? "}\n    }\n  }\n  \\item{"
                                                   : work_between_items(document);
}

/* Plain prose of `paragraphs` paragraphs in a paginate: with `document` 1 a note on every third
 * one, with 2 a heading before every twentieth and a contents with page numbers before them; with 3
 * the prose through one frame per page, a page fewer than it fills; with 4 a table of sixty rows,
 * over pages, after the eleventh paragraph; with 5 one paragraph of that many sentences; with 6 a
 * list of an empty item, whose style sets its marker, and one of text after every tenth paragraph;
 * with 7 one paragraph of that many sentences of forty words drawn from a list of long and short
 * ones; with 8 an endnote on every third paragraph, collected after the last; with 9 a shared value
 * shown at the end of every paragraph; with WORK_DRESSED in two columns, balanced on the last page,
 * some alone in a \\block (work_dress) and each WORK_CHAPTER of them from a new page; with
 * WORK_LISTED and the two after it all in lists or a \\block (work_enclosure); with WORK_HEADERS a
 * header on every page; with WORK_APART the headings and contents of 2, the contents in a paginate
 * after the prose; with WORK_BOOK the settings of a book, one of them twice, and some alone in a
 * \\block with spacing of their own (work_dress); with WORK_FAULTY some alone in a \\block whose
 * indent is no length; with WORK_BLANK a blank line after the twentieth; with WORK_COLOURED words
 * in a colour, underlined, struck and stroked at the end of every paragraph; with WORK_JOINED in EB
 * Garamond, in words whose letters it joins, and with WORK_JOINED_PARAGRAPH one paragraph of that
 * many sentences in it; with WORK_CALLS a call of one of its commands in turn, round words of its
 * own, at the end of every paragraph; with WORK_CELLS all but the first in one table, two a row.
 * For WORK_BLANKS a run of blank lines comes before the paragraph a reveal finds; for WORK_LATE the
 * last WORK_CLOSING paragraphs begin on a new page, counted from there, and 4 has a table of three
 * rows in every twenty paragraphs; for WORK_STYLED the second paragraph is alone in a \\block with
 * a style that nothing else wears; for WORK_FRAMED a page with a frame on it comes after the text,
 * but for that which runs through frames. */
static size_t work_source_with_style(size_t document, size_t paragraphs, work_text text,
                                     const char *margins, const char *style)
{
    const bool blank = text == WORK_BLANKS;
    const bool late = text == WORK_LATE;
    const bool notes = document == 1;
    const bool apart = document == WORK_APART;
    const bool headings = document == 2 || apart;
    const bool overset = document == 3;
    const bool table = document == 4;
    const bool long_words = document == 7;
    const bool sentences = work_one_paragraph(document);
    const bool lists = document == 6;
    const bool endnotes = document == 8;
    const bool shared = document == 9;
    const bool columns = document == WORK_DRESSED;
    const bool enclosed = work_enclosed(document);
    /* About 15 paragraphs fill a page. */
    const size_t frames = paragraphs * 16 / 247;
    size_t n = 0;
    for (size_t c = 0; document == WORK_CALLS && c < WORK_COMMANDS; ++c)
    {
        n +=
            (size_t)snprintf(source + n, CAP - n,
                             "\\command(shown%zu, takes: inline){ return doc.forward(body) }\n", c);
    }
    n += (size_t)snprintf(
        source + n, CAP - n,
        "\\style(basic, font-family:\"%s\",font-size:12pt,language:\"en-us\", "
        "align:justify,hyphenate:true,glyph-scaling:(min:99%%,max:101%%),protrusion:true%s%s)\n"
        "%s%s%s\\document(style: basic%s)\n%s%s",
        work_joined(document) ? session_usual_families[0] : "Tinos",
        document == WORK_BOOK ? ",hyphenate-across:spread" : "", style,
        lists                      ? "\\style(star, marker: \"*\")\n\\style(plus, marker: \"+\")\n"
        : document == WORK_DRESSED ? "\\style(opening, italic: true)\n"
                                   : "",
        shared ? "\\let(edition: \"third edition\")\n" : "",
        text == WORK_STYLED ? "\\style(accent, tracking: 0.0120em)\n" : "",
        margins                    ? margins
        : document == WORK_HEADERS ? ", header: {Page \\page-number}"
        : document == WORK_BOOK    ? ", binding: left, binding: left"
                                   : "",
        overset ? "\\story(text, through: [" : "",
        overset ? "" : "\\paginate(text,margin:(top:0.75in,right:1in,bottom:0.75in,left:1in)");
    n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "%s%s",
                          columns ? ",columns:2,gutter:0.25in,column-balance:true" : "",
                          overset ? "" : "){\n");
    for (size_t f = 0; overset && f < frames && n < CAP; ++f)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sf%zu", f ? ", " : "", f);
    }
    n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "%s%s", overset ? "]){\n" : "",
                          headings && !apart ? "\n\\contents(page-numbers: true)\n" : "");
    litryn_u32 seed = 1;
    const size_t closing = late ? paragraphs - WORK_CLOSING : paragraphs;
    for (size_t at = 0; at < paragraphs && n < CAP; ++at)
    {
        const size_t p = at < closing ? at : at - closing; /* Its number in its part. */
        if (at == closing)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\break(page)\n");
        }
        if (long_words)
        {
            static const char *const words[] = {
                "a",    "at",    "boats",         "early", "gulls", "harbour", "interpretation",
                "nets", "quiet", "responsibility"};
            n += (size_t)snprintf(source + n, CAP - n, "%sSentence %zu. Typography", p ? " " : "\n",
                                  p);
            for (size_t w = 0; w < 40 && n < CAP; ++w)
            {
                seed = seed * 1103515245u + 12345u;
                n += (size_t)snprintf(source + n, CAP - n, " %s", words[(seed >> 16) % 10]);
            }
            n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, ".%s",
                                  p + 1 < paragraphs ? "" : "\n");
            continue;
        }
        if (document == WORK_BLANK && at == 20)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\blankline\n");
        }
        if (table && (late ? p % 20 == 11 : p == 11))
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\table{");
            for (size_t r = 0; r < (late ? 3 : 60) && n < CAP; ++r)
            {
                n += (size_t)snprintf(source + n, CAP - n,
                                      "\\row{Row %zu | Words in a cell | And more words}\n", r);
            }
            n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "}\n");
        }
        if (headings && p % 20 == 0)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\heading(level: 2){Part %zu}\n", p / 20);
        }
        for (size_t b = 0;
             blank && p == work_revealed(document, paragraphs) && b < WORK_BLANK_LINES && n < CAP;
             ++b)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\blankline\n");
        }
        char note[64] = "";
        if ((notes || endnotes) && p % 3 == 0)
        {
            snprintf(note, sizeof(note), "\\%s{A note on paragraph %zu.}",
                     endnotes ? "endnote" : "footnote", p);
        }
        if (document == WORK_DRESSED && p && p % WORK_CHAPTER == 0)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\n\\break(page)\n");
        }
        const char *dress =
            text == WORK_STYLED && at == 1 ? "\\block(style: accent){" : work_dress(document, p);
        char call[64];
        snprintf(call, sizeof(call), " So \\shown%zu{it is said} again.", at % WORK_COMMANDS);
        /* A call of nothing, an option with no value, a family there is not and a character no font
         * holds. */
        static const char *const wrong[] = {
            " So \\nowhere{it is said} again.", " So \\emph(a:){it is said} again.",
            " So \\format(font-family: \"Nowhere\"){it is said} again.",
            " So \xf0\x9f\x98\x80 is said again."};
        const char *words = shared                   ? " This is the \\edition text."
                            : document == WORK_CALLS ? call
                            : document == WORK_WRONG ? wrong[p % (sizeof(wrong) / sizeof(*wrong))]
                            : document == WORK_COLOURED
                                ? " \\color(blue){Blue}, \\underline{underlined}, "
                                  "\\format(strike: red, text-stroke: red){struck}."
                                : "";
        const char *prose =
            work_joined(document)
                ? "The first five offices filled a difficult final page, and a fine fluent finish "
                  "fits the next sentence. An efficient figure reflects every glyph of the "
                  "official font."
                : "A paragraph can choose its lines together so that a short word on one line "
                  "leaves more room for the next sentence. The native engine measures every glyph "
                  "from the supplied font.";
        n += (size_t)snprintf(
            source + n, CAP - n, "%s%s%s %zu.%s Typography begins with words and spaces. %s%s%s%s",
            enclosed         ? work_enclosure(document, p, paragraphs)
            : sentences && p ? " "
                             : "\n",
            dress ? dress : "",
            sentences       ? "Sentence"
            : at >= closing ? "Closing paragraph"
                            : "Paragraph",
            p, note, prose, words, dress ? "}" : "",
            (sentences && p + 1 < paragraphs) || (enclosed && document != WORK_BLOCK) ? "" : "\n");
        if (lists && p % 10 == 0)
        {
            n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0,
                                  "\n\\list{\\item(style: star){}\\item{Item %zu text with "
                                  "words.}}\n",
                                  p);
        }
    }
    n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "%s\n}\n",
                          endnotes   ? "\n\\endnotes\n"
                          : apart    ? "\n}\n\\paginate(listing){\n\\contents(page-numbers: true)"
                          : enclosed ? work_enclosure(document, paragraphs, paragraphs)
                                     : "");
    for (size_t f = 0; overset && f < frames && n < CAP; ++f)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\page(p%zu, width: 8.5in, height: 11in){\\frame(f%zu, x: 1in, y: "
                              "0.75in, width: 6.5in, height: 9.5in)}\n",
                              f, f);
    }
    if (text == WORK_FRAMED && !overset)
    {
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0,
                              "\\page(p0, width: 8.5in, height: 11in){\\frame(f0, x: 1in, y: "
                              "0.75in, width: 6.5in, height: 9.5in){Words in a frame.}}\n");
    }
    return n < CAP ? n : 0;
}

static size_t work_source(size_t document, size_t paragraphs, work_text text, const char *margins)
{
    return work_source_with_style(document, paragraphs, text, margins, "");
}

/* The second split pushes the body onto one more page. Its notes are all deferred
 * on the short attempt, even those whose marks fit. A single projected count must
 * suffice, verified against the same edits with full recomputation. */
static bool split_past_last_body_line(void)
{
    const size_t n = work_source(1, 247, WORK_TEXT, NULL);
    session t[3];
    CHECK(n && open_three(t, source, n, true));
    CHECK(edit_all(t, 3, "2. Typography", "\n\n2. Typography", "split before the last body line"));
    CHECK(t[0].report.flow_speculation == LITRYN_PUBLICATION_SPECULATION_EXACT);
    CHECK(edit_all(t, 3, "5. Typography", "\n\n5. Typography", "carry one more body line"));
    CHECK(t[0].report.flow_speculation == LITRYN_PUBLICATION_SPECULATION_ESTIMATED &&
          t[0].report.flow_speculation_stops == 1 && !t[0].report.flow_passes);
    CHECK(edit_all(t, 3, "8. Typography", "\n\n8. Typography", "split on the longer flow"));
    CHECK(t[0].report.flow_speculation == LITRYN_PUBLICATION_SPECULATION_EXACT);
    CHECK(close_three(t));
    puts("PASS deferred notes do not inflate the projected page count for overset text");
    return true;
}

/* One source edit: `deleted` UTF-16 units before the first `needle` replaced by `insert`. */
static bool work_edit(litryn_editor_session *s, litryn_u64 *revision, litryn_u64 sequence,
                      const char *needle, size_t deleted, const char *insert)
{
    const size_t at = position_of(s, needle);
    CHECK(at != SIZE_MAX && at >= deleted);
    const litryn_editor_source_change change = {at - deleted, at, insert, strlen(insert)};
    const litryn_editor_command command = {.sequence = sequence,
                                           .revision = *revision,
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = &change,
                                           .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    *revision = receipt.update.revision;
    return true;
}

/* A Replace All: one command inserting `insert` before WORK_MATCHES of the occurrences of `needle`
 * spread evenly through the text. */
static bool work_replace_all(litryn_editor_session *s, litryn_u64 *revision, litryn_u64 sequence,
                             const char *needle, const char *insert)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    size_t found = 0;
    for (size_t at = 0; at + n <= length; ++at)
    {
        found += !memcmp(bytes + at, needle, n);
    }
    CHECK(found >= WORK_MATCHES);
    static litryn_editor_source_change changes[WORK_MATCHES];
    size_t count = 0;
    size_t unit = 0; /* Of UTF-16, where the byte at `at` is. */
    for (size_t at = 0, k = 0; at + n <= length && count < WORK_MATCHES; ++at)
    {
        if (!memcmp(bytes + at, needle, n) && k++ == count * found / WORK_MATCHES)
        {
            changes[count++] = (litryn_editor_source_change){unit, unit, insert, strlen(insert)};
        }
        unit += (bytes[at] & 0xc0u) == 0x80u ? 0 : bytes[at] < 0xf0u ? 1 : 2;
    }
    CHECK(count == WORK_MATCHES);
    const litryn_editor_command command = {.sequence = sequence,
                                           .revision = *revision,
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = changes,
                                           .count = count};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    *revision = receipt.update.revision;
    return true;
}

/* A reveal of the paragraph or sentence `word` `paragraph`, far past the edits, or (`blank`) of the
 * middle blank line before it: found on its page when that page is exact, else refused naming it
 * (EDITOR_APP "Protocol"). */
static bool work_reveal(litryn_editor_session *s, litryn_u64 revision, const char *word,
                        size_t paragraph, bool blank)
{
    char needle[48];
    snprintf(needle, sizeof(needle), "%s %zu. ", word, paragraph);
    size_t at = position_of(s, needle);
    CHECK(at != SIZE_MAX);
    /* Each blank line is "\n\\blankline\n" (12 units), the last one's end before the
     * paragraph's "\nParagraph". */
    at = blank ? at - 1 - 12 * (WORK_BLANK_LINES / 2) + 1 : at + 4;
    const litryn_editor_command command = {.revision = revision, .from = at, .to = at};
    litryn_editor_receipt receipt = {0};
    const litryn_result r = litryn_editor_session_reveal(s, &command, &receipt);
    CHECK(r == LITRYN_OK ? receipt.has_selection && !receipt.reveal_page : receipt.reveal_page > 0);
    return true;
}

/* What a session whose work is counted reads as long as it lives. */
typedef struct work_setup
{
    litryn_live_native_policy native;
    litryn_live_policy policy;
    test_allocator_state memory;
} work_setup;

/* A session of a text and its first publication, whose work is added to `work`: with two pages in
 * view (mode 0) or with every page exact. */
static bool work_open_from(work_setup *w, const char *text, size_t length, size_t mode, size_t from,
                           litryn_stage_work *work, litryn_editor_session **s,
                           litryn_live_report *report)
{
    *w = (work_setup){.native = session_native, .policy = session_policy()};
    w->native.reuse_plans = true;
    w->native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    w->native.retention_allocator = test_allocator_filled(false);
    w->native.update_sections = true;
    w->native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    w->native.glyph_runs = true;
    w->native.work = work;
    if (mode == 0)
    {
        w->native.demand.built[0].first = from;
        some_pages(&w->native.demand, from + 2);
    }
    w->policy.native = &w->native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&w->memory), 8, &w->policy,
                                                  text, length, NULL, 0, NULL, s) == LITRYN_OK);
    CHECK(session_trust(*s, 1));
    CHECK(litryn_editor_session_prepare(*s, report) == LITRYN_OK &&
          report->phase == LITRYN_LIVE_READY);
    return true;
}

static bool work_open(work_setup *w, const char *text, size_t length, size_t mode,
                      litryn_stage_work *work, litryn_editor_session **s,
                      litryn_live_report *report)
{
    return work_open_from(w, text, length, mode, 0, work, s, report);
}

/* A host: the text it was last told, and what it holds of the document's problems. */
typedef struct work_host
{
    unsigned char *text;
    size_t length;
    litryn_problems_told told;
} work_host;

static bool work_host_open(work_host *h)
{
    *h = (work_host){0};
    return litryn_problems_told_init(&h->told, litryn_allocator_system()) == LITRYN_OK;
}

static void work_host_close(work_host *h)
{
    free(h->text);
    litryn_problems_told_destroy(&h->told);
}

/* Tells it the session's problems, as the reply to an edit does and that to its publication
 * (write_response): it moves what it holds with what replaced its text. That is ASCII, whose bytes
 * are its units. */
static bool work_tell(work_host *h, litryn_editor_session *s)
{
    size_t length = 0;
    const unsigned char *now = litryn_editor_session_bytes(s, &length);
    const size_t least = length < h->length ? length : h->length;
    size_t start = 0;
    size_t end = 0;
    while (start < least && now[start] == h->text[start])
    {
        ++start;
    }
    while (end < least - start && now[length - 1 - end] == h->text[h->length - 1 - end])
    {
        ++end;
    }
    const litryn_told_span put = {start, h->length - end, length - start - end};
    unsigned char *const text = malloc(length);
    CHECK(text);
    memcpy(text, now, length);
    free(h->text);
    h->text = text;
    h->length = length;
    litryn_problems_told_move(&h->told, &put, &put);
    CHECK(litryn_editor_session_tell_problems(s, &put, &h->told) == LITRYN_OK);
    litryn_problems_told_read(&h->told);
    return true;
}

/* The pages of a session's last publication, each of them exact. */
static size_t work_pages(litryn_editor_session *s)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view edit;
    return litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
                   litryn_native_edit_get(snap.interaction, &edit) == LITRYN_OK
               ? edit.pages
               : 0;
}

/* The header, footer and artwork each have one numbered item. Two
 * widths of the artwork read the same item. Count through sizing retries. */
static bool numbered_margins(size_t length, size_t mode, size_t pages)
{
    size_t n = work_source(WORK_HEADERS, work_paragraphs[WORK_HEADERS][length], WORK_TEXT,
                           ", header: {\\list(kind: numbered){\\item{Top \\page-number}}}, "
                           "footer: {\\list(kind: numbered, start: 7){\\item{Bottom}}}, "
                           "decorations: (first: [\\badge(w: 2in)], rest: [\\badge(w: 2.5in)])");
    static const char badge[] =
        "\n\\artwork(badge, inputs: (w: 3in)){\\frame(box, x: 1in, y: 0.1in, width: w, "
        "height: 0.35in){\\list(kind: numbered, start: 4){\\item{Badge}}}}\n";
    CHECK(n && n <= CAP - sizeof(badge));
    memcpy(source + n, badge, sizeof(badge));
    n += sizeof(badge) - 1;
    work_setup setup;
    litryn_stage_work work = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(work_open(&setup, source, n, mode, &work, &s, &report));
    CHECK(work.graph_entries_numbered == 3 && (!mode || work_pages(s) == pages));
    const size_t initial = work.graph_entries_numbered;
    litryn_u64 revision = report.revision;
    for (litryn_u64 sequence = 1; sequence <= 2; ++sequence)
    {
        work = (litryn_stage_work){0};
        CHECK(work_edit(s, &revision, sequence, "2. Typography", 0, "Z"));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(work.graph_entries_numbered == 0);
    }
    litryn_editor_session_destroy(s);
    printf("Numbered header, footer and artwork, %s at %zu pages, %zu entries numbered at open, "
           "0 for each body letter\n",
           work_modes[mode], pages, initial);
    return true;
}

/* Each edit's counts in one session of a document at one length: a letter typed twice into one
 * paragraph, two Enters and two Backspaces, each second one counted, in the contents' text two
 * letters in a heading, the second counted, outside the long paragraphs two Replace Alls, the
 * second counted, in the lists' text two styles of one empty item, the second counted, then two
 * reveals of the last paragraph (with text overset, of one on a page), the second counted. A text
 * all in lists or a \\block is edited in its middle, and an Enter and a Backspace in a list split
 * and join its items. In the text for WORK_BLANKS only its two reveals of a blank line are counted,
 * in the one for WORK_LATE only two letters and two Enters on the second page of its last part, and
 * in the one for WORK_STYLED two changes of its style and two footnotes, the second of each, and in
 * the one for WORK_FRAMED two moves of its first frame to one side, the second. */
static bool work_session(size_t document, size_t length, size_t mode, work_text text,
                         litryn_stage_work counts[WORK_EDITS], size_t *pages)
{
    const size_t n = work_source(document, work_paragraphs[document][length], text, NULL);
    CHECK(n);
    work_setup setup;
    litryn_stage_work work = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(work_open(&setup, source, n, mode, &work, &s, &report));
    work_host host;
    CHECK(work_host_open(&host) && work_tell(&host, s));
    CHECK(document != WORK_WRONG ||
          litryn_problems_told_count(&host.told) >= work_paragraphs[document][length]);
    *pages = mode == 1 ? work_pages(s) : 0;
    litryn_u64 revision = report.revision;
    litryn_u64 sequence = 1; /* The trust's (work_open_from). */

    /* Each at a number, a paragraph's counted from `middle` on, and the text round it. */
    static const struct
    {
        const char *before;
        size_t number;
        const char *after;
        size_t deleted;
        const char *insert;
    } steps[WORK_EDITS][2] = {
        {{"", 2, ". Typography", 0, "Z"}, {"", 2, ". Typography", 0, "Z"}},
        {{"", 4, ". Typography", 0, "\n\n"}, {"", 8, ". Typography", 0, "\n\n"}},
        {{"Paragraph ", 10, ".", 2, ""}, {"Paragraph ", 12, ".", 2, ""}},
        /* A letter in a heading: one a contents lists, near the start. */
        {{"art ", 1, "}", 0, "Z"}, {"art ", 1, "}", 0, "Z"}},
        {{NULL, 0, NULL, 0, NULL}, {NULL, 0, NULL, 0, NULL}},
        /* An empty item's style near the beginning, which sets only its marker. */
        {{"){}\\item{Item ", 10, " ", 4, "plus"}, {"){}\\item{Item ", 10, " ", 4, "star"}},
        {{NULL, 0, NULL, 0, NULL}, {NULL, 0, NULL, 0, NULL}},
        {{NULL, 0, NULL, 0, NULL}, {NULL, 0, NULL, 0, NULL}},
        /* The last part's "Closing paragraph 19.", ... */
        {{"paragraph ", 19, ". Typography", 0, "Z"}, {"paragraph ", 19, ". Typography", 0, "Z"}},
        {{"paragraph ", 22, ". Typography", 0, "\n\n"},
         {"paragraph ", 25, ". Typography", 0, "\n\n"}},
        /* The style's tracking, a thousandth of an em more. */
        {{"", 0, "em)", 1, "3"}, {"", 0, "em)", 1, "4"}},
        {{" ", 4, ". Typography", 0, "\\footnote{An added note.}"},
         {" ", 8, ". Typography", 0, "\\footnote{An added note.}"}},
        /* The frame's `x`, to 1.1in and to 1.21in. */
        {{"", 1, "in, y: 0.75in", 0, "1."}, {"", 1, "in, y: 0.75in", 0, "2"}},
        {{NULL, 0, NULL, 0, NULL}, {NULL, 0, NULL, 0, NULL}}}; /* work_worn's. */

    const char *item = work_between_items(document);
    const bool enclosed = work_enclosed(document);
    const bool items = document == WORK_LISTED || document == WORK_NESTED;
    const size_t middle = enclosed ? work_paragraphs[document][length] / 2 : 0;

    static const size_t from[WORK_KINDS + 1] = {0,          WORK_REVEAL + 1, WORK_LAST,
                                                WORK_STYLE, WORK_FRAME,      WORK_WORN};
    for (size_t e = from[text]; e < from[text + 1]; ++e)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            /* The edit's own work (its source projection) and its publication's. */
            work = (litryn_stage_work){0};
            if ((e == 3 && document != 2 && document != WORK_APART) || (e == 5 && document != 6))
            {
                break; /* Only the contents' texts have headings, only the list's lists. */
            }
            if (e == 4 && (work_one_paragraph(document) || enclosed))
            {
                break; /* A Replace All's matches lie in many paragraphs, of the text itself. */
            }
            if (e == WORK_REVEAL || e == WORK_REVEAL + 1)
            {
                CHECK(work_reveal(
                    s, revision, work_one_paragraph(document) ? "Sentence" : "Paragraph",
                    work_revealed(document, work_paragraphs[document][length]), e > WORK_REVEAL));
                continue;
            }
            if (e == 4)
            {
                CHECK(work_replace_all(s, &revision, ++sequence, "Typography begins", "Z"));
            }
            else
            {
                const size_t at = work_splits(document) && e == 2 ? 1 : e;
                char needle[48];
                snprintf(needle, sizeof(needle), "%s%zu%s", steps[at][k].before,
                         middle + steps[at][k].number, steps[at][k].after);
                CHECK(work_edit(s, &revision, ++sequence, needle,
                                items && e == 2 ? strlen(item) : steps[e][k].deleted,
                                items && e == 1 ? item : steps[e][k].insert));
            }
            CHECK(work_tell(&host, s));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(work_tell(&host, s));
            /* No edit's own build fails: composing whole then would count as its work. */
            CHECK(report.flow_speculation_failure == LITRYN_OK);
            /* A letter in a text that shows a shared value is composed at the last counts, once,
             * as one in any other text. */
            CHECK(document != 9 || e != 0 ||
                  (report.flow_speculation == LITRYN_PUBLICATION_SPECULATION_EXACT &&
                   !report.flow_passes));
            /* Growing a single-run paragraph must not grow the
             * input to the shaper for a letter among its first words. */
            if (work_one_paragraph(document) && e == 0)
            {
                CHECK(work.shaper_bytes && work.shaper_bytes <= 64);
            }
            /* The prose collector need only visit the changed region. */
            if (document == 0 && e == 0)
            {
                CHECK(work.stage[LITRYN_STAGE_GRAPH].walked <= 311);
            }
            if (document == 1 && e == 0)
            {
                /* A page after the edit can contain both text and
                 * a separate range of note bodies. The same placement
                 * proof must let either scope keep those pages. */
                if (k == 1)
                {
                    const litryn_stage_count glyphs = work.stage[LITRYN_STAGE_GLYPH_GEOMETRY];
                    CHECK(glyphs.made <= 53 && glyphs.made + glyphs.copied <= 316);
                    CHECK(work.stage[LITRYN_STAGE_DISPLAY].made <= 101);
                    const litryn_stage_count pieces = work.stage[LITRYN_STAGE_DISPLAY_PIECES];
                    CHECK(pieces.made <= 53 && pieces.walked <= 53);
                }
            }
            /* Splitting prose can push a short slice of a page onto
             * the next one. Joining can bring it back before the longer
             * slice. Both still have the same backing chunk. */
            if (document == 0 && (e == 1 || e == 2))
            {
                CHECK(!work.stage[LITRYN_STAGE_INSPECTION].copied);
            }
            /* The split and join change pagination around the notes. Even
             * at the least favorable page boundary, new inspection lines
             * should fit on one page. A stored plan can have an older
             * origin hint as well as a match in the previous layout. */
            if (document == 1 && (e == 1 || e == 2) && k == 1)
            {
                CHECK(work.stage[LITRYN_STAGE_INSPECTION].made <= 27);
            }
            /* Replacing most paragraphs can take the plans of a sizing pass
             * that drew no lines. The last display still supplies the runs of
             * all but the edited lines and four at changed boundaries. */
            if (document == 2 && e == 4 && k == 1 && mode == 1 && !length)
            {
                CHECK(work.stage[LITRYN_STAGE_INSPECTION].made <= WORK_MATCHES + 4);
            }
            /* The list contains repeated items. A split, join or marker
             * edit must keep the placement of unaffected pages. Count
             * held page references as well as fresh glyph geometry. What the
             * composer compares is mostly the edited items' own text, with
             * their last plans' from both ends. */
            if (document == 6 && k == 1 && (e == 1 || e == 2 || e == 5))
            {
                const litryn_stage_count plans = work.stage[LITRYN_STAGE_COMPOSER];
                const litryn_stage_count glyphs = work.stage[LITRYN_STAGE_GLYPH_GEOMETRY];
                CHECK(plans.compared <= 121 && plans.made <= 268);
                CHECK(work.stage[LITRYN_STAGE_PAGINATION].made <= 2);
                CHECK(glyphs.made <= 155 && glyphs.made + glyphs.copied <= 425);
                CHECK(work.stage[LITRYN_STAGE_DISPLAY].made <= 284);
                const litryn_stage_count pieces = work.stage[LITRYN_STAGE_DISPLAY_PIECES];
                CHECK(pieces.made <= 155 && pieces.walked <= 155);
                if (e == 2)
                {
                    /* A Backspace near empty list items writes one row and the
                     * target in it. Only its block needs new entries for retained rows. */
                    const litryn_stage_count html = work.stage[LITRYN_STAGE_HTML];
                    CHECK(html.made == 2 && !html.compared && html.copied < LITRYN_BLOCK_CAPACITY);
                }
            }
            /* The second letter leaves one prefix and one suffix.
             * Neither restoring plans nor measuring the notes should
             * visit a paragraph in those ranges. The edited one's text is
             * compared with its last plan's from both ends. */
            if (e == 0 && k == 1 && (document == 0 || document == 1))
            {
                const litryn_stage_count c = work.stage[LITRYN_STAGE_COMPOSER];
                CHECK(c.copied <= 6 && c.compared <= 82 && c.walked <= 2);
            }
            /* The editing indexes read the cells of the lines an edit makes and of the pages those
             * are on, however long the text and wherever the edit is: of two pages here. The long
             * paragraphs, which may be composed again whole, aside, and a footnote added where
             * every paragraph has one: each mark after it is another number, in lines made again.
             */
            const bool few_cells = (e > 2 && e < WORK_LAST) || work_one_paragraph(document) ||
                                   (document == 1 && e == WORK_STYLE + 1) ||
                                   work.checked_cells <= WORK_CHECKED_CELLS;
            if (!few_cells)
            {
                fprintf(stderr, "%s %s %s: %zu editing cells read\n", work_documents[document],
                        work_edits[e], work_modes[mode], work.checked_cells);
            }
            CHECK(few_cells);
            /* Unchanged layout inputs and setup stay in the shared sequence,
             * even when a split or join moves them to another index. */
            CHECK(work.stage[LITRYN_STAGE_LAYOUT_INPUTS].copied == 0);
        }
        counts[e] = work;
    }
    work_host_close(&host);
    litryn_editor_session_destroy(s);
    return true;
}

/* The counts of a letter near the start of a document with every page exact, typed twice as the
 * others are and the second counted, after one was typed into every second paragraph: what is kept
 * from each publication for the next then lies in as many parts. The session holds at most a third
 * more than one that opened the text as it then stands and had the same two letters typed. */
static bool work_worn(size_t document, size_t length, litryn_stage_work *count, size_t *pages)
{
    const size_t paragraphs = work_paragraphs[document][length];
    size_t n = work_source(document, paragraphs, WORK_TEXT, NULL);
    CHECK(n);
    char *typed = NULL;
    size_t held[2];
    for (size_t anew = 0; anew < 2; ++anew)
    {
        work_setup setup;
        litryn_stage_work work = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(work_open(&setup, anew ? typed : source, n, 1, &work, &s, &report));
        litryn_u64 revision = report.revision;
        litryn_u64 sequence = 0;
        for (size_t p = 0; !anew && p < paragraphs; p += 2)
        {
            char needle[32];
            snprintf(needle, sizeof(needle), "Paragraph %zu.", p);
            CHECK(work_edit(s, &revision, ++sequence, needle, 0, "Z"));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        if (!anew)
        {
            const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
            typed = malloc(n);
            CHECK(typed);
            memcpy(typed, bytes, n);
        }
        for (size_t k = 0; k < 2; ++k)
        {
            work = (litryn_stage_work){0};
            CHECK(work_edit(s, &revision, ++sequence, "2. Typography", 0, "Z"));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        if (!anew)
        {
            *count = work;
            *pages = work_pages(s);
        }
        held[anew] = litryn_editor_session_state(s).live_bytes;
        litryn_editor_session_destroy(s);
    }
    free(typed);
    if (held[0] > held[1] + held[1] / 3)
    {
        fprintf(stderr,
                "%s, %zu paragraphs: %zu bytes held when typed in all over, %zu when opened\n",
                work_documents[document], paragraphs, held[0], held[1]);
        return false;
    }
    return true;
}

/* Each edit's counts in a document at one length, each kind of them in the text written for it. The
 * long paragraphs have no lines between paragraphs to hold blank ones; a text all in lists, a
 * \\block or a table is searched as any other. */
static bool work_measure(size_t document, size_t length, size_t mode,
                         litryn_stage_work counts[WORK_EDITS], size_t *pages)
{
    size_t other_pages = 0;
    return work_session(document, length, mode, WORK_TEXT, counts, pages) &&
           (work_one_paragraph(document) || work_enclosed(document) ||
            work_session(document, length, mode, WORK_BLANKS, counts, &other_pages)) &&
           (!work_late(document) ||
            (work_session(document, length, mode, WORK_LATE, counts, &other_pages) &&
             work_session(document, length, mode, WORK_STYLED, counts, &other_pages))) &&
           (!work_framed(document) ||
            work_session(document, length, mode, WORK_FRAMED, counts, &other_pages));
}

static size_t work_field(const litryn_stage_count *c, size_t f)
{
    const size_t fields[WORK_FIELDS] = {c->made, c->copied, c->compared, c->encoded, c->walked};
    return fields[f];
}

/* A single letter after a long paragraph has no other input to share
 * work with. Check independent publications on consecutive keystrokes,
 * including a repeated letter and a return to a different ending. */
static bool paragraph_end_inputs(size_t length, size_t mode, size_t pages)
{
    const size_t n = work_source(5, work_paragraphs[5][length], WORK_TEXT, NULL);
    CHECK(n && pages >= 2);
    work_setup setup;
    litryn_stage_work work = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(work_open_from(&setup, source, n, mode, pages - 2, &work, &s, &report));
    const size_t at = position_of(s, "font.\n");
    CHECK(at != SIZE_MAX);
    static const char keys[] = "ZZK";
    for (size_t i = 0; i < sizeof(keys) - 1; ++i)
    {
        const size_t here = at + 5 + i;
        const litryn_editor_command place = {.revision = report.revision, .from = here, .to = here};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_reveal(s, &place, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.has_selection);
        const litryn_editor_command command = {.revision = report.revision,
                                               .sequence = i + 1,
                                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                               .target = receipt.reveal,
                                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                               .text = keys + i,
                                               .length = 1};
        work = (litryn_stage_work){0};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed && !receipt.repeated);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.flow_speculation_failure == LITRYN_OK);
        printf("paragraph %s at %zu pages, end letter %zu: %zu shaper bytes, %zu glyphs built, %zu "
               "shaping records compared, %zu spacing checks, %zu edge records built, %zu plan "
               "keys, %zu item bytes\n",
               work_modes[mode], pages, i + 1, work.shaper_bytes, work.glyphs_built,
               work.shapes_compared, work.spacing_clusters, work.edge_clusters, work.resume_inputs,
               work.resume_item_bytes);
        CHECK(work.shaper_bytes && work.shaper_bytes <= 64);
        CHECK(work.glyphs_built && work.glyphs_built <= 96);
        CHECK(work.shapes_compared && work.shapes_compared <= 400);
        CHECK(work.spacing_clusters && work.edge_clusters && work.edge_clusters <= 768);
        CHECK(work.resume_inputs == 1 && work.resume_item_bytes);
    }
    CHECK(position_of(s, "font.ZZK\n") == at && litryn_editor_session_history(s).steps == 3);
    litryn_editor_session_destroy(s);
    return true;
}

/* A real key, Enter and Backspace near each end and in the middle of the same
 * long paragraph. Check every publication's bytes and editing cells against a
 * fresh session. The work bound counts the two rows around the join too. */
static bool paragraph_piece_inputs(size_t length, size_t pages, bool tracking)
{
    const size_t sentences = work_paragraphs[5][length];
    const size_t n = work_source_with_style(5, sentences, WORK_TEXT, NULL,
                                            tracking ? ",letter-spacing:(min:-0.4%,max:0.8%)" : "");
    CHECK(n && pages > 1);
    char middle[48];
    snprintf(middle, sizeof(middle), "Sentence %zu. Typography", sentences / 2);
    const char *needles[] = {"Sentence 0. Typography", middle, "font.\n"};
    const litryn_live_edit_action actions[] = {LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                               LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                               LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    for (size_t t = 0; t < sizeof(needles) / sizeof(*needles); ++t)
    {
        work_setup setup;
        litryn_stage_work work = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(work_open(&setup, source, n, 1, &work, &s, &report) && work_pages(s) == pages);
        const size_t found = position_of(s, needles[t]);
        CHECK(found != SIZE_MAX);
        size_t at = found + 4;
        for (size_t k = 0; k < sizeof(actions) / sizeof(*actions); ++k)
        {
            const litryn_editor_command place = {.revision = report.revision, .from = at, .to = at};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_reveal(s, &place, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.has_selection);
            const litryn_editor_command command = {.revision = report.revision,
                                                   .sequence = k + 1,
                                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                   .target = receipt.reveal,
                                                   .action = actions[k],
                                                   .text = k ? NULL : "Z",
                                                   .length = k == 0};
            work = (litryn_stage_work){0};
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed && !receipt.repeated);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY &&
                  report.flow_speculation_failure == LITRYN_OK);
            size_t bytes = 0;
            const unsigned char *text = litryn_editor_session_bytes(s, &bytes);
            CHECK(bytes == n + (k == 1 ? 3 : 1) && text[found + 4] == 'Z');
            if (k == 1)
            {
                CHECK(!memcmp(text + found + 5, "\n\n", 2));
            }
            at = found + 4 + (bytes - n);
            printf("paragraph %zu pages at %zu input %zu: %zu shaper bytes, %zu spacing checks, "
                   "%zu item bytes, %zu tracking pairs, %zu language comparisons\n",
                   pages, found + 4, k + 1, work.shaper_bytes, work.spacing_clusters,
                   work.resume_item_bytes, work.tracking_pairs, work.language_comparisons);
            CHECK(!work.language_comparisons); /* Each row made again holds one format. */
            CHECK(work.spacing_clusters && work.spacing_clusters <= 2048);
            CHECK(tracking ? work.tracking_pairs && work.tracking_pairs <= 2048
                           : !work.tracking_pairs);
            CHECK(equals_cold(s, &report));
        }
        CHECK(litryn_editor_session_history(s).steps == 3);
        litryn_editor_session_destroy(s);
        CHECK(!setup.memory.live_count && !setup.memory.metadata_error);
    }
    return true;
}

/* The same insertion, once from one input and once from several awaiting
 * a frame. At each length compare all stage counts, even the ones still
 * growing for a single edit. Input checks are charged by bytes separately. */
static bool work_inputs(size_t document, size_t length, size_t mode, size_t pages)
{
    static const char text[] = "Northern winds blow.";
    static const litryn_live_input_end ends[] = {{5, 5}, {8, 8}, {14, 14}};
    const size_t n = work_source(document, work_paragraphs[document][length], WORK_TEXT, NULL);
    CHECK(n);
    litryn_stage_work measured[2] = {0};
    for (unsigned group = 0; group < 2; ++group)
    {
        work_setup setup;
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        litryn_stage_work *work = measured + group;
        CHECK(work_open(&setup, source, n, mode, work, &s, &report));
        CHECK(!mode || work_pages(s) == pages);
        const size_t at = position_of(s, "graphy begins");
        CHECK(at != SIZE_MAX);
        const litryn_editor_command place = {.revision = report.revision, .from = at, .to = at};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_reveal(s, &place, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.has_selection);
        const litryn_editor_command command = {.revision = report.revision,
                                               .sequence = 1,
                                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                               .target = receipt.reveal,
                                               .text = text,
                                               .length = sizeof(text) - 1,
                                               .source = text,
                                               .source_length = sizeof(text) - 1,
                                               .cuts = group ? ends : NULL,
                                               .repeats = group ? 3 : 0};
        *work = (litryn_stage_work){0};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              receipt.update.revision == report.revision + 1 &&
              receipt.repeated == command.repeats);
        CHECK(receipt.input_trial_bytes == (group ? 2 * (sizeof(text) - 1) : 0));
        CHECK(litryn_editor_session_history(s).steps == 1 + command.repeats &&
              position_of(s, "Northern winds blow.graphy begins") == at);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.flow_speculation_failure == LITRYN_OK);
        litryn_editor_session_destroy(s);
    }
    for (size_t stage = 0; stage < LITRYN_STAGES; ++stage)
    {
        for (size_t f = 0; f < WORK_FIELDS; ++f)
        {
            const size_t alone = work_field(&measured[0].stage[stage], f);
            const size_t together = work_field(&measured[1].stage[stage], f);
            if (alone != together)
            {
                fprintf(stderr,
                        "%s %s at %zu pages, %s field %zu: one input %zu, four inputs %zu\n",
                        work_documents[document], work_modes[mode], pages, work_stages[stage], f,
                        alone, together);
                return false;
            }
        }
    }
    CHECK(measured[0].shaper_bytes == measured[1].shaper_bytes &&
          measured[0].runs_made == measured[1].runs_made);
    printf("%s %s at %zu pages: four inputs, %zu bytes checked, one insertion's work, "
           "%zu bytes shaped\n",
           work_documents[document], work_modes[mode], pages, 2 * (sizeof(text) - 1),
           measured[1].shaper_bytes);
    return true;
}

/* A known exception: a stage's counts at each length. */
typedef struct work_row
{
    size_t document, edit, mode, stage;
    size_t counts[WORK_LENGTHS][WORK_FIELDS];
    bool used;
} work_row;

static size_t work_name(const char *const *names, size_t count, const char *name)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!strcmp(names[i], name))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* tests/counted_work.txt: lines "document edit mode stage" and then, per length, the five counts
 * joined by commas; '#' starts a comment. */
static bool work_table(work_row *rows, size_t room, size_t *count)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/tests/counted_work.txt", LITRYN_TEST_ROOT);
    FILE *f = fopen(path, "r");
    CHECK(f);
    *count = 0;
    char line[512];
    bool good = true;
    while (good && fgets(line, sizeof(line), f))
    {
        if (line[0] == '#' || line[0] == '\n')
        {
            continue;
        }
        char names[4][32];
        size_t c[WORK_LENGTHS][WORK_FIELDS];
        const int read = sscanf(
            line, "%31s %31s %31s %31s %zu,%zu,%zu,%zu,%zu %zu,%zu,%zu,%zu,%zu %zu,%zu,%zu,%zu,%zu",
            names[0], names[1], names[2], names[3], &c[0][0], &c[0][1], &c[0][2], &c[0][3],
            &c[0][4], &c[1][0], &c[1][1], &c[1][2], &c[1][3], &c[1][4], &c[2][0], &c[2][1],
            &c[2][2], &c[2][3], &c[2][4]);
        work_row r = {.document = work_name(work_documents, WORK_DOCUMENTS, names[0]),
                      .edit = work_name(work_edits, WORK_EDITS, names[1]),
                      .mode = work_name(work_modes, WORK_MODES, names[2]),
                      .stage = work_name(work_stages, LITRYN_STAGES, names[3])};
        memcpy(r.counts, c, sizeof(c));
        good = read == 19 && r.document != SIZE_MAX && r.edit != SIZE_MAX && r.mode != SIZE_MAX &&
               r.stage != SIZE_MAX && *count < room;
        if (!good)
        {
            fprintf(stderr, "counted_work.txt: bad row: %s", line);
        }
        else
        {
            rows[(*count)++] = r;
        }
    }
    fclose(f);
    return good;
}

/* Whether a stage's counts pass: equal at every length, pagination's and the scene's growing by at
 * most WORK_PAGE_RECORDS and WORK_SCENE_RECORDS records a page more (one of them may be the edit's
 * own), or a reveal's by at most WORK_REVEAL_RECORDS each time the pages double. */
static bool work_passes(size_t stage, const litryn_stage_count c[WORK_LENGTHS],
                        const size_t pages[WORK_LENGTHS])
{
    for (size_t l = 1; l < WORK_LENGTHS; ++l)
    {
        size_t doublings = 0;
        while (pages[0] && pages[0] << doublings < pages[l])
        {
            ++doublings;
        }
        for (size_t f = 0; f < WORK_FIELDS; ++f)
        {
            const size_t first = work_field(&c[0], f);
            const size_t here = work_field(&c[l], f);
            const size_t a_page = stage == LITRYN_STAGE_PAGINATION ? WORK_PAGE_RECORDS
                                  : stage == LITRYN_STAGE_SCENE    ? WORK_SCENE_RECORDS
                                                                   : 0;
            const size_t allowed =
                a_page && pages[l] > pages[0]  ? first + a_page * (pages[l] + 1 - pages[0])
                : stage == LITRYN_STAGE_REVEAL ? first + WORK_REVEAL_RECORDS * doublings
                                               : first;
            const bool grows = a_page || stage == LITRYN_STAGE_REVEAL;
            if (here > allowed || (!grows && here != first))
            {
                return false;
            }
        }
    }
    return true;
}

static void work_print(FILE *f, size_t d, size_t e, size_t m, size_t stage,
                       const litryn_stage_count c[WORK_LENGTHS])
{
    fprintf(f, "%s %s %s %s", work_documents[d], work_edits[e], work_modes[m], work_stages[stage]);
    for (size_t l = 0; l < WORK_LENGTHS; ++l)
    {
        fprintf(f, " %zu,%zu,%zu,%zu,%zu", c[l].made, c[l].copied, c[l].compared, c[l].encoded,
                c[l].walked);
    }
    fprintf(f, "\n");
}

/* Counts what a test takes, against the table. Without one, prints every row the table needs for
 * this build's counts instead, of every document or the one named `only`. */
static bool counted_work(const work_test *test, const char *only)
{
    static work_row rows[WORK_DOCUMENTS * WORK_EDITS * WORK_MODES * LITRYN_STAGES];
    size_t row_count = 0;
    const bool table = !test;
    CHECK(table || work_table(rows, sizeof(rows) / sizeof(*rows), &row_count));
    bool good = true;
    for (size_t d = 0; d < WORK_DOCUMENTS; ++d)
    {
        const bool plain = table || work_takes(test, d, 0);
        const bool worn = d == 0 && (table || work_takes(test, d, WORK_WORN));
        if ((!plain && !worn) || (only && strcmp(only, work_documents[d])))
        {
            continue;
        }
        litryn_font_resource *const faces =
            work_joined(d) ? session_families_open(session_usual_families, 1) : NULL;
        CHECK(faces || !work_joined(d));
        trust_sessions = d == WORK_CALLS;
        static litryn_stage_work counts[WORK_MODES][WORK_LENGTHS][WORK_EDITS];
        memset(counts, 0, sizeof(counts));
        size_t pages[WORK_LENGTHS] = {0};
        for (size_t m = 0; m < WORK_MODES; ++m)
        {
            for (size_t l = 0; l < WORK_LENGTHS; ++l)
            {
                size_t shown = 0;
                CHECK(!worn || m == 0 || work_worn(d, l, &counts[m][l][WORK_WORN], &shown));
                CHECK(!plain || work_measure(d, l, m, counts[m][l], &shown));
                pages[l] = m == 1 ? shown : pages[l];
            }
        }
        if (faces)
        {
            session_families_close(faces);
        }
        trust_sessions = false;
        if (!table && plain && (d == 0 || d == 5))
        {
            for (size_t l = 0; l < WORK_LENGTHS; ++l)
            {
                CHECK(work_inputs(d, l, 0, pages[l]) && work_inputs(d, l, 1, pages[l]));
                if (d == 5)
                {
                    if (l + 1 == WORK_LENGTHS)
                    {
                        CHECK(paragraph_piece_inputs(l, pages[l], false));
                        CHECK(paragraph_piece_inputs(l, pages[l], true));
                    }
                    CHECK(paragraph_end_inputs(l, 0, pages[l]) &&
                          paragraph_end_inputs(l, 1, pages[l]));
                }
            }
        }
        if (!table && d == WORK_HEADERS)
        {
            for (size_t l = 0; l < WORK_LENGTHS; ++l)
            {
                CHECK(numbered_margins(l, 0, pages[l]) && numbered_margins(l, 1, pages[l]));
            }
        }
        if (!table)
        {
            printf("%s: %zu, %zu and %zu pages\n", work_documents[d], pages[0], pages[1], pages[2]);
        }
        for (size_t e = 0; e < WORK_EDITS; ++e)
        {
            for (size_t m = 0; m < WORK_MODES && (table || work_takes(test, d, e)); ++m)
            {
                for (size_t stage = 0; stage < LITRYN_STAGES; ++stage)
                {
                    litryn_stage_count c[WORK_LENGTHS];
                    for (size_t l = 0; l < WORK_LENGTHS; ++l)
                    {
                        c[l] = counts[m][l][e].stage[stage];
                    }
                    const bool passes = work_passes(stage, c, pages);
                    if (table)
                    {
                        if (!passes)
                        {
                            work_print(stdout, d, e, m, stage, c);
                        }
                        continue;
                    }
                    work_row *known = NULL;
                    for (size_t i = 0; i < row_count && !known; ++i)
                    {
                        known = rows[i].document == d && rows[i].edit == e && rows[i].mode == m &&
                                        rows[i].stage == stage
                                    ? &rows[i]
                                    : NULL;
                    }
                    bool within = known != NULL;
                    for (size_t l = 0; known && l < WORK_LENGTHS; ++l)
                    {
                        for (size_t f = 0; f < WORK_FIELDS; ++f)
                        {
                            within = within && work_field(&c[l], f) <= known->counts[l][f];
                        }
                    }
                    if (known)
                    {
                        known->used = true;
                    }
                    if (passes != !known || (known && !within))
                    {
                        fprintf(stderr, passes  ? "counted work now passes; take its row out:\n"
                                        : known ? "counted work beyond its row:\n"
                                                : "counted work grows with the document:\n");
                        work_print(stderr, d, e, m, stage, c);
                        good = false;
                    }
                }
            }
        }
    }
    for (size_t i = 0; test && i < row_count; ++i)
    {
        if (!rows[i].used && work_takes(test, rows[i].document, rows[i].edit))
        {
            fprintf(stderr, "counted_work.txt: a row no run needs: %s %s %s %s\n",
                    work_documents[rows[i].document], work_edits[rows[i].edit],
                    work_modes[rows[i].mode], work_stages[rows[i].stage]);
            good = false;
        }
    }
    return good;
}

#endif
