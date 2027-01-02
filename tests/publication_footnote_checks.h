#ifndef LITRYN_PUBLICATION_FOOTNOTE_CHECKS_H
#define LITRYN_PUBLICATION_FOOTNOTE_CHECKS_H
/* Included by test_publication_locality.c after its sessions and sources: footnotes and the pages
 * that hold them, followed through edits (LANGUAGE §8). */

/* Many footnoted paragraphs over several pages: each body's plan is kept until an edit reaches it
 * and the text's plans are placed afresh under the notes (position-free), each page matching
 * while its items only moved. Three sessions (open_three) agree with each other and with
 * cold at every edit: inside a note, outside one, a paragraph growing a line, a note added and one
 * deleted, a note growing; then seeded random edits in two columns whose notes carry. */
static bool footnoted_pages_follow_edits(void)
{
    char text[16384];
    size_t n =
        (size_t)snprintf(text, sizeof(text),
                         "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
                         "\\paginate(a,footnote-space:0pt,width:3in,height:2.55in,margin:0.25in){");
    for (size_t k = 0; k < 16; ++k)
    {
        n += (size_t)snprintf(
            text + n, sizeof(text) - n,
            "Paragraph %zu has words enough to wrap across a line or two\\footnote{"
            "Note %zu, a remark at the foot.} of its page.\n\n",
            k, k);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
    CHECK(n < sizeof(text));
    session t[3];
    CHECK(open_three(t, text, n, false));

    /* Paragraphs the reusing session composes (SIZE_MAX: the marks after a note added or
     * deleted are numbered again, their paragraphs composed again), a body once, and whether pages
     * after the edit match the last publication. A page's notes stand after all the
     * text, so an edit in a note, or one before a page's notes but after its text, moves its
     * notes alone, and placement needs to account for both ranges. */
    static const struct
    {
        const char *from, *to;
        size_t composed;
        bool taken;
    } edits[] = {{"Note 3,", "Note three,", 1, false},
                 {"Paragraph 5 has", "Paragraph five has", 1, true},
                 {"Paragraph 0 has words",
                  "Paragraph 0 has words, a good many more of them than before,", 1, true},
                 {"Paragraph 9 has", "Paragraph 9\\footnote{Added.} has", SIZE_MAX, false},
                 {"\\footnote{Note 12, a remark at the foot.}", "", SIZE_MAX, false},
                 {"Note 14, a remark",
                  "Note 14, a remark that runs on over a line or two more than it did,", 1, false}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, "footnoted pages"));
        size_t plans[2] = {0}, pages[3] = {0};
        CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2 &&
              reuse_tuple(t[0].s, "pageReuse", pages, 3) == 3);
        const bool composed = edits[e].composed == SIZE_MAX || plans[1] == edits[e].composed;
        if (!composed || pages[0] < 4 || (edits[e].taken && !pages[2]))
            fprintf(stderr,
                    "footnoted pages \"%s\": %zu plans found, %zu composed; %zu pages, %zu "
                    "matched, %zu taken\n",
                    edits[e].from, plans[0], plans[1], pages[0], pages[1], pages[2]);
        CHECK(composed && pages[0] >= 4 && (!edits[e].taken || pages[2]));
    }
    CHECK(close_three(t));

    /* Two columns whose long notes carry; random edits growing and shrinking text and notes,
     * adding and deleting notes. */
    n = (size_t)snprintf(
        text, sizeof(text),
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,width:4in,height:3in,margin:0.25in,columns:2,gutter:0.2in){");
    for (size_t k = 0; k < 18; ++k)
    {
        n += (size_t)snprintf(
            text + n, sizeof(text) - n,
            "Paragraph %zu has words enough to wrap across a line or two\\footnote{Note %zu, %s.} "
            "of its column.\n\n",
            k, k,
            k % 5 == 2 ? "a long remark that runs on over several lines of the foot, more than a "
                         "column's area holds beside its text, so that it carries on"
                       : "a remark");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
    CHECK(n < sizeof(text));
    CHECK(open_three(t, text, n, false));
    litryn_u64 seed = 0x2545f4914f6cdd1du;
    size_t made = 0;
    for (size_t step = 0; step < 40; ++step)
    {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        const size_t k = (size_t)(seed >> 8) % 18;
        char from[96], to[160];
        switch ((seed >> 40) % 5)
        {
            case 0: /* Text grows. */
                snprintf(from, sizeof(from), "Paragraph %zu has", k);
                snprintf(to, sizeof(to), "Paragraph %zu, with some words more, has", k);
                break;
            case 1: /* A note grows. */
                snprintf(from, sizeof(from), "Note %zu,", k);
                snprintf(to, sizeof(to), "Note %zu, and a few words more to set at its foot,", k);
                break;
            case 2: /* Text or a note shrinks. */
                snprintf(from, sizeof(from), "%s",
                         k % 2 ? ", with some words more,"
                               : ", and a few words more to set at its foot,");
                snprintf(to, sizeof(to), "%s", k % 2 ? "" : ",");
                break;
            case 3: /* A note is added. */
                snprintf(from, sizeof(from), "Paragraph %zu has words", k);
                snprintf(to, sizeof(to), "Paragraph %zu has\\footnote{Added %zu.} words", k, step);
                break;
            default: /* An added note is deleted, whole. */
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(t[0].s, &length);
                const size_t at = offset_of(t[0].s, "\\footnote{Added");
                size_t end = at;
                while (end < length && bytes[end] != '}')
                    ++end;
                if (at == SIZE_MAX || end == length || end + 1 - at >= sizeof(from))
                    continue;
                memcpy(from, bytes + at, end + 1 - at);
                from[end + 1 - at] = 0;
                to[0] = 0;
                break;
            }
        }
        if (offset_of(t[0].s, from) == SIZE_MAX)
            continue;
        CHECK(edit_all(t, 3, from, to, "footnoted columns"));
        ++made;
    }
    CHECK(made >= 20);
    CHECK(close_three(t));
    puts("PASS footnoted pages follow edits inside and outside notes and random edits in carried "
         "columns, with plans and page reuse on, verified and off, each equal to cold");
    return true;
}

/* The marks of a long paragraph's notes, rows apart in it, are numbered again where a note before
 * it comes or goes. A mark of the same width is read as it was, so the paragraph's plan is found,
 * also where its first line has a style of its own: only the paragraph edited and its new notes are
 * composed. Three sessions agree with each other and with cold. */
static bool long_paragraphs_marks_are_numbered_again(void)
{
    static const char *const words[] = {"harbour", "nets",  "at",    "quiet", "a",
                                        "gulls",   "boats", "early", "tides", "morning"};

    static const struct
    {
        const char *from, *to;
        size_t composed;
    } edits[] = {{"One.", "One.\\footnote{Early.}", 2},
                 {"\\footnote{Early.}", "", 1},
                 {"One.", "One.\\footnote{Early.}\\footnote{Then.}", SIZE_MAX}};

    static char text[32768];
    for (size_t styled = 0; styled < 2; ++styled)
    {
        size_t n = (size_t)snprintf(
            text, sizeof(text),
            "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
            "\\style(opening, italic: true)\n"
            "\\paginate(a, width: 5in, height: 7in, margin: 0.5in){One.\n\n\\block%s{",
            styled ? "(first-line-style: opening)" : "");
        litryn_u32 seed = 1; /* Words that do not repeat. */
        for (size_t w = 0; w < 8 * 120; ++w)
        {
            seed = seed * UINT32_C(1103515245) + 12345;
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", w ? " " : "",
                                  words[(seed >> 16) % 10]);
            if (w % 120 == 60)
            {
                n += (size_t)snprintf(text + n, sizeof(text) - n, "\\footnote{Note %zu.}", w / 120);
            }
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n\nThe end.\n}\n");
        CHECK(n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, n, false));
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            CHECK(edit_all(t, 3, edits[e].from, edits[e].to, "a long paragraph's marks"));
            size_t plans[2] = {0};
            CHECK(reuse_tuple(t[0].s, "planReuse", plans, 2) == 2);
            if (edits[e].composed != SIZE_MAX && plans[1] != edits[e].composed)
            {
                fprintf(stderr, "marks, styled %zu, edit %zu: %zu plans found, %zu composed\n",
                        styled, e, plans[0], plans[1]);
                CHECK(false);
            }
        }
        CHECK(close_three(t));
    }
    puts("PASS the marks in a long paragraph are numbered again and its lines kept");
    return true;
}

/* A note put in pages before a paragraph makes the numbers it shows one higher: as wide as they
 * were, so it breaks as it did and keeps the search of its first text. Taking the note out again
 * gives it the numbers that search read, and with a change of its last words the lines before them
 * are found there; the lines it showed in between had the others. Each step is equal to cold: in
 * marks, whose digits are read where they are shown, and in slanted Source Sans 3, whose 0 is
 * narrower than the other digits, so that a paragraph's text holds each it shows. */
static bool lines_found_again_show_their_numbers(void)
{
    static const char *const words[] = {"harbour", "nets",  "at",    "quiet", "a",
                                        "gulls",   "boats", "early", "tides", "morning"};

    static const struct
    {
        const char *from[2], *to[2];
        size_t count;
    } steps[] = {{{"One."}, {"One.\\footnote{New.}"}, 1},
                 {{"\\footnote{New.}", "in 1987"}, {"", "in 1986"}, 2},
                 {{"One."}, {"One.\\footnote{New.}"}, 1},
                 {{"\\footnote{New.}", "in 1986"}, {"", "in 1987"}, 2}};

    static const char *const families[] = {"Tinos", "Source Sans 3"};
    static const char *const numbers[] = {"\\footnote{A note.}",
                                          " \\emph{\\ref(n)} \\emph{\\ref(m)}"};
    static char text[24576];
    litryn_font_resource *const faces = session_families_open(families + 1, 1);
    CHECK(faces);
    for (size_t count = 200; count <= 1600; count *= 2)
    {
        for (size_t f = 0; f < 2; ++f)
        {
            size_t n =
                (size_t)snprintf(text, sizeof(text),
                                 "\\document(font-family: \"%s\")\n"
                                 "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
                                 "\\paginate(a, width: 5in, height: 7in, margin: 0.5in){One. "
                                 "Two\\footnote(n){Another.} and three\\footnote(m){One more.}.}\n"
                                 "\\paginate(b, width: 5in, height: 7in, margin: 0.5in){It begins",
                                 families[f]);
            litryn_u32 seed = 1; /* Words that do not repeat. */
            for (size_t w = 0; w < count; ++w)
            {
                seed = seed * UINT32_C(1103515245) + 12345;
                n += (size_t)snprintf(text + n, sizeof(text) - n, " %s%s", words[(seed >> 16) % 10],
                                      w % (count / 5) == 10 ? numbers[f] : "");
            }
            n += (size_t)snprintf(text + n, sizeof(text) - n, " in 1987.\n\nThe end.\n}\n");
            CHECK(n < sizeof(text));
            session t[3];
            CHECK(open_three(t, text, n, false));
            for (size_t e = 0; e < sizeof(steps) / sizeof(*steps); ++e)
            {
                CHECK(edits_all(t, 3, steps[e].from, steps[e].to, steps[e].count, "a note before"));
            }
            CHECK(close_three(t));
        }
    }
    session_families_close(faces);
    puts("PASS lines found again in a paragraph's search show the numbers their notes have now");
    return true;
}

/* Footnotes (LANGUAGE §8) at the foot of their reference's column: a body grows and splits
 * into the next column, a reference moves across a column's end, a note is added and another
 * deleted, the text grows a page; each equal to cold. */
static bool footnotes_follow_edits(void)
{
    static const char text[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:4pt,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0."
        "2in){"
        "One two three four five six seven eight nine ten\\footnote{First note.} eleven twelve "
        "thirteen fourteen.\n\n"
        "Fifteen sixteen seventeen eighteen nineteen twenty\\footnote{Second.} twenty-one.\n\n"
        "Last words of the text.\\footnote{Third note.}\n}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));
    CHECK(proof_equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } steps[] = {{"First note.", "First note, now longer, so that it runs on over several lines "
                                 "and has to split into the next column's foot."},
                 {"One two", "Zero, then one two"},
                 {"Fifteen", "Fifteen and a few words more so the reference moves on, fifteen"},
                 {"twenty-one.", "twenty-one\\footnote{Added.}."},
                 {"\\footnote{Second.}", ""},
                 {"Last words", "Last words of a text that grows by a sentence or two, and then "
                                "some more, until a page more holds it; last words"},
                 {"First note, now longer, so that it runs on over several lines and has to "
                  "split into the next column's foot.",
                  "Short."},
                 /* The last note carried past the text's last column, onto a page of its own. */
                 {"Third note.",
                  "Third note, which runs on and on: a long remark that needs more lines than "
                  "the last column's foot can hold, so that the rest of it goes on at the foot of "
                  "the next column and then of the next page, which holds nothing else but the "
                  "end of this note, carried there in order, line by line, as it is written."},
                 {"which runs on and on", "which stops"}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        const size_t at = offset_of(t.s, steps[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(steps[k].from), steps[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* With a drop cap, keeps, spacing and a list in a note, each edit equal to cold. */
    static const char kept[] =
        "\\style(base,leading:14pt,space-before:4pt,space-after:2pt,orphans:2,widows:2)\n"
        "\\style(capped,base:base,drop-cap:2)\n"
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:6pt,width:3in,height:3.2in,margin:0.25in,columns:2,gutter:0."
        "2in){"
        "\\block(capped){Capped words that run on\\footnote{A note on the capped words.} for "
        "two lines or more.}\n\n"
        "\\block(base){One two three four five six seven eight nine ten eleven twelve\\footnote{"
        "A list:\n\n\\list{\\item{one}\\item{two}}} thirteen fourteen fifteen sixteen.}\n}\n";
    CHECK(session_open(&t, kept, sizeof(kept) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } more[] = {{"A note on the capped words.",
                 "A note on the capped words, which goes on long enough to need more lines than "
                 "the column's foot can give it."},
                {"One two", "Zero, one two"},
                {"\\item{two}", "\\item{two}\\item{three}\\item{four}"}};

    for (size_t k = 0; k < sizeof(more) / sizeof(*more); ++k)
    {
        const size_t at = offset_of(t.s, more[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(more[k].from), more[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* In columns that balance: the balanced height holds each column's text and its notes. */
    static const char balanced[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:4pt,width:3in,height:3.2in,margin:0.25in,columns:2,gutter:0."
        "2in,"
        "column-balance:true){One two three four five six seven eight\\footnote{A note.} nine "
        "ten eleven twelve thirteen fourteen fifteen sixteen seventeen.\n\nEighteen nineteen "
        "twenty.\\footnote{Second note.}\n}\n";
    CHECK(session_open(&t, balanced, sizeof(balanced) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } balancing[] = {{"A note.", "A note that is longer, so that it takes several lines of the "
                                 "small type at the foot of the first column."},
                     {"twenty.", "twenty, twenty-one, twenty-two and twenty-three."},
                     {"Second note.", "Second."}};

    for (size_t k = 0; k < sizeof(balancing) / sizeof(*balancing); ++k)
    {
        const size_t at = offset_of(t.s, balancing[k].from);
        CHECK(at != SIZE_MAX &&
              session_edit(&t, at, at + strlen(balancing[k].from), balancing[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* From a table's cells: each row's notes at the foot of the column holding the row, the
     * header row's once, under its first occurrence; rows moving across a column's end. */
    static const char table[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:4pt,width:5in,height:3in,margin:0.25in,columns:2,gutter:0.2in)"
        "{Before.\n\n"
        "\\table(header-rows:1){\\row{Name\\footnote{Names as written.} | Count}\n"
        "\\row{Alpha | 1}\n\\row{Beta\\footnote{On Beta.} | 2}\n\\row{Gamma | 3}\n"
        "\\row{Delta | 4}\n\\row{Epsilon | 5\\footnote{Five.}}\n\\row{Zeta | 6}\n"
        "\\row{Eta | 7}\n\\row{Theta | 8}\n\\row{Iota | 9}\n\\row{Kappa | 10}\n"
        "\\row{Lambda | 11\\footnote{Eleven.}}\n\\row{Mu | 12}}\n\nAfter.\n}\n";
    CHECK(session_open(&t, table, sizeof(table) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } rows[] = {{"Before.", "Before the table, a paragraph of a few lines that moves the rows "
                            "down, and with them their notes, across the column's end."},
                {"On Beta.", "On Beta, a note long enough to take more than one line of the "
                             "small type at the column's foot."},
                {"\\row{Gamma | 3}", "\\row{Gamma\\footnote{Gamma's.} | 3}"}};

    for (size_t k = 0; k < sizeof(rows) / sizeof(*rows); ++k)
    {
        const size_t at = offset_of(t.s, rows[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(rows[k].from), rows[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* From split lanes: a part's notes at the foot of the column holding the part. */
    static const char lanes[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\style(two, split: 2, split-gutter: 6pt)\n"
        "\\paginate(a,footnote-space:4pt,width:4in,height:2.6in,margin:0.25in,columns:2,gutter:0."
        "2in){Before the "
        "list.\n\n\\block(two){one\\newline()two\\footnote{On two.}\\newline()three\\newline()"
        "four\\newline()five\\newline()six\\newline()seven\\newline()eight\\footnote{On "
        "eight.}\\newline()nine\\newline()ten\\newline()eleven\\newline()twelve\\newline()"
        "thirteen\\newline()fourteen\\newline()fifteen\\newline()sixteen\\newline()seventeen"
        "\\newline()eighteen\\footnote{On eighteen.}}\n\nAfter.\n}\n";
    CHECK(session_open(&t, lanes, sizeof(lanes) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } laned[] = {{"Before the list.", "Before the list, a paragraph of more lines that moves the "
                                      "lanes down and splits them across the column's end."},
                 {"On two.", "On two, a note long enough for a second line or a third."},
                 {"\\footnote{On eight.}", ""}};

    for (size_t k = 0; k < sizeof(laned) / sizeof(*laned); ++k)
    {
        const size_t at = offset_of(t.s, laned[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(laned[k].from), laned[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* Under span bands: a spanning paragraph's notes at the foot of the first column under its
     * band, a band of columns closed by a span holding its notes at its own foot. */
    static const char spans[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\style(wide, span: all, font-size: 16pt, leading: 20pt)\n"
        "\\paginate(a,footnote-space:4pt,width:4.5in,height:4in,margin:0.25in,columns:2,gutter:0."
        "2in){"
        "\\block(wide){A spanning title\\footnote{The title's note.}}\n\n"
        "The first paragraph under the title, with a note\\footnote{In the columns.} of its own "
        "and a few lines more.\n\nThe second paragraph has more words to fill the columns, "
        "and a note\\footnote{Another note.} too.\n\n"
        "\\block(wide){A second heading\\footnote{The second heading's note.}}\n\n"
        "After the second heading, more text, with one more note\\footnote{The last note.}.\n}\n";
    CHECK(session_open(&t, spans, sizeof(spans) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } spanned[] = {{"The title's note.", "The title's note, long enough now to take a second "
                                         "and a third line of the small type."},
                   {"The first paragraph", "Before it a sentence more. The first paragraph"},
                   {"\\footnote{Another note.}", ""}};

    for (size_t k = 0; k < sizeof(spanned) / sizeof(*spanned); ++k)
    {
        const size_t at = offset_of(t.s, spanned[k].from);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen(spanned[k].from), spanned[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* From a cell spanning rows, its notes with those rows' as one; and from a table that spans
     * the frame's columns, its notes under its band. */
    static const char spanned_rows[] =
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:4pt,width:5in,height:3in,margin:0.25in,columns:2,gutter:0.2in)"
        "{Before.\n\n"
        "\\table(header-rows:1){\\row{Boat | Crew}\n\\row{\\cell(row-span: 3){Curlew"
        "\\footnote{The oldest boat.}} | Ada}\n\\row{Ben\\footnote{Stroke.}}\n\\row{Cai}\n"
        "\\row{Gull | Dee}\n\\row{Tern | Eve\\footnote{Coach.}}\n\\row{Wren | Fay}\n"
        "\\row{Kite | Gil}\n\\row{Swan | Hal}}\n\nAfter.\n}\n"
        "\\paginate(b,width:5in,height:3in,margin:0.25in,columns:2,gutter:0.2in){Before, in "
        "two columns.\n\n\\table(span: all){\\row{Boat | Crew | Note}\n\\row{Curlew"
        "\\footnote{Oldest.} | Ada | One}}\n\nAfter, with a note\\footnote{Below.}.\n}\n";
    CHECK(session_open(&t, spanned_rows, sizeof(spanned_rows) - 1, true, 0));
    CHECK(equals_cold(t.s, &t.report));

    static const struct
    {
        const char *from, *to;
    } spanning[] = {{"The oldest boat.", "The oldest boat, built in 1911 and rebuilt twice since "
                                         "then, a note of several lines."},
                    {"Before.", "Before the table, a paragraph that moves its rows down, and the "
                                "rows a cell spans with them."},
                    {"Oldest.", "The oldest, a longer note under the table's band."}};

    for (size_t k = 0; k < sizeof(spanning) / sizeof(*spanning); ++k)
    {
        const size_t at = offset_of(t.s, spanning[k].from);
        CHECK(at != SIZE_MAX &&
              session_edit(&t, at, at + strlen(spanning[k].from), spanning[k].to));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(proof_equals_cold(t.s, &t.report));
    }
    session_close(&t);
    /* On the last page, below paragraphs across the columns that grow by a line: the last line's
     * note finds no room below it any more, and both wait for a page as high as this one. */
    for (int height = 90; height <= 126; height += 4)
    {
        char foot[400];
        const int length = snprintf(
            foot, sizeof(foot),
            "\\paginate(a,footnote-space:4pt,width:4in,height:%dpt,margin:0.25in,columns:2,"
            "gutter:0.2in,column-balance:true){\\block(span: all){One.}\n\n"
            "\\block(span: all){Two.}\n\nThe\\footnote{A note.} last words.\n}\n",
            height);
        CHECK(session_open(&t, foot, (size_t)length, true, 0));
        CHECK(equals_cold(t.s, &t.report));
        const size_t at = offset_of(t.s, "One.") + 4;
        CHECK(session_edit(&t, at, at, "\n\nMore."));
        CHECK(equals_cold(t.s, &t.report));
        CHECK(session_edit(&t, at, at + 7, ""));
        CHECK(equals_cold(t.s, &t.report));
        session_close(&t);
    }
    puts("PASS footnotes under edits: a body splitting, references crossing a column's end, a "
         "note added and deleted, a page more and back, a drop cap, keeps and a list in a note, "
         "balanced columns, table cells, split lanes, span bands, spanned rows and a spanning "
         "table; equal to cold");
    return true;
}

/* Where in a text a footnote's mark can stand, the paragraphs around it left out, and the text just
 * before the mark. */
static const char *const note_places[][3] = {
    {"a paragraph", "Words\\footnote{A note.} go on.", "Words"},
    {"a paragraph's end", "Words that end so.\\footnote{A note.}", "end so."},
    {"a heading, in the contents too", "\\contents\n\n\\heading(level: 1){Part\\footnote{A note.}}",
     "Part"},
    {"a cell", "\\table{\\row{Cell\\footnote{A note.} | b}\n\\row{c | d}}", "Cell"},
    {"a table's caption",
     "\\table(t){\\caption{Rows.\\footnote{A note.}}\\row{a | b}}\n\nSee \\ref(t).", "Rows."},
    {"a figure's caption",
     "\\figure(f){\\rectangle(width: 1in, height: 0.3in, fill: black)\n"
     "\\caption{A bar.\\footnote{A note.}}}\n\nSee \\ref(f).",
     "A bar."},
    {"a list's item", "\\list{\\item{One\\footnote{A note.}}\n\\item{Two}}", "One"},
    {"a quote", "\\quote{Quoted\\footnote{A note.} words.}", "Quoted"},
    {"a link", "\\link(\"https://example.org\"){Linked\\footnote{A note.} words}", "Linked"},
    {"a block", "\\block(space-before: 6pt){Set\\footnote{A note.} apart.}", "Set"},
    {"a text with endnotes", "Words\\endnote{Its end.} and\\footnote{A note.}\n\n\\endnotes",
     " and"},
};

/* Wherever a text's notes stand, a letter and a footnote added before them read the paragraphs they
 * change for the tagged structure, and those whose marks then have other numbers: every other
 * paragraph's is the last publication's, however long the text. So does a letter where a mark or a
 * link ends a paragraph, though the next may start with the same link. */
static bool notes_anywhere_read_their_paragraphs(void)
{
    enum
    {
        PARAGRAPHS = 48,
        READ = 40 /* A text with contents is read at each of its layouts. */
    };

    bool few = true;
    for (size_t k = 0; k < sizeof(note_places) / sizeof(*note_places); ++k)
    {
        char text[16 * 1024];
        size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s, width: 4in, height: 3in){");
        for (int p = 0; p < PARAGRAPHS; ++p)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "%sParagraph %d has enough words to wrap across the page%s.\n\n",
                                  p == 13 ? "\\link(\"https://example.net\"){This} " : "", p,
                                  p == 12 ? ", and \\link(\"https://example.net\"){this one}" : "");
            n += p == PARAGRAPHS / 2
                     ? (size_t)snprintf(text + n, sizeof(text) - n, "%s\n\n", note_places[k][1])
                     : 0;
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
        CHECK(n < sizeof(text));
        char marked[64];
        char letter[64];
        snprintf(marked, sizeof(marked), "%s\\footnote{A note", note_places[k][2]);
        snprintf(letter, sizeof(letter), "%sz\\footnote{A note", note_places[k][2]);
        const char *const edits[][3] = {
            {"a letter", "Paragraph 4 has", "Paragraph 4z has"},
            {"a letter before the mark", marked, letter},
            {"a letter in the note", "{A note.", "{A notez."},
            {"the end of a paragraph taken away", "this one}.", "this one}"},
            {"a letter before a link that ends a paragraph", "Paragraph 12 has",
             "Paragraph 12z has"},
            {"a letter after a link that starts one", "Paragraph 13 has", "Paragraph 13z has"},
            {"a footnote added", "Paragraph 6 has", "Paragraph 6\\footnote{Added.} has"},
            {"a letter in it", "Added.", "Addedz."},
            {"a letter past it", "Paragraph 40 has", "Paragraph 40z has"},
            {"a footnote more", "Paragraph 42 has", "Paragraph 42\\footnote{More.} has"},
            {"a footnote less", "\\footnote{Addedz.}", ""},
        };
        session t[3];
        CHECK(open_three(t, text, n, true));
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            CHECK(edit_all(t, 3, edits[e][1], edits[e][2], edits[e][0]));
            const size_t read = t[0].work.stage[LITRYN_STAGE_SEMANTICS].made;
            if (read > READ)
                fprintf(stderr, "%s, a note in %s: %zu paragraphs read\n", edits[e][0],
                        note_places[k][0], read);
            few = few && read <= READ;
        }
        CHECK(close_three(t));
    }
    CHECK(few);
    puts("PASS an edit's tagged structure is read for its own paragraphs and those whose marks it "
         "numbers again, wherever the text's notes stand and whatever ends a paragraph");
    return true;
}

/* A paragraph of a note of six takes more lines, and then as many as it had: its first, and one in
 * the middle. Those after it in its note move with it, and the notes after that one, each set from
 * its own top, stand as they stood: the walk over them reads as much with 5 after it as with 41.
 * Three sessions agree with each other and with cold. */
static bool notes_stand_after_a_longer_one(void)
{
    static const char *const words[] = {
        "a remark", "a remark that runs on over a line or two more than it did before"};
    static const unsigned parts[] = {0, 3};
    size_t walked[2][4] = {{0}};
    for (size_t many = 0; many < 2; ++many)
    {
        const size_t notes = many ? 42 : 6;
        char text[16384];
        size_t n = (size_t)snprintf(text, sizeof(text),
                                    "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
                                    "\\paginate(a, width: 3in, height: 4in, margin: 0.25in){"
                                    "Paragraph 0\\footnote{");
        for (unsigned part = 0; part < 6; ++part)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%sPart %u, a remark.",
                                  part ? "\n\n" : "", part);
        }
        for (size_t k = 1; k < notes; ++k)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "} of the text.\n\n%sParagraph %zu\\footnote{Note %zu.\n\n"
                                  "More of it.",
                                  k == 1 ? "\\break(page)\n\n" : "", k, k);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "} of the text.\n\nThe end.\n}\n");
        CHECK(n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, n, false));
        for (size_t e = 0; e < 4; ++e)
        {
            char from[128], to[128];
            snprintf(from, sizeof(from), "Part %u, %s.", parts[e / 2], words[e % 2]);
            snprintf(to, sizeof(to), "Part %u, %s.", parts[e / 2], words[1 - e % 2]);
            CHECK(edit_all(t, 3, from, to, "a note of six paragraphs"));
            /* It compares each note's lines with those it had. */
            walked[many][e] = t[0].work.stage[LITRYN_STAGE_COMPOSER].walked - notes;
        }
        CHECK(close_three(t));
    }
    for (size_t e = 0; e < 4; ++e)
    {
        if (walked[1][e] != walked[0][e] || walked[1][e] > 8)
        {
            fprintf(stderr, "edit %zu of a note: %zu read with 5 after it, %zu with 41\n", e,
                    walked[0][e], walked[1][e]);
            CHECK(false);
        }
    }
    puts("PASS the notes after one of several paragraphs stand where it takes other lines");
    return true;
}

/* A heading that has room at a page's foot, but not with the paragraph it is kept with, stands on
 * the next page with it. The paragraph gone, it stands at the foot, also where the paragraph was
 * the last before the footnotes, and with it back, on the next page. */
static bool headings_come_back_from_the_page_after(void)
{
    static const char *const headings[] = {
        "\\heading(level: 2){Last}", "\\heading(level: 2){Last}\n\n\\heading(level: 3){Lower}"};
    static const char behind[] = "\n\nThe tide went out past the bar and left the boats lying on "
                                 "their sides in the mud, and "
                                 "the gulls walked between them until the water came again.";
    for (size_t h = 0; h < 2; ++h)
    {
        size_t back = 0;
        for (size_t lines = 4; lines < 16; ++lines)
        {
            char text[2048];
            size_t n = (size_t)snprintf(text, sizeof(text),
                                        "\\paginate(a, width: 3in, height: 3in, margin: 0.25in){"
                                        "First\\footnote{A note.} words.");
            for (size_t k = 0; k < lines; ++k)
            {
                n += (size_t)snprintf(text + n, sizeof(text) - n, "\n\nLine %zu.", k);
            }
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\n\n%s%s\n}\n", headings[h], behind);
            CHECK(n < sizeof(text));
            session t[3];
            CHECK(open_three(t, text, n, false));
            size_t with[3] = {0}, without[3] = {0};
            CHECK(edit_all(t, 3, behind, "", "the paragraph behind a heading gone") &&
                  reuse_tuple(t[0].s, "pageReuse", without, 3) == 3);
            CHECK(edit_all(t, 3, NULL, NULL, "that undone") &&
                  reuse_tuple(t[0].s, "pageReuse", with, 3) == 3);
            back += without[0] < with[0];
            CHECK(close_three(t));
        }
        CHECK(back);
    }
    puts("PASS a heading stands at a page's foot again when the paragraph it went on with is gone");
    return true;
}

#endif
