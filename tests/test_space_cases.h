#ifndef LITRYN_TEST_SPACE_CASES_H
#define LITRYN_TEST_SPACE_CASES_H

/* A word continuing explicit spaces. Input comes from a page caret at position.
 * The writer should rewrite [start,start + removed) and leave its caret at post. */
typedef struct continued_space
{
    const char *before, *payload, *after, *insert;
    size_t position, start, removed, post;
} continued_space;

static const continued_space continued_spaces[] = {
    {"test\\space()", "t", "test t", " t", 12, 4, 8, 6},
    {"\\strong{test\\space()}", "t", "\\strong{test t}", " t", 20, 12, 8, 14},
    {"\\emph{test\\space()}", "t", "\\emph{test t}", " t", 18, 10, 8, 12},
    {"\\strong{test\\space()}", "t", "\\strong{test t}", " t", 20, 12, 8, 14},
    {"\\strong{\\emph{test\\space()}}", "t", "\\strong{\\emph{test t}}", " t", 26, 18, 8, 20},
    {"a\\space()b", "λ", "a λb", " λ", 9, 1, 8, 4},
    {"a\\space()b", "\xcc\x81",
     "a \xcc\x81"
     "b",
     " \xcc\x81", 9, 1, 8, 4},
    {"😀\\space()", "😀", "😀 😀", " 😀", 12, 4, 8, 9},
    {"test\\space()", "\\space()", "test \\\\space()", " \\\\space()", 12, 4, 8, 14},
    {"test\\space()", "*", "test *", " *", 12, 4, 8, 6},
    {"test\\space()\\space()", "t", "test \\space()t", " \\space()t", 20, 4, 16, 14},
    {"x\\space()\\space()\\space()", "y", "x \\space\\space()y", " \\space\\space()y", 25, 1, 24,
     17},
    {"test\\space()\\space()", "t", "test t\\space()", " t", 12, 4, 8, 6},
    {"test \\space()", "t", "test \\space()t", "t", 13, 13, 0, 14},
    {"test\\space() b", "t", "test t b", " t", 12, 4, 8, 6},
    {"\\space()", "t", "\\space()t", "t", 8, 8, 0, 9},
    {"\\strong{\\space()}tail", "t", "\\strong{\\space()t}tail", "t", 16, 16, 0, 17},
    {"a\\newline()\\space()", "t", "a\\newline()\\space()t", "t", 19, 19, 0, 20},
    {"a\\space()\\newline()b", "t", "a t\\newline()b", " t", 9, 1, 8, 3},
    {"test\\newline()\\strong{\\space()}", "t", "test\\newline()\\strong{\\space()t}", "t", 30, 30,
     0, 31},
    {"test\\space(\n-- [x]\n thin)", "t", "test\\space(\n-- [x]\n thin)t", "t", 25, 25, 0, 26},
    {"\\strong{test\\space()}tail", "t", "\\strong{test t}tail", " t", 20, 12, 8, 14},
    {"\\strong{test\\space()}\\emph{\\space()}", "t", "\\strong{test t}\\emph{\\space()}", " t", 20,
     12, 8, 14},
    {"\\strong{test\\space()} tail", "t", "\\strong{test t} tail", " t", 20, 12, 8, 14},
    {"test\\strong{\\space()}", "t", "test\\strong{ t}", " t", 20, 12, 8, 14},
    {"test\\strong{\\emph{\\space()\\space()}}", "t", "test\\strong{\\emph{ \\space()t}}",
     " \\space()t", 34, 18, 16, 28},
    {"test \\strong{\\space()}", "t", "test \\strong{\\space()t}", "t", 21, 21, 0, 22},
    {"test\\space()\\strong{\\space()}", "t", "test\\space()\\strong{\\space()t}", "t", 28, 28, 0,
     29},
    {"1.\\space()", "t", "1. t", " t", 10, 2, 8, 4},
    {"Hello.\\space()", "W", "Hello. W", " W", 14, 6, 8, 8},
    {"test\\space()", " t", "test\\space()\\space()t", "\\space()t", 12, 12, 0, 21},
    {"test\\space()", "t ", "test t\\space", " t\\space", 12, 4, 8, 12},
    {"test\\space()", "t  t", "test t \\space()t", " t \\space()t", 12, 4, 8, 16},
    {"test\\space()x\\space()y", "t", "test tx\\space()y", " t", 12, 4, 8, 6},
    {"test\\space()\r\n  next", "t", "test t\r\n  next", " t", 12, 4, 8, 6},
};

#endif
