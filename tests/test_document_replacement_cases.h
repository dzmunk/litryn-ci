#ifndef LITRYN_TEST_DOCUMENT_REPLACEMENT_CASES_H
#define LITRYN_TEST_DOCUMENT_REPLACEMENT_CASES_H

/* Independently specified original-coordinate splice and final source spelling.
 * Prefix/suffix are literal retained source, not projections from the planner. */
typedef struct document_replacement_case
{
    const char *prefix, *removed, *suffix, *inserted, *input;
    size_t first, start, last, end, post_offset, run, offset;
    unsigned marks; /* Strong=1, Emphasis=2 at the payload caret. */
} document_replacement_case;

static const document_replacement_case document_replacements[] = {
    {"One par", "agraph.\n\nAnother", " paragraph.", "X", "X", 0, 7, 1, 7, 1, 0, 8, 0},
    {"\\strong{One par", "agraph.}\n\n\\emph{Another", " paragraph.}", "X}\\emph{", "X", 0, 7, 1, 7,
     1, 0, 8, 1},
    {"One", " paragraph.\n\n\\blankline{}\n\nAnother", " paragraph.", "X", "X", 0, 3, 1, 7, 1, 0, 4,
     0},
    {"\\strong{ab", "cd}\n\nMiddle\n\n\\blankline{}\n\n\\blankline{}\n\nThird\n\n\\emph{ef", "gh}",
     "X}\\emph{", "X", 0, 2, 3, 2, 1, 0, 3, 1},
    {"\\strong{ab", "cd}\n\nef", "gh", "X}", "X", 0, 2, 1, 2, 1, 0, 3, 1},
    {"ab", "cd\n\n\\emph{ef}", "gh", "X", "X", 0, 2, 1, 2, 1, 0, 3, 0},
    {"\\emph{\\strong{ab", "cd}}\n\nef", "gh", "X}}", "X", 0, 2, 1, 2, 1, 0, 3, 3},
    {"\\strong{ab", "cd}\n\n\\emph{ef", "gh}", "X}\\emph{", "X", 0, 2, 1, 2, 1, 0, 3, 1},
    {"a", "\\strong{XX}\n\nYY", "b", "\\strong{X}", "X", 1, 0, 2, 2, 9, 1, 1, 1},
    {"\\strong{ab", "}XX\n\nYY", "cd", "}X", "X", 1, 0, 2, 2, 2, 1, 1, 0},
    {"", "One\n\n\\blankline{}\n\nTwo", "", "X", "X", 0, 0, 1, 3, 1, 0, 1, 0},
    {"", "\\strong{One}\n\n\\blankline{}\n\n\\emph{Two}", "", "\\strong{X}", "X", 0, 0, 1, 3, 9, 0,
     1, 1},
    {"\\blankline{}\n\na", "X\n\nY", "b\n\n\\blankline{}", "X", "X", 0, 1, 1, 1, 1, 0, 2, 0},
    {"a", "X\n\nY", "b", "hello", "hello", 0, 1, 1, 1, 5, 0, 6, 0},
    {"a", "X\n\nY", "b", "é", "é", 0, 1, 1, 1, 2, 0, 3, 0},
    {"a", "X\n\nY", "b", "λ", "λ", 0, 1, 1, 1, 2, 0, 3, 0},
    {"a", "X\n\nY", "b", "😀", "😀", 0, 1, 1, 1, 4, 0, 5, 0},
    {"a", "X\n\nY", "b", "👩‍💻", "👩‍💻", 0, 1, 1, 1, 11, 0, 12, 0},
    {"a", "X\n\nY", "b", "\\\\", "\\", 0, 1, 1, 1, 2, 1, 1, 0},
    {"a", "X\n\nY", "b", "\\{", "{", 0, 1, 1, 1, 2, 1, 1, 0},
    {"a", "X\n\nY", "b", "\\}", "}", 0, 1, 1, 1, 2, 1, 1, 0},
    {"a", "X\n\nY", "b", "*", "*", 0, 1, 1, 1, 1, 0, 2, 0},
    {"a", "X\n\nY", "b", "$", "$", 0, 1, 1, 1, 1, 0, 2, 0},
    {"a", "X\n\nY", "b", "//", "//", 0, 1, 1, 1, 2, 0, 3, 0},
    {"a", "X\n\nY", "b", "\\\\strong\\{x\\}", "\\strong{x}", 0, 1, 1, 1, 13, 5, 1, 0},
    {"a", "X\n\nY", "b", " ", " ", 0, 1, 1, 1, 1, 0, 2, 0},
    {"a", "X\n\nY", "b", " \\space{}", "  ", 0, 1, 1, 1, 9, 1, 1, 0},
    {"a", "X\n\nY", "b", " ", "\t", 0, 1, 1, 1, 1, 0, 2, 0},
    {"a ", "X\n\nY", " b", "\\space{}", " ", 0, 2, 1, 1, 8, 1, 1, 0},
    {"a\\space{}", "X\n\nY", "\\space{}b", "\\space{}", " ", 2, 0, 3, 1, 8, 2, 1, 0},
    {"\\strong{a", "X}\n\n\\emph{Y", "b}", " }\\emph{", " ", 0, 1, 1, 1, 1, 0, 2, 1},
    {"", "One\n\nTwo", "", "\\space{}", " ", 0, 0, 1, 3, 8, 0, 1, 0},
    {"1", "X\n\nY", ". item", "2", "2", 0, 1, 1, 1, 1, 0, 2, 0},
    {"/", "X\n\nY", "/", "/", "/", 0, 1, 1, 1, 1, 0, 2, 0},
    /* A typed hyphen is written as typed (at the root, a pair would refuse: a comment). */
    {"+", "X\n\nY", "+", "-", "-", 0, 1, 1, 1, 1, 0, 2, 0},
    {"/", "X\n\nY", "*", "X", "X", 0, 1, 1, 1, 1, 0, 2, 0},
    {"\\`", "X\n\nY", "\\$", "\\{", "{", 1, 0, 2, 1, 2, 1, 1, 0},
    {"a   ", "X\n\nY", " b", "Z", "Z", 2, 0, 3, 1, 1, 2, 1, 0},
    {"a\\newline{}", "X\n\nY", "b", "Z", "Z", 2, 0, 3, 1, 1, 2, 1, 0},
    {"🇦", "X\n\nY", "🇧", "Z", "Z", 0, 4, 1, 1, 1, 0, 5, 0},
    {"👩‍", "X\n\nY", "💻", "Z", "Z", 0, 7, 1, 1, 1, 0, 8, 0},
    {"a", "X\n\nY", "b", "é", "é", 0, 1, 1, 1, 3, 0, 4, 0},
    {"", "X\n\nY", "b", "́", "́", 0, 0, 1, 1, 2, 0, 2, 0},
    {"$", "X\n\nY", "$", "X", "X", 0, 1, 1, 1, 1, 0, 2, 0},
    {"\\strong{ab", "}\n\n\\emph{", "cd}", "X}\\emph{", "X", 0, 2, 1, 0, 1, 0, 3, 1},
    {"a", "X\n\nY", "b", "X\\newline{}Y", "X\nY", 0, 1, 1, 1, 12, 2, 1, 0},
};

/* A separator's endpoint Text and the first selected content's Text can differ.
 * These exact facts also distinguish invisible whitespace-only scope barriers. */
static const struct
{
    const char *source, *after, *insert;
    size_t first, offset, last, source_start, endpoint_owner_run, selected_side_run;
    size_t edit_start, removed, post, post_run, post_offset;
    bool strong;
    size_t end, source_end;
} document_replacement_boundaries[] = {
    {"Hello\n\\strong{ world}\n\nLater", "HelloXter", "X", 1, 0, 3, 5, 0, 1, 5, 20, 6, 0, 6, false,
     2, 25},
    {"Hello\n\\strong{ world}\n\nLater", "Hello\n\\strong{X}ter", "\\strong{X}", 1, 1, 3, 6, 0, 2,
     6, 19, 15, 2, 1, true, 2, 25},
    {"Hello\n\\strong{ world}\n\nLater", "Hello\n\\strong{X}ter", "\\strong{X}", 2, 0, 3, 15, 2, 2,
     6, 19, 15, 2, 1, true, 2, 25},
    {"Hello\n  \\strong{ world}\n\nLater", "Hello\n  \\strong{X}ter", "\\strong{X}", 1, 1, 3, 8, 0,
     2, 8, 19, 17, 2, 1, true, 2, 27},
    {"Hello \\strong{ world}\n\nLater", "Hello \\strong{X}ter", "\\strong{X}", 0, 6, 2, 6, 0, 1, 6,
     19, 15, 1, 1, true, 2, 25},
    {"Hello\\strong{ world}\n\nLater", "Hello\\strong{X}ter", "\\strong{X}", 1, 0, 2, 13, 1, 1, 5,
     19, 14, 1, 1, true, 2, 24},
    {"Hello \\strong{ }world\n\nLater", NULL, NULL, 0, 5, 2, 5, 0, 0, 0, 0, 0, 0, 0, false, 2, 25},
    {"Hello \\strong{ }world\n\nLater", NULL, NULL, 0, 6, 2, 6, 0, 1, 0, 0, 0, 0, 0, false, 2, 25},
    {"Hello\n\\strong{ } world\n\nLater", NULL, NULL, 1, 1, 3, 6, 0, 2, 0, 0, 0, 0, 0, false, 2,
     26},
    /* Partial supplier cuts must not expose hidden whitespace in another Text. */
    {"Hello\n\\strong{ world}\n\nLater", NULL, NULL, 1, 0, 1, 5, 0, 1, 0, 0, 0, 0, 0, false, 1, 6},
    {"Hello \\strong{ world}\n\nLater", NULL, NULL, 0, 5, 0, 5, 0, 0, 0, 0, 0, 0, 0, false, 6, 6},
    {"Hello\n  \\strong{ world}\n\nLater", NULL, NULL, 1, 0, 1, 5, 0, 1, 0, 0, 0, 0, 0, false, 1,
     8},

};

#endif
