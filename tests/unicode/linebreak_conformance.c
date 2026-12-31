/* Dependency-level default UAX #14 proof, before Litryn EGC/shape restrictions. */
#include "test.h"
#include <errno.h>
#include <libunibreak/src/linebreak.h>
#include <stdlib.h>
#include <string.h>

static bool revision57(void)
{
    /* HH word-initial LB20a vs BA; BA x GL LB12a; spaces still permit LB18. */
    const struct
    {
        const char *name;
        utf32_t text[3];
        size_t length;
        char expected[2];
    } cases[] = {
        {"FIGURE DASH BA", {0x2012, 'a'}, 2, {LINEBREAK_ALLOWBREAK}},
        {"EN DASH BA", {0x2013, 'a'}, 2, {LINEBREAK_ALLOWBREAK}},
        {"SOFT HYPHEN HH", {0x00ad, 'a'}, 2, {LINEBREAK_NOBREAK}},
        {"LB12a FIGURE DASH GL", {0x2012, 0x00a0}, 2, {LINEBREAK_NOBREAK}},
        {"LB12a EN DASH GL", {0x2013, 0x00a0}, 2, {LINEBREAK_NOBREAK}},
        {"LB12a TAB BA GL", {0x0009, 0x00a0}, 2, {LINEBREAK_NOBREAK}},
        {"HH GL exception", {0x00ad, 0x00a0}, 2, {LINEBREAK_ALLOWBREAK}},
        {"BA SP GL", {0x2012, 0x0020, 0x00a0}, 3, {LINEBREAK_NOBREAK, LINEBREAK_ALLOWBREAK}},
        {"word internal SHY", {'a', 0x00ad, 'b'}, 3, {LINEBREAK_NOBREAK, LINEBREAK_ALLOWBREAK}}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        char breaks[3];
        set_linebreaks_utf32(cases[i].text, cases[i].length, "-strict", breaks);
        CHECK(memcmp(breaks, cases[i].expected, cases[i].length - 1) == 0);
        printf("PASS: revision 57 %s\n", cases[i].name);
    }
    return true;
}

/* What the corpus has no text for. A rule that waits for the next character (LB15b, LB15c, LB19a,
 * LB28a) can be refused by a character that begins the next such rule: each boundary then has its
 * own answer, and nothing outside the text's entries is written. And a rule that reads several
 * characters back reads from the text's first one, or from the one after a hard break. */
static bool texts_apart(void)
{
    const struct
    {
        const char *name;
        utf32_t text[5];
        size_t length;
        const char *expected; /* A sign a boundary: x no break, / a break, ! a hard one. */
    } cases[] = {
        {"LB19a then LB15b, a letter after", {0x4e2d, 0x201c, 0x201d, 0x6587}, 4, "xxx"},
        {"LB19a then LB15b, closing after", {0x4e2d, 0x201c, 0x201d, 0x3002, 0x6587}, 5, "xxx/"},
        {"LB19a then LB15b, the end after", {0x4e2d, 0x201c, 0x201d}, 3, "xx"},
        {"LB15c then LB15b, a letter after", {'a', ' ', '.', 0x201d, 'b'}, 5, "xxxx"},
        {"LB15c then LB15b, the end after", {'a', ' ', '.', 0x201d}, 4, "xxx"},
        {"LB28a then LB28a, the end after", {0x1b13, 0x1b13, 0x1b13}, 3, "//"},
        {"LB28a then LB28a, a letter after", {0x1b13, 0x1b13, 0x1b13, 'a'}, 4, "///"},
        {"LB28a twice refused, once kept", {0x1bc2, 0x1bc2, 0x1bc2, 0x1bc2, 0x1bf2}, 5, "//xx"},
        {"LB25 from the first character", {'1', '/', '2'}, 3, "xx"},
        {"LB25 from an opening currency sign", {'$', '(', '5'}, 3, "xx"},
        {"LB25 past a closing bracket", {'5', ')', '%'}, 3, "xx"},
        {"LB25 from a hard break", {'a', '\n', '1', '/', '2'}, 5, "x!xx"},
        {"LB25 past a combining mark", {'5', 0x300, ')', '%'}, 4, "xxx"},
        {"LB21 after a quote, a small kana", {0x4e2d, 0x201d, 0x3063, 0x3066}, 4, "xx/"},
        {"LB21 after a quote, a wide space", {0x4e2d, 0x201d, 0x3000, 0x4e2d}, 4, "xx/"},
        {"LB22 after a quote", {0x4e2d, 0x201d, 0xfe19, 0x4e2d}, 4, "xx/"},
        {"LB12a after a quote", {0x4e2d, 0x201d, 0x16fe4, 0x4e2d}, 4, "xxx"},
        {"LB18 after a Hebrew letter's hyphen", {0x5d0, '-', ' ', '5'}, 4, "xx/"},
        {"LB18 before and after a hyphen", {0x5d0, ' ', '-', ' ', '5'}, 5, "x/x/"},
        {"LB21a not over a space", {0x5d0, ' ', '-', 0x4e2d}, 4, "x//"},
        {"LB21a not over a hard break", {0x5d0, 0x5d1, '\n', '-', 0x4e2d}, 5, "xx!/"},
        {"LB28a from a hard break", {'a', '\n', 0x1b13, 0x1b44, 0x1b13}, 5, "x!xx"},
        {"LB30a from a hard break", {0x1f1e9, 0x1f1ea, '\n', 0x1f1eb, 0x1f1f7}, 5, "xx!x"}};

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
    {
        enum
        {
            EDGE = 8,
            UNTOUCHED = 9
        };

        const size_t length = cases[i].length;
        char breaks[EDGE + 5 + EDGE];
        memset(breaks, UNTOUCHED, sizeof breaks);
        set_linebreaks_utf32(cases[i].text, length, "-strict", breaks + EDGE);
        for (size_t k = 0; k < sizeof breaks; ++k)
        {
            CHECK((k >= EDGE && k < EDGE + length) || breaks[k] == UNTOUCHED);
        }
        for (size_t k = 0; k + 1 < length; ++k)
        {
            const char sign = cases[i].expected[k];
            CHECK(breaks[EDGE + k] == (sign == '!'   ? LINEBREAK_MUSTBREAK
                                       : sign == '/' ? LINEBREAK_ALLOWBREAK
                                                     : LINEBREAK_NOBREAK));
        }
        printf("PASS: %s\n", cases[i].name);
    }
    return true;
}

static bool corpus(const char *path, bool wrong)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    char line[32768];
    char breaks[4096];
    utf32_t scalars[4096];
    bool expected[4097];
    size_t vectors = 0;
    size_t positions = 0;
    size_t allowed = 0;
    size_t failures = 0;
    size_t line_number = 0;
    while (fgets(line, sizeof line, file))
    {
        ++line_number;
        CHECK(strchr(line, '\n') != NULL || feof(file));
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        size_t n = 0;
        char *p = line;
        for (;;)
        {
            while (*p == ' ' || *p == '\t')
                ++p;
            CHECK((unsigned char)p[0] == 0xc3 && (p[1] == '\xb7' || p[1] == '\x97'));
            expected[n] = p[1] == '\xb7';
            p += 2;
            while (*p == ' ' || *p == '\t')
                ++p;
            if (*p == '#' || *p == '\r' || *p == '\n' || !*p)
                break;
            char *end;
            errno = 0;
            unsigned long value = strtoul(p, &end, 16);
            CHECK(end != p && errno == 0 && value <= 0x10ffff && n < 4096);
            scalars[n++] = (utf32_t)value;
            p = end;
        }
        CHECK(n > 0 && !expected[0] && expected[n]);
        if (wrong && vectors == 0)
            expected[1] = !expected[1];
        /* Upstream's neutral strict mode applies default LB1 CJ -> NS. No locale. */
        set_linebreaks_utf32(scalars, n, "-strict", breaks);
        for (size_t i = 0; i < n; ++i)
        {
            bool actual = breaks[i] == LINEBREAK_ALLOWBREAK || breaks[i] == LINEBREAK_MUSTBREAK ||
                          (i + 1 == n && breaks[i] == LINEBREAK_INDETERMINATE);
            if (actual != expected[i + 1])
            {
                if (failures < 12)
                    fprintf(stderr, "line %zu boundary %zu: expected %u got %d\n", line_number,
                            i + 1, expected[i + 1] ? 1U : 0U, (int)breaks[i]);
                ++failures;
            }
            allowed += expected[i + 1] ? 1U : 0U;
        }
        positions += n + 1;
        ++vectors;
    }
    CHECK(!ferror(file));
    CHECK(fclose(file) == 0);
    printf("Unicode 18 UAX14/57: %zu vectors, %zu positions, %zu allowed, %zu mismatches\n",
           vectors, positions, allowed, failures);
    CHECK(vectors == 19346 && positions == 80131);
    CHECK(wrong || allowed == 32021);
    CHECK(failures == 0);
    return true;
}

int main(int argc, char **argv)
{
    return revision57() && texts_apart() &&
                   corpus(argc > 1 ? argv[1] : "/LineBreakTest.txt",
                          argc > 2 && strcmp(argv[2], "--wrong-break") == 0)
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
