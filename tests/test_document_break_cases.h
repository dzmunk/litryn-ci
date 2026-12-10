/* Independent original-coordinate batches. The requested boundary replaces
 * `removed`; neither retained edge is reconstructed from a profile. */
typedef struct document_break_case
{
    const char *prefix, *removed, *suffix, *inserted;
    size_t first, start, last, end;
    unsigned left_marks, right_marks;
    bool left_empty, right_empty;
} document_break_case;

static const document_break_case document_breaks[] = {
    {"ab", "XX\n\nYY", "cd", "\n\n", 0, 2, 1, 2, 0, 0, false, false},
    {"\\strong{ab", "XX}\n\n\\emph{YY", "cd}", "}\n\n\\emph{", 0, 2, 1, 2, 1, 2, false, false},
    {"\\emph{\\strong{ab", "XX}}\n\nYY", "cd", "}}\n\n", 0, 2, 1, 2, 3, 0, false, false},
    {"ab", "X\n\nMiddle\n\nAnother\n\nY", "cd", "\n\n", 0, 2, 3, 1, 0, 0, false, false},
    {"ab", "X\n\n\\blankline{}\n\nY", "cd", "\n\n", 0, 2, 1, 1, 0, 0, false, false},
    {"ab", "X\n\n\\blankline{}\n\n\\blankline{}\n\nY", "cd", "\n\n", 0, 2, 1, 1, 0, 0, false,
     false},
    {"", "abc\n\nde", "fg", "\\blankline{}\n\n", 0, 0, 1, 2, 0, 0, true, false},
    {"ab", "c\n\ndef", "", "\n\n", 0, 2, 1, 3, 0, 0, false, true},
    {"", "One\n\n\\blankline{}\n\nTwo", "", "\\blankline{}\n\n", 0, 0, 1, 3, 0, 0, true, true},
    {"", "\\strong{abc}\n\n\\emph{de", "fg}", "\\blankline{}\n\n\\emph{", 0, 0, 1, 2, 0, 2, true,
     false},
    {"\\strong{ab", "c}\n\n\\emph{def}", "", "}\n\n", 0, 2, 1, 3, 4, 0, false, true},
    {"", "\\emph{\\strong{One}}\n\n\\blankline{}\n\n\\strong{Two}", "", "\\blankline{}\n\n", 0, 0,
     1, 3, 0, 0, true, true},
    {"a🇦", "XX\n\nYY", "🇧b", "\n\n", 0, 5, 1, 2, 0, 0, false, false},
    {"👩‍", "XX\n\nYY", "💻b", "\n\n", 0, 7, 1, 2, 0, 0, false, false},
    {"aé", "XX\n\nYY", "λ😀", "\n\n", 0, 4, 1, 2, 0, 0, false, false},
    {"a\\space{}", "XX\n\nYY", "\\*b", "\n\n", 2, 0, 3, 2, 0, 0, false, false},
    {"\\strong{ab", "XX}\n\nYY", "\\space{}cd", "}\n\n", 0, 2, 1, 2, 1, 0, false, false},
    {"\\strong{ab", "XX}\n\n\\emph{\\strong{YY", "cd}}", "}\n\n\\emph{\\strong{", 0, 2, 1, 2, 4, 3,
     false, false},
};
