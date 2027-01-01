#ifndef LITRYN_OPEN_SCOPES_CHECKS_H
#define LITRYN_OPEN_SCOPES_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures (session, open_three,
 * close_three, command_agrees, position_of), which it reads: edits where a list, a \block, a
 * quotation, the text's notes or a contents is open. A walk of the text goes on from the place
 * before the change inside whatever is open there, and stops at the first place after it where the
 * last one stood alike (PUBLISHING "Realization by chunk"), so an edit makes few of the text's
 * chunks again wherever it stands; one directly before a construct or at its end, read in the text
 * round it, makes the whole of that. Each is the same in three sessions, equal to cold and to each
 * other, one of them comparing every stage with the full computation. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* One command of one to three changes. */
typedef struct scope_edit
{
    const char *from[3], *to[3];
    size_t made; /* The realization's chunks it makes at most, taking the rest; 0: any. */
    const char *name;
} scope_edit;

/* With `stages`, each takes the view, the targets and the semantic lists as it does the
 * realization. */
static bool scope_edits_taken(const char *text, size_t length, const scope_edit *edits,
                              size_t count, bool stages)
{
    session t[3] = {0};
    litryn_stage_work work = {0};
    CHECK(open_three(t, text, length, true));
    t[0].native.work = &work;
    for (size_t e = 0; e < count; ++e)
    {
        /* In the text's order, each where its words stand first before any is made, and of them
         * what differs alone. */
        litryn_editor_source_change changes[3];
        size_t changed = 0;
        for (size_t k = 0; k < 3 && edits[e].from[k]; ++k)
        {
            const char *const from = edits[e].from[k];
            const char *const to = edits[e].to[k];
            size_t at = position_of(t[0].s, from);
            size_t old = strlen(from);
            size_t new = strlen(to);
            size_t same = 0;
            if (at == SIZE_MAX)
            {
                fprintf(stderr, "%s: no \"%s\"\n", edits[e].name, from);
            }
            CHECK(at != SIZE_MAX);
            for (; old && new && from[old - 1] == to[new - 1]; --new)
            {
                --old;
            }
            while (same < old && same < new && from[same] == to[same])
            {
                ++same;
            }
            at += same;
            size_t i = changed++;
            for (; i && changes[i - 1].from > at; --i)
            {
                changes[i] = changes[i - 1];
            }
            changes[i] = (litryn_editor_source_change){at, at + old - same, to + same, new - same};
        }
        work = (litryn_stage_work){0};
        bool driven = false;
        CHECK(command_agrees(t, changes, changed, &driven));
        const size_t made = work.stage[LITRYN_STAGE_REALIZATION].made;
        const bool few = !edits[e].made || (driven && made && made <= edits[e].made);
        if (!few)
        {
            fprintf(stderr, "%s: %zu chunks made\n", edits[e].name, made);
        }
        CHECK(few);
        for (size_t i = 0; stages && i < 2; ++i)
        {
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            const bool every = taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW] == 1 &&
                               taken[13 + LITRYN_PARAGRAPH_STAGE_TARGETS] == 1 &&
                               taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] == 1;
            if (!every)
            {
                fprintf(stderr, "%s: view taken %zu, targets %zu, semantic lists %zu\n",
                        edits[e].name, taken[13 + LITRYN_PARAGRAPH_STAGE_VIEW],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_TARGETS],
                        taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS]);
            }
            CHECK(every);
        }
    }
    CHECK(close_three(t));
    return true;
}

static bool scope_edits(const char *text, size_t length, const scope_edit *edits, size_t count)
{
    return scope_edits_taken(text, length, edits, count, false);
}

/* `count` paragraphs after `n` bytes of `out`, each a line or two, `open` before it and `close`
 * after it: the length then. */
static size_t scope_text(char *out, size_t cap, size_t n, const char *open, const char *word,
                         size_t count, const char *close)
{
    for (size_t p = 0; p < count && n < cap; ++p)
    {
        n += (size_t)snprintf(out + n, cap - n,
                              "%s%s %zu has enough words to wrap across the line, and more.%s",
                              open, word, p, close);
    }
    return n;
}

static size_t scope_append(char *out, size_t cap, size_t n, const char *text)
{
    return n < cap ? n + (size_t)snprintf(out + n, cap - n, "%s", text) : n;
}

/* A long list and a list as long in one of its items: a letter, an Enter and a Backspace in an
 * item make its chunk or those beside it, and so do an item moved, a list ended and begun again
 * between two items, and what the paragraph before the list is. */
static bool lists_go_on_inside(void)
{
    static char text[64 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){Lead paragraph.\n\n\\list{\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Item", 20, "}\n");
    n = scope_append(text, sizeof(text), n, "\\item{Group has a list\n\\list{\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Inner", 20, "}\n");
    n = scope_append(text, sizeof(text), n, "}\nThe group goes on.}\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Later", 10, "}\n");
    n = scope_append(text, sizeof(text), n, "}\n\nAfter the list.\n\nEnd.}\n");
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Item 12 has"}, {"Item 12z has"}, 2, "a letter in an item"},
        {{"Item 14 has enough"}, {"Item 14 has}\n\\item{enough"}, 4, "an item split"},
        {{"Item 14 has}\n\\item{enough"}, {"Item 14 has enough"}, 2, "two items joined"},
        {{"Item 0 has"}, {"Item 0z has"}, 3, "a letter in the first item"},
        {{"Inner 9 has"}, {"Inner 9z has"}, 2, "a letter in an inner item"},
        {{"Inner 11 has enough"}, {"Inner 11 has}\n\\item{enough"}, 4, "an inner item split"},
        {{"Inner 11 has}\n\\item{enough"}, {"Inner 11 has enough"}, 2, "two inner items joined"},
        {{"Inner 19 has"}, {"Inner 19z has"}, 2, "a letter in the last inner item"},
        {{"group goes"}, {"groupz goes"}, 1, "a letter after the inner list in its item"},
        {{"Later 3 has enough"}, {"Later 3 has\n\nenough"}, 3, "a second paragraph in an item"},
        {{"Later 3 has\n\nenough"}, {"Later 3 has enough"}, 2, "an item's paragraphs joined"},
        {{"\\item{Item 5 has enough words to wrap across the line, and more.}\n",
          "\\item{Item 9 has"},
         {"",
          "\\item{Item 5 has enough words to wrap across the line, and more.}\n\\item{Item 9 has"},
         6,
         "an item moved"},
        {{"\\item{Later 6 has"}, {"}\n\n\\list{\\item{Later 6 has"}, 0, "a list ended and begun"},
        {{"}\n\n\\list{\\item{Later 6 has"}, {"\\item{Later 6 has"}, 0, "the two lists one again"},
        {{"\\item{Inner 4 has", "Inner 6 has enough words to wrap across the line, and more.}"},
         {"\\item{A list\n\\list{\\item{Inner 4 has",
          "Inner 6 has enough words to wrap across the line, and more.}}}"},
         8,
         "a list opened around items"},
        {{"Lead paragraph."}, {"\\heading{Lead paragraph.}"}, 4, "the list's lead a heading"},
        {{"\\heading{Lead paragraph.}"}, {"\\blankline"}, 4, "the list's lead a blank line"},
        {{"\\blankline"}, {"\\block(align: start){Lead.}"}, 4, "the list's lead in a block"},
        {{"\\block(align: start){Lead.}"}, {"Lead paragraph."}, 4, "the list's lead as it was"},
        {{"After the"}, {"Afterz the"}, 1, "a letter after the list"},
        {{"\n\nAfterz the list."}, {""}, 0, "the paragraph after the list gone"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS an edit in a long list or a list inside it makes the chunks beside it again");
    return true;
}

/* `text` on a line of a construct, `level` deep after what ends the line before it. */
static size_t scope_line(char *out, size_t cap, size_t n, const char *before, size_t level,
                         const char *text)
{
    return n < cap ? n + (size_t)snprintf(out + n, cap - n, "%s%*s%s", before, (int)level, "", text)
                   : n;
}

/* A list, a \block or a quotation, alone, in an item or in a \block, however its lines are
 * written: from their start, indented as the editor writes them, or so after blank lines, where
 * what it stands on begins before its call. A letter, an Enter and a Backspace in it and a letter
 * after it take every stage but for the chunks beside them. */
static bool constructs_go_on_however_written(void)
{
    static const struct
    {
        const char *name, *before;
        size_t step;
    } spellings[] = {{"from the lines' start", "\n", 0},
                     {"indented", "\n", 2},
                     {"indented after blank lines", "\n   \n\n", 2}};

    static const char *const around[][3] = {
        {"alone", NULL, NULL},
        {"in an item", "\\list{", "\\item{Group words here."},
        {"in a block", "\\block(leading: 15pt){", "Before it."}};
    static const char *const openings[] = {"\\list{", "\\block(align: start){", "\\quote{"};

    for (size_t c = 0; c < 27; ++c)
    {
        static char text[16 * 1024];
        const char *const opening = openings[c % 3];
        const char *const *outer = around[c / 3 % 3];
        const char *const before = spellings[c / 9].before;
        const size_t step = spellings[c / 9].step;
        const bool list = c % 3 == 0;
        size_t level = step;
        size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){Lead paragraph.\n");
        if (outer[1])
        {
            n = scope_line(text, sizeof(text), n, before, level, outer[1]);
            n = scope_line(text, sizeof(text), n, before, level + step, outer[2]);
            level += 2 * step;
        }
        n = scope_line(text, sizeof(text), n, before, level, opening);
        for (size_t p = 0; p < 9; ++p)
        {
            char words[128];
            snprintf(words, sizeof(words),
                     list ? "\\item{Member %zu has enough words to wrap across the line, and more.}"
                          : "Member %zu has enough words to wrap across the line, and more.",
                     p);
            n = scope_line(text, sizeof(text), n, list || !p ? before : "\n\n",
                           list ? level + step : 0, words);
        }
        n = scope_line(text, sizeof(text), n, before, level, "}");
        if (outer[1])
        {
            n = c / 3 % 3 == 1 ? scope_line(text, sizeof(text), n, before, level - step, "}") : n;
            n = scope_line(text, sizeof(text), n, before, step, "}");
        }
        n = scope_append(text, sizeof(text), n, "\n\nAfter it.\n\nMore.\n");
        /* The text ends in what closes these, blanks after its last paragraph. */
        static const char *const last[] = {
            "\\list{", "\\item{Last words here.", "\\list{", "\\item{End.}", "}", "}", "}"};
        static const size_t depths[] = {1, 2, 3, 4, 3, 2, 1};
        for (size_t p = 0; p < sizeof(last) / sizeof(*last); ++p)
        {
            n = scope_line(text, sizeof(text), n, before, depths[p] * step, last[p]);
        }
        n = scope_append(text, sizeof(text), n, "\n}\n");
        CHECK(n < sizeof(text));

        /* What stands between two members, and with one more there. */
        char end[64] = "";
        char split[128];
        char member[128];
        char two[256];
        (void)scope_line(end, sizeof(end), 0, list ? before : "\n\n", list ? level + step : 0,
                         list ? "\\item{" : "");
        snprintf(split, sizeof(split), "Member 4z has%s%senough", list ? "}" : "", end);
        snprintf(member, sizeof(member), "%sMember 6 has", list ? "\\item{" : "");
        snprintf(two, sizeof(two), "%sNew words.%s%sMember 6 has", list ? "\\item{" : "",
                 list ? "}" : "", end);
        const scope_edit edits[] = {
            {{"Member 4 has"}, {"Member 4z has"}, 2, "a letter in it"},
            {{"Member 4z has enough"}, {split}, 4, "a split in it"},
            {{split}, {"Member 4z has enough"}, 2, "a join in it"},
            {{member}, {two}, list ? 4 : 2, "one more in it"},
            {{"Member 0 has"}, {"Member 0z has"}, 9, "a letter in its first words"},
            {{"Member 8 has"}, {"Member 8z has"}, 2, "a letter in its last words"},
            {{"After it"}, {"Afterz it"}, 1, "a letter after it"},
        };
        const bool good = scope_edits_taken(text, n, edits, sizeof(edits) / sizeof(*edits), true);
        if (!good)
        {
            fprintf(stderr, "%s %s, %s:\n%s\n", opening, outer[0], spellings[c / 9].name, text);
        }
        CHECK(good);
    }
    puts("PASS an edit in a list, a block or a quotation makes the chunks beside it again however "
         "its lines are written");
    return true;
}

/* A text wholly in a \block: as in one that stands in no scope, but for an edit of the block's own
 * options, which every paragraph reads; and a \block opened around paragraphs, its end moved and
 * the braces taken away, where only what is open changes for those it held. */
static bool blocks_go_on_inside(void)
{
    static char text[64 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){\\block(align: start){");
    n = scope_text(text, sizeof(text), n, "", "Paragraph", 30, "\n\n");
    n = scope_append(text, sizeof(text), n, "The block's end.}}\n");
    CHECK(n < sizeof(text));
    static const scope_edit wrapped[] = {
        {{"Paragraph 12 has"}, {"Paragraph 12z has"}, 1, "a letter in a block"},
        {{"Paragraph 14 has enough"}, {"Paragraph 14 has\n\nenough"}, 2, "a split in a block"},
        {{"Paragraph 14 has\n\nenough"}, {"Paragraph 14 has enough"}, 1, "a join in a block"},
        {{"Paragraph 0 has"}, {"Paragraph 0z has"}, 1, "a letter in a block's first paragraph"},
        {{"start){Paragraph 0z"}, {"start){\n\nParagraph 0z"}, 1, "a blank line at its start"},
        {{"start){\n\nParagraph 0z"}, {"start){Paragraph 0z"}, 1, "no blank line at its start"},
        {{"\n\nParagraph 17 has"}, {"\n\n Paragraph 17 has"}, 1, "a space before a paragraph"},
        {{"\n\n Paragraph 17 has"}, {"\n\n  Paragraph 17 has"}, 1, "a second space before it"},
        {{"align: start"}, {"align: end"}, 0, "another alignment of the block"},
        {{"block's end.}"}, {"block's end.}\n\nAfter."}, 0, "a paragraph after the block"},
        {{"After."}, {"Afterz."}, 2, "a letter after the block"},
        {{"\n\nAfterz."}, {""}, 0, "the paragraph after the block gone"},
        {{"Paragraph 20 has"}, {"Paragraph 20 has\\footnote{A note.}"}, 5, "a note in a block"},
        {{"A note."}, {"A notez."}, 4, "a letter in the note"},
        {{"\\footnote{A notez.}"}, {""}, 3, "the only note gone"},
        {{"The block's end."}, {""}, 2, "the block's last words gone"},
    };
    CHECK(scope_edits(text, n, wrapped, sizeof(wrapped) / sizeof(*wrapped)));

    n = scope_append(text, sizeof(text), 0, "\\paginate(s){");
    n = scope_text(text, sizeof(text), n, "", "Paragraph", 30, "\n\n");
    n = scope_append(text, sizeof(text), n, "End.}\n");
    CHECK(n < sizeof(text));
#define MORE " has enough words to wrap across the line, and more."
    static const scope_edit opened[] = {
        {{"Paragraph 10 has", "Paragraph 14" MORE},
         {"\\block(align: start){Paragraph 10 has", "Paragraph 14" MORE "}"},
         6,
         "a block opened around paragraphs"},
        {{"Paragraph 14" MORE "}", "Paragraph 20" MORE},
         {"Paragraph 14" MORE, "Paragraph 20" MORE "}"},
         12,
         "its end moved on"},
        {{"Paragraph 20" MORE "}", "Paragraph 12" MORE},
         {"Paragraph 20" MORE, "Paragraph 12" MORE "}"},
         12,
         "its end moved back"},
        {{"\\block(align: start){Paragraph 10 has", "Paragraph 8 has"},
         {"Paragraph 10 has", "\\block(align: start){Paragraph 8 has"},
         6,
         "its start moved back"},
        {{"\\block(align: start){Paragraph 8 has", "Paragraph 12" MORE "}"},
         {"Paragraph 8 has", "Paragraph 12" MORE},
         6,
         "its braces gone"},
        {{"Paragraph 3" MORE}, {"\\quote{Paragraph 3" MORE "}"}, 2, "a paragraph quoted"},
        {{"\\quote{Paragraph 3 has"},
         {"\\quote{First of two.\n\nParagraph 3 has"},
         2,
         "a first paragraph in the quotation"},
        {{"more.}\n\nParagraph 4 has"},
         {"more.}\nParagraph 4 has"},
         3,
         "a paragraph going on after the quotation"},
        {{"First of two.\n\n"}, {""}, 1, "the quotation's first paragraph gone"},
        {{"more.}\nParagraph 4 has"}, {"more.}\n\nParagraph 4 has"}, 2, "a paragraph after it"},
        {{"Paragraph 25 has"},
         {"\\page(p, width: 2in, height: 2in)\n\nParagraph 25 has"},
         4,
         "a page written where a paragraph began"},
        {{"\\page(p, width: 2in, height: 2in)\n\n"}, {""}, 4, "the page gone"},
        {{"Paragraph 26 has"},
         {"\\page(p, width: 2in, height: 2in) Paragraph 26 has"},
         2,
         "a page written in a paragraph's start"},
    };
#undef MORE
    CHECK(scope_edits(text, n, opened, sizeof(opened) / sizeof(*opened)));
    puts("PASS an edit in a block makes the chunks beside it again, and a block opened, moved or "
         "closed around paragraphs those it holds");
    return true;
}

/* The text's notes and what collects them: the only note gone, the last of several, two that
 * change places, an \endnotes put between others and taken away, words after one. */
static bool notes_go_on_inside(void)
{
    static char text[64 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){");
    n = scope_text(text, sizeof(text), n, "", "Paragraph", 8, "\\footnote{A first note.}\n\n");
    n = scope_text(text, sizeof(text), n, "", "Plain", 12, "\n\n");
    n = scope_append(text, sizeof(text), n,
                     "Two\\footnote{Note alpha.} notes\\footnote{Note beta.} here.\n\n"
                     "\\list{\\item{One}\\item{Noted\\footnote{Note in an item.} item}}\n\n"
                     "The last\\footnote{Note of the last.} words.}\n");
    CHECK(n < sizeof(text));
    static const scope_edit footnotes[] = {
        {{"Plain 6 has"}, {"Plain 6z has"}, 1, "a letter beside notes"},
        {{"Plain 6z has enough"}, {"Plain 6z has\n\nenough"}, 2, "a split beside notes"},
        {{"note.}\n\nParagraph 4 has"}, {"note.} Paragraph 4 has"}, 5, "noted paragraphs joined"},
        {{"note.} Paragraph 4 has"}, {"note.}\n\nParagraph 4 has"}, 6, "noted paragraphs split"},
        {{"\\footnote{Note of the last.}"}, {""}, 4, "the last note gone"},
        {{"Note alpha.", "Note beta."},
         {"Note beta.", "Note alpha."},
         5,
         "two notes in each other's place"},
        {{"Note in an item."}, {"Note in an item, longer."}, 5, "a note's body in an item"},
        {{"\\item{One}"}, {"\\item{One}\\item{More}"}, 11, "an item before a noted one"},
        {{"Plain 2 has"}, {"Plain 2\\footnote{A new note.} has"}, 13, "a note before others"},
    };
    CHECK(scope_edits(text, n, footnotes, sizeof(footnotes) / sizeof(*footnotes)));

    n = scope_append(text, sizeof(text), 0, "\\paginate(s){Words\\footnote{Only.} first.\n\n");
    n = scope_text(text, sizeof(text), n, "", "Plain", 12, "\n\n");
    n = scope_append(text, sizeof(text), n, "End.}\n");
    static const scope_edit only[] = {
        {{"\\footnote{Only.}"}, {""}, 3, "the only note of a text gone"},
        {{"Plain 5 has"}, {"Plain 5\\footnote{Again.} has"}, 5, "the only note of a text again"},
        {{"Again."}, {"Again.\n\nTwice."}, 5, "a second paragraph in the only note"},
        {{"Again.\n\nTwice."}, {""}, 4, "the only note empty"},
        {{"\\footnote{}"}, {""}, 3, "an empty only note gone"},
    };
    CHECK(scope_edits(text, n, only, sizeof(only) / sizeof(*only)));

    static const char alike[] =
        "\\paginate(s){First\\footnote{One.\n\nAlpha words.} and second\\footnote{Two.\n\nThe same "
        "words.}.\n\nThird\\footnote{Three.} and fourth\\footnote{Four.\n\nBeta words.}.}\n";
    static const scope_edit moved[] = {
        {{"Alpha words.", "The same words.", "Beta words."},
         {"The same words.", "Other words.", "The same words."},
         0,
         "one note's words in two others, a note between them"},
    };
    CHECK(scope_edits(alike, sizeof(alike) - 1, moved, sizeof(moved) / sizeof(*moved)));

    n = scope_append(text, sizeof(text), 0, "\\paginate(s){\\block(align: start){");
    n = scope_text(text, sizeof(text), n, "", "Noted", 8, "\\footnote{A note.}\n\n");
    n = scope_append(text, sizeof(text), n, "The block's end.}\n}\n");
    static const scope_edit held[] = {
        {{"Noted 4 has"}, {"Noted 4z has"}, 1, "a letter in a block of all the text"},
        {{"end.}\n}"}, {"end.}\n\nMore.}"}, 19, "words after a block of all the text"},
        {{"More."}, {"Morez."}, 1, "a letter in those words"},
        {{"end.}\n\nMorez.}"}, {"end.}\n}"}, 18, "those words gone"},
    };
    CHECK(scope_edits(text, n, held, sizeof(held) / sizeof(*held)));

    n = scope_append(text, sizeof(text), 0, "\\paginate(s){");
    n = scope_text(text, sizeof(text), n, "", "Paragraph", 4, "\\endnote{An early note.}\n\n");
    n = scope_append(text, sizeof(text), n, "\\endnotes\n\n");
    n = scope_text(text, sizeof(text), n, "", "Plain", 10, "\n\n");
    n = scope_text(text, sizeof(text), n, "", "Noted", 4, "\\endnote{A late note.}\n\n");
    n = scope_append(text, sizeof(text), n, "Both\\footnote{At the foot.} kinds.\n\n\\endnotes}\n");
    CHECK(n < sizeof(text));
    static const scope_edit endnotes[] = {
        {{"Plain 4 has"}, {"Plain 4z has"}, 1, "a letter between two endnotes"},
        {{"Plain 6 has enough"}, {"Plain 6 has\n\nenough"}, 2, "a split between two endnotes"},
        {{"note.}\n\nNoted 2 has"}, {"note.} Noted 2 has"}, 5, "endnoted paragraphs joined"},
        {{"note.} Noted 2 has"}, {"note.}\n\nNoted 2 has"}, 6, "endnoted paragraphs split"},
        {{"Plain 8 has"}, {"\\endnotes\n\nPlain 8 has"}, 1, "an empty endnotes between others"},
        {{"Noted 2 has"}, {"\\endnotes\n\nNoted 2 has"}, 9, "an endnotes with notes of its own"},
        {{"\\endnotes\n\nNoted 2 has"}, {"Noted 2 has"}, 9, "that endnotes gone"},
        {{"\\endnotes}"}, {"\\endnotes More.}"}, 9, "words after the last endnotes"},
        {{"\\endnotes More.}"}, {"\\endnotes Morez.}"}, 1, "a letter after the last endnotes"},
        {{"\\endnotes Morez.}"}, {"\\endnotes}"}, 8, "the words after them gone"},
        {{"kinds.\n\n\\endnotes}"}, {"kinds.}"}, 4, "the last endnotes gone"},
        {{"kinds.}"}, {"kinds.\n\n\\endnotes}"}, 0, "the last endnotes again"},
    };
    CHECK(scope_edits(text, n, endnotes, sizeof(endnotes) / sizeof(*endnotes)));
    puts("PASS notes added, moved and taken away, and an endnotes between others, make the chunks "
         "of the bodies they change");
    return true;
}

#define FREE_OBJECT "\\ellipse(anchor: free, x: 1in, y: 2in, width: 1in, height: 1in)"

/* The only text before a free object, taken away and typed again, and the only note of a text such
 * an object ends: its line is the text's, whatever a note's size. */
static bool free_objects_go_on_inside(void)
{
    static const char text[] =
        "\\paginate(s){Words.\n\n"
        "\\ellipse(anchor: free, x: 129pt, y: 165pt, width: 176pt, height: 141pt)}\n";
    static const scope_edit edits[] = {
        {{"Words."}, {"Wordsz."}, 1, "a letter before a free object"},
        {{"Wordsz.\n\n"}, {""}, 3, "the only words before a free object gone"},
        {{"paginate(s){"}, {"paginate(s){New words.\n\n"}, 3, "words before a free object"},
        {{"height: 141pt)}"}, {"height: 141pt)\n\nMore.}"}, 3, "words after a free object"},
        {{"New words.\n\n"}, {""}, 3, "the words before it gone"},
        {{"\n\nMore.}"}, {"}"}, 3, "and those after it"},
        {{"paginate(s)"}, {"paginate(text)"}, 0, "the name its paint gives the object"},
    };
    CHECK(scope_edits(text, sizeof(text) - 1, edits, sizeof(edits) / sizeof(*edits)));
    static const char several[] = "\\paginate(s){Words.\n\n" FREE_OBJECT "\n\n" FREE_OBJECT
                                  "\n\n" FREE_OBJECT "\n\n" FREE_OBJECT "\n\n" FREE_OBJECT "}\n";
    static const scope_edit alone[] = {
        {{"Words."}, {"Wordsz."}, 1, "a letter before free objects"},
        {{"Wordsz.\n\n"}, {""}, 7, "the only words before free objects gone"},
        {{"paginate(s){"}, {"paginate(s){New words.\n\n"}, 7, "words before free objects"},
        {{"New words."}, {"\\heading{Title}"}, 7, "a heading in place of them"},
        {{"\\heading{Title}\n\n"}, {""}, 7, "that heading gone"},
        {{"paginate(s){"}, {"paginate(s){\\heading{Title}\n\n"}, 7, "a heading alone"},
    };
    CHECK(scope_edits(several, sizeof(several) - 1, alone, sizeof(alone) / sizeof(*alone)));
    static const char noted[] =
        "\\paginate(s){Words\\footnote{A note.} here.\n\n" FREE_OBJECT "}\n";
    static const scope_edit unnoted[] = {
        {{"\\footnote{A note.}"}, {""}, 0, "the only note of a text an object ends gone"},
        {{"Words"}, {"Words\\footnote{Again.}"}, 0, "a note in a text an object ends"},
    };
    CHECK(scope_edits(noted, sizeof(noted) - 1, unnoted, sizeof(unnoted) / sizeof(*unnoted)));
    puts("PASS a text left with a free object alone has its writing line again");
    return true;
}

/* `count` parts after `n` bytes of `out`, each a heading of the level `levels` gives in turn and
 * two paragraphs. */
static size_t scope_parts(char *out, size_t cap, size_t n, const char *levels, size_t count)
{
    for (size_t p = 0; p < count && n < cap; ++p)
    {
        n += (size_t)snprintf(out + n, cap - n, "\\heading(level: %c){Part %zu}\n\n",
                              levels[p % strlen(levels)], p);
        char word[40];
        snprintf(word, sizeof(word), "Part %zu paragraph", p);
        n = scope_text(out, cap, n, "", word, 2, "\n\n");
    }
    return n;
}

/* A contents' entries, each a chunk naming what it lists: a letter makes none of them again, one
 * in a title its own, a heading added, moved, taken away or of another level those beside it, and
 * what every entry reads, the least level listed or an option of the contents, all. The text shows
 * pages, so an edit makes its chunks twice, in each composition of the compile (PUBLISHING "Page
 * passes"). */
static bool contents_go_on_inside(void)
{
    static char text[64 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){\\contents(depth: 2)\n\n");
    n = scope_parts(text, sizeof(text), n, "12231", 12);
    n = scope_append(text, sizeof(text), n, "See also\n\\contents(depth: 1)\n\nEnd.}\n");
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Part 5 paragraph 1 has"}, {"Part 5 paragraph 1z has"}, 2, "a letter beside a contents"},
        {{"{Part 6}"}, {"{Part 6z}"}, 4, "a letter in a title one contents lists"},
        {{"{Part 5}"}, {"{Part 5z}"}, 6, "a letter in a title both list"},
        {{"{Part 3}"}, {"{Part 3z}"}, 2, "a letter in a title neither lists"},
        {{"{Part 0}"}, {"{Part 0z}"}, 8, "a letter in the first title"},
        {{"{Part 11}"}, {"{Part 11z}"}, 4, "a letter in the last title"},
        {{"\\heading(level: 2){Part 7}"},
         {"\\heading(level: 2){Added}\n\n\\heading(level: 2){Part 7}"},
         11,
         "a heading added"},
        {{"\\heading(level: 2){Added}\n\n"}, {""}, 6, "the added heading gone"},
        {{"\\heading(level: 2){Part 7}"},
         {"\\heading(level: 3){Added}\n\n\\heading(level: 2){Part 7}"},
         4,
         "a heading neither lists added"},
        {{"\\heading(level: 3){Added}"},
         {"\\heading(level: 1){Added}"},
         17,
         "and of a level both do"},
        {{"\\heading(level: 1){Added}\n\n"}, {""}, 12, "that one gone"},
        {{"\\heading(level: 1){Part 0z}\n\n"}, {""}, 8, "the first heading gone"},
        {{"\\paginate(s){\\contents(depth: 2)\n\n"},
         {"\\paginate(s){\\contents(depth: 2)\n\n\\heading(level: 1){First}\n\n"},
         30,
         "another first heading"},
        {{"\\heading(level: 2){Part 11z}\n\n"}, {""}, 6, "the last heading gone"},
        {{"See also"}, {"\\heading(level: 1){Last}\n\nSee also"}, 16, "another last heading"},
        {{"\\heading(level: 2){Part 6z}\n\n", "\\heading(level: 2){Part 1}"},
         {"", "\\heading(level: 2){Part 6z}\n\n\\heading(level: 2){Part 1}"},
         18,
         "a heading moved before others"},
        {{"{Part 1}", "{Part 2}"}, {"{Part 2}", "{Part 1}"}, 8, "two titles in each other's place"},
        {{"\\contents(depth: 2)\n\n"},
         {"\\contents(depth: 2) After it.\n\n"},
         24,
         "words after it"},
        {{"After it."}, {"Afterz it."}, 2, "a letter in the words after it"},
        {{" Afterz it.\n\n"}, {"\n\n"}, 22, "the words after it gone"},
        {{"See also\n"}, {"See alsoz\n"}, 4, "a letter in the words before the other"},
        {{"See alsoz\n"}, {"See alsoz\n\n"}, 4, "a blank line before the other"},
        {{"See alsoz\n\n"}, {""}, 2, "the words before the other gone"},
        {{"contents(depth: 2)"}, {"contents(depth: 1)"}, 12, "fewer levels listed"},
        {{"contents(depth: 1)"}, {"contents(depth: 3)"}, 24, "more levels listed"},
        {{"contents(depth: 3)"}, {"contents(page-numbers: false)"}, 26, "no page numbers"},
        {{"\\contents(page-numbers: false)\n\n"}, {""}, 2, "the first contents gone"},
        {{"\\paginate(s){"}, {"\\paginate(s){\\contents\n\n"}, 26, "a contents of every level"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));

    /* The least level every entry indents from. */
    n = scope_append(text, sizeof(text), 0, "\\paginate(s){\\contents\n\n\\break(page)\n\n");
    n = scope_parts(text, sizeof(text), n, "2322132", 7);
    n = scope_append(text, sizeof(text), n, "End.}\n");
    static const scope_edit least[] = {
        {{"\\heading(level: 1){Part 4}\n\n"}, {""}, 14, "the only heading of the least level gone"},
        {{"\\heading(level: 2){Part 6}"}, {"\\heading(level: 1){Part 6}"}, 14, "one of it again"},
        {{"{Part 2}"}, {"{Part 2z}"}, 4, "a letter in a title below it"},
        {{"\\heading(level: 2){Part 0}\n\n"}, {""}, 4, "the first of a deeper level gone"},
    };
    CHECK(scope_edits(text, n, least, sizeof(least) / sizeof(*least)));

    /* The first and the only entry, in a list, a cell, a \block and a note. */
    static const char *const around[][2] = {
        {"", ""},
        {"\\block(start-indent: 12pt){Before.\n\n", "\n\nAfter.}"},
        {"\\list{\\item{One}\\item{Listing\n", "\nafter it}\\item{Two}}"},
        {"\\table{\\row{\\cell{", "} | b}\\row{c | d}}"},
        {"Noted\\footnote{Listing ", "}."},
        {"Noted\\endnote{Listing ", "}.\n\n\\endnotes"},
    };
    for (size_t a = 0; a < sizeof(around) / sizeof(*around); ++a)
    {
        n = scope_append(text, sizeof(text), 0, "\\paginate(s){Opening words.\n\n");
        n = scope_append(text, sizeof(text), n, around[a][0]);
        n = scope_append(text, sizeof(text), n, "\\contents");
        n = scope_append(text, sizeof(text), n, around[a][1]);
        n = scope_append(text, sizeof(text), n, "\n\n\\break(page)\n\n");
        n = scope_text(text, sizeof(text), n, "", "Paragraph", 6, "\n\n");
        n = scope_append(text, sizeof(text), n, "\\heading{Only}\n\nEnd.}\n");
        CHECK(n < sizeof(text));
        static const scope_edit first[] = {
            {{"Paragraph 3 has"}, {"Paragraph 3z has"}, 2, "a letter beside a contents of one"},
            {{"{Only}"}, {"{Onlyz}"}, 10, "a letter in its only title"},
            {{"\\heading{Onlyz}\n\n"}, {""}, 12, "its only heading gone"},
            {{"Paragraph 2 has"}, {"\\heading{New}\n\nParagraph 2 has"}, 12, "a first heading"},
            {{"Paragraph 4 has"}, {"\\heading(level: 2){Next}\n\nParagraph 4 has"}, 14, "a second"},
            {{"\\heading{New}\n\n"}, {""}, 10, "the first of two gone"},
            {{"Opening words."},
             {"\\heading{Opening words.}"},
             18,
             "a heading before the contents"},
        };
        CHECK(scope_edits(text, n, first, sizeof(first) / sizeof(*first)));
    }

    /* The figures of one kind, and the tables. */
    n = scope_append(text, sizeof(text), 0,
                     "\\document(first-indent: 12pt)\n\\paginate(s){"
                     "\\contents(\\figure(kind: plate), indent-next: false)\n\n"
                     "Not indented.\n\n\\contents(\\table)\n\nIndented.\n\n");
    for (size_t p = 0; p < 6; ++p)
    {
        n = scope_text(text, sizeof(text), n, "", "Paragraph", 1, "\n\n");
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "\\figure%s{\\caption{Picture %zu}}\n\n"
                              "\\table{\\caption{Rows %zu}\\row{a | b}\\row{c | d}}\n\n",
                              p % 3 == 2 ? "" : "(kind: plate)", p, p);
    }
    n = scope_append(text, sizeof(text), n, "End.}\n");
    CHECK(n < sizeof(text));
    static const scope_edit others[] = {
        {{"Not indented."}, {"Not indentedz."}, 2, "a letter after a contents of figures"},
        {{"Picture 1"}, {"Picture 1z"}, 4, "a letter in a caption it lists"},
        {{"Picture 2"}, {"Picture 2z"}, 2, "a letter in a caption of another kind"},
        {{"Rows 3"}, {"Rows 3z"}, 12, "a letter in a table's caption"},
        {{"\\figure{\\caption{Picture 2z}}"},
         {"\\figure(kind: plate){\\caption{Picture 2z}}"},
         16,
         "a figure of the kind it lists"},
        {{"\\figure(kind: plate){\\caption{Picture 4}}\n\n"}, {""}, 14, "a listed figure gone"},
        {{"Indented."},
         {"Indented.\n\n\\table{\\caption{New rows}\\row{a | b}\\row{c | d}}"},
         0,
         "a table before those listed"},
        {{"indent-next: false"}, {"indent-next: true"}, 10, "the text after it indented"},
        {{"Not indentedz.\n\n"}, {""}, 2, "nothing between two contents"},
    };
    CHECK(scope_edits(text, n, others, sizeof(others) / sizeof(*others)));
    puts("PASS a contents' entries are made again one by one, as what they list changes");
    return true;
}

/* What a place hands on is read by what follows it, whose own bytes an edit before it leaves: a
 * paragraph made a heading unindents the next one, a break at a paragraph's end is taken by the
 * next, and a paragraph written directly after a list or a block goes on from what stands before
 * that, or from none, free objects between a heading and a paragraph hiding neither from the other.
 * A line or a space put before a paragraph moves the place it begins at. */
static bool what_follows_a_change_is_made_again(void)
{
    static char text[32 * 1024];
    size_t n = scope_append(text, sizeof(text), 0,
                            "\\style(basic, first-indent: 1em)\n\\document(style: basic)\n"
                            "\\paginate(s){");
    n = scope_text(text, sizeof(text), n, "", "Plain", 12, "\n\n");
    n = scope_append(text, sizeof(text), n,
                     "Lead words here.\n\\list{\\item{One}\\item{Two}}\nGoes on after a list.\n\n"
                     "Lead to a block.\n\\block{Boxed words.}\nGoes on after a block.\n\n"
                     "\\heading{Over objects}\n\n" FREE_OBJECT "\n\n" FREE_OBJECT "\n\n" FREE_OBJECT
                     "\n\nUnder objects.\n\nEnd.}\n");
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Plain 3 has"}, {"\\heading{Plain 3} Now has"}, 2, "a heading before words"},
        {{"\\heading{Plain 3} Now has"}, {"Plain 3 has"}, 1, "that heading gone"},
        {{"Plain 5 has enough words to wrap across the line, and more."},
         {"\\heading{Plain 5}"},
         2,
         "a paragraph made a heading"},
        {{"Plain 6 has"}, {"Plain 6z has"}, 1, "a letter after a heading"},
        {{"\\heading{Plain 5}"},
         {"\\heading(indent-next: true){Plain 5}"},
         2,
         "a heading that unindents nothing"},
        {{"\\heading(indent-next: true){Plain 5}"},
         {"\\heading{Plain 5}"},
         2,
         "one that unindents the next paragraph"},
        {{"\\heading{Plain 5}"}, {"Plain 5 again."}, 2, "that heading made a paragraph"},
        {{"more.\n\nPlain 7"},
         {"more.\\break(page)\n\nPlain 7"},
         8,
         "a break at a paragraph's end"},
        {{"Plain 7 has"}, {"Plain 7z has"}, 1, "a letter after a break"},
        {{"more.\\break(page)\n\nPlain 7"}, {"more.\n\nPlain 7"}, 4, "that break gone"},
        {{"\\item{One}"}, {"\\item{Once}"}, 5, "a letter in a list words lead to"},
        {{"Goes on after a list"}, {"Going on after a list"}, 1, "letters after that list"},
        {{"Boxed words."}, {"Boxed word."}, 2, "a letter in a block words follow"},
        {{"Goes on after a block"}, {"Going on after a block"}, 1, "letters after that block"},
        {{"Lead words here."}, {"\\heading{Lead}"}, 6, "a heading before a list"},
        {{"\\heading{Lead}"},
         {"\\heading(indent-next: true){Lead}"},
         5,
         "a heading before a list that unindents nothing"},
        {{"\\heading(indent-next: true){Lead}"}, {"Lead words here."}, 6, "words before a list"},
        {{"\\list{\\item{On"}, {"\n\\list{\\item{On"}, 6, "a blank line before the list"},
        {{"\n\n\\list{\\item{On"}, {"\n\n    \\list{\\item{On"}, 6, "that list indented"},
        {{"here.\n\n    \\list"},
         {"here.\n\n\\heading(indent-next: true){Led}\n\n    \\list"},
         6,
         "a heading between words and an indented list"},
        {{"\\heading(indent-next: true){Led}\n\n    \\list"}, {"\\list"}, 6, "that heading gone"},
        {{"\n\\list{\\item{On"}, {"\\list{\\item{On"}, 6, "that blank line gone"},
        {{"Lead to a block."},
         {"\\heading(indent-next: true){Led}"},
         3,
         "a heading before a block that unindents nothing"},
        {{"\\heading(indent-next: true){Led}"}, {"Lead to a block."}, 3, "words before a block"},
        {{"\\heading{Over objects}"},
         {"\\heading(indent-next: true){Over objects}"},
         5,
         "a heading over free objects that unindents nothing"},
        {{"\\heading(indent-next: true){Over objects}"},
         {"\\heading{Over objects}"},
         5,
         "one that unindents the words under them"},
        {{"Boxed word."}, {"\\break(page)"}, 4, "a break alone in a block"},
        {{"{\\break(page)"}, {"{Boxed word."}, 4, "words in it again"},
        {{"\\block{Boxed word.}"}, {"\\heading{Boxed word.}"}, 3, "a block made a heading"},
        {{"\\heading{Boxed word.}"}, {"\\block{Boxed word.}"}, 3, "that heading made a block"},
        {{"Plain 9 has"}, {"\nPlain 9 has"}, 1, "a line before a paragraph"},
        {{"Plain 10 has"}, {" Plain 10 has"}, 1, "a space before a paragraph"},
        {{" Plain 10 has"}, {"Plain 10 has"}, 1, "that space gone"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS what stands after an edit is made again where it reads what the edit changed");
    return true;
}

#undef FREE_OBJECT

/* A \\block, a quotation or an item that shows nothing has one empty paragraph, whether its braces
 * hold nothing, a line end or blanks alone: put before a block, before a list, at the text's start
 * and end and inside another block, and taken out again. */
static bool empty_bodies_come_and_go(void)
{
    static char text[16 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){First words.\n\n");
    n = scope_text(text, sizeof(text), n, "", "Plain", 6, "\n\n");
    n = scope_append(text, sizeof(text), n,
                     "    \\block{Boxed words.}\n\nWords between.\n\n"
                     "\\list{\\item{One}\\item{Two}}\n\nLast words.}\n");
    CHECK(n < sizeof(text));
#define EMPTY "\\block(align: start){\n}"
#define BLANKS "\\block(align: start){\n   }"
    static const scope_edit edits[] = {
        {{"s){First"}, {"s){" EMPTY "\n\nFirst"}, 2, "an empty block at the text's start"},
        {{EMPTY}, {BLANKS}, 1, "blanks typed in it"},
        {{BLANKS}, {EMPTY}, 1, "those blanks gone"},
        {{EMPTY "\n\nFirst"}, {"First"}, 1, "that block gone"},
        {{"\n\n    \\block{Boxed"},
         {"\n\n" EMPTY "\n\n    \\block{Boxed"},
         3,
         "an empty block before a block"},
        {{EMPTY "\n\n    "}, {BLANKS "\n\n    "}, 1, "blanks in that before a block"},
        {{BLANKS "\n\n    "}, {"    "}, 1, "a block of blanks before a block gone"},
        {{"\n\n    \\block{Boxed"},
         {"\n\n" BLANKS "\n\n    \\block{Boxed"},
         3,
         "a block put round blanks before a block"},
        {{BLANKS "\n\n    "}, {EMPTY "\n\n    "}, 1, "its blanks gone"},
        {{EMPTY "\n\n    "}, {"    "}, 1, "an empty block before a block gone"},
        {{"{Boxed"}, {"{" BLANKS "\n\nBoxed"}, 2, "a block of blanks in a block"},
        {{BLANKS "\n\nBoxed"}, {"Boxed"}, 1, "that block gone"},
        {{"{Boxed words.}"}, {"{ }"}, 1, "a block's words made a blank"},
        {{"{ }"}, {"{\\quote{ }}"}, 1, "a quotation round that blank"},
        {{"{\\quote{ }}"}, {"{}"}, 1, "the quotation gone"},
        {{"\\block{}"}, {"\\block{Boxed words.}"}, 2, "the block's words again"},
        {{"\\list{\\item{One"}, {EMPTY "\n\n\\list{\\item{One"}, 5, "an empty block before a list"},
        {{EMPTY "\n\n\\list"}, {BLANKS "\n\n\\list"}, 1, "blanks in that before a list"},
        {{BLANKS "\n\n\\list"}, {"\\list"}, 4, "that block before a list gone"},
        {{"\\item{One}"}, {"\\item{One}\\item{ }"}, 6, "an item of a blank"},
        {{"\\item{ }"}, {"\\item{}"}, 2, "that item without it"},
        {{"\\item{}"}, {""}, 4, "that item gone"},
        {{"Last words.}"}, {"Last words.\n\n" EMPTY "}"}, 3, "an empty block at the text's end"},
        {{EMPTY "}"}, {BLANKS "}"}, 2, "blanks in that at the end"},
        {{"\n\n" BLANKS "}"}, {"}"}, 2, "the block at the end gone"},
    };
#undef BLANKS
#undef EMPTY
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS a block, a quotation or an item holding nothing or blanks alone has its empty "
         "paragraph wherever it is put, and leaves none where it is taken out");
    return true;
}

/* An item put before others moves each later number, and no chunk but its own is made again for it,
 * whether a marker then has digits set closer, as an 11 is, or others that are not. A marker that
 * ends before another on its line moves with what that one shows. */
static bool markers_show_their_numbers(void)
{
    static char text[64 * 1024];
    size_t n = scope_append(text, sizeof(text), 0, "\\paginate(s){\\list(kind: numbered){\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Item", 24, "}\n");
    n = scope_append(text, sizeof(text), n,
                     "\\item{\\list(kind: numbered, numbering: \"{n}.\", start: 10){\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Inner", 4, "}\n");
    n = scope_append(text, sizeof(text), n, "}}\n");
    n = scope_text(text, sizeof(text), n, "\\item{", "Last", 90, "}\n");
    n = scope_append(text, sizeof(text), n, "}\n}\n");
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"\\item{Item 0 has"},
         {"\\item{New.}\n\\item{Item 0 has"},
         8,
         "an item before the others"},
        {{"\\item{Item 0 has"}, {"\\item{New.}\n\\item{Item 0 has"}, 8, "another"},
        {{"\\item{New.}\n\\item{New.}"}, {"\\item{New.}"}, 8, "one of them taken away"},
        {{"\\item{Item 9 has"}, {"\\item{New.}\n\\item{Item 9 has"}, 8, "one before the eleventh"},
        {{"start: 10"}, {"start: 11"}, 0, "a narrower number right of another"},
        {{"start: 11"}, {"start: 12"}, 0, "a wider one"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS an item before others moves their numbers and makes no marker again");
    return true;
}

static bool walks_go_on_inside_open_scopes(void)
{
    return lists_go_on_inside() && constructs_go_on_however_written() && blocks_go_on_inside() &&
           notes_go_on_inside() && free_objects_go_on_inside() && contents_go_on_inside() &&
           what_follows_a_change_is_made_again() && empty_bodies_come_and_go() &&
           markers_show_their_numbers();
}

#endif
