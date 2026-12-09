#ifndef LITRYN_TEST_DOCUMENT_DELETION_CASES_H
#define LITRYN_TEST_DOCUMENT_DELETION_CASES_H

typedef struct document_deletion_case
{
    const char *before, *after;
    size_t first, start, last, end, post, run, offset;
    bool structural, marker, suffix;
} document_deletion_case;

static const document_deletion_case document_deletions[] = {
    {"One paragraph.\n\nAnother paragraph.", "One par paragraph.", 0, 7, 1, 7, 7, 0, 7, false,
     false, false},
    {"\\strong{One paragraph.}\n\n\\emph{Another paragraph.}",
     "\\strong{One par}\\emph{ paragraph.}", 0, 7, 1, 7, 15, 0, 7, false, false, false},
    {"One paragraph.\n\n\\blankline{}\n\nAnother paragraph.", "One paragraph.", 0, 3, 1, 7, 3, 0, 3,
     false, false, false},
    {"One paragraph.\n\nMiddle\n\n\\blankline{}\n\n\\blankline{}\n\nAnother paragraph.",
     "One paragraph.", 0, 3, 2, 7, 3, 0, 3, false, false, false},
    {"A\n\n\\blankline{}\n\n\\blankline{}\n\nB", "AB", 0, 1, 1, 0, 1, 0, 1, false, false, false},
    {"One\n\nAnother", "ther", 0, 0, 1, 3, 0, 0, 0, false, false, true},
    {"One\n\nAnother", "O", 0, 1, 1, 7, 1, 0, 1, false, false, false},
    {"One\n\nAnother", "\\blankline{}", 0, 0, 1, 7, 0, 0, 0, false, true, true},
    {"   One\n\nAnother   ", "   \\blankline{}   ", 0, 0, 1, 7, 3, 0, 0, false, true, true},
    {"One\n\n\\blankline{}\n\nAnother", "\\blankline{}", 0, 0, 2, 1, 0, 0, 0, true, true, true},
    {"One\n\nMiddle\n\nAnother", "OneAnother", 0, 1, 2, 0, 3, 0, 3, true, false, false},
    {"\\blankline{}\n\n\\blankline{}", "\\blankline{}", 0, 0, 1, 1, 0, 0, 0, true, true, true},
    {"One\n\n\\blankline{}\n\nAnother", "\\blankline{}\n\n\\blankline{}\n\nAnother", 0, 0, 1, 0, 0,
     0, 0, true, true, true},
    {"One\n\n\\blankline{}\n\nAnother", "One\n\n\\blankline{}\n\n\\blankline{}", 1, 1, 2, 1, 19, 2,
     0, true, true, true},
    {"1X\n\nY. item", "1. item", 0, 1, 1, 1, 1, 0, 1, false, false, false},
    {"1.\n\nitem", "1", 0, 1, 1, 4, 1, 0, 1, false, false, false},
    {"a X\n\nY b", "a \\space{}b", 0, 2, 1, 1, 2, 0, 2, false, false, false},
    {"a X\n\nY", "a\\space{}", 0, 2, 1, 1, 9, 1, 1, false, false, false},
    {"X\n\nY b", "\\space{}b", 0, 0, 1, 1, 0, 0, 0, false, false, true},
    {"\\strong{aX}\n\n\\emph{Yb}", "\\strong{a}\\emph{b}", 0, 1, 1, 1, 9, 0, 1, false, false,
     false},
    {"a\\space{}X\n\nY\\space{}b", "a\\space{}\\space{}b", 2, 0, 3, 1, 9, 1, 1, false, false,
     false},
    {"a\\newline{}X\n\nYb", "a\\newline{}b", 2, 0, 3, 1, 11, 1, 1, false, false, false},
    {"aX\n\nY\\newline{}b", "a\\newline{}b", 0, 1, 1, 1, 1, 0, 1, false, false, false},
    {"\\/X\n\nY/", "\\//", 1, 0, 2, 1, 2, 0, 1, false, false, false},
    {"a\\strong{b\\emph{cX}}\n\n\\strong{Y\\emph{d}e}f",
     "a\\strong{b\\emph{c}}\\strong{\\emph{d}e}f", 2, 1, 3, 1, 17, 2, 1, false, false, false},
    {"🇦🇧X\n\nY🇨", "🇦🇧🇨", 0, 8, 1, 1, 8, 0, 8, false, false, false},
};
#endif
