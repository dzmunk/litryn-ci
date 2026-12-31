#include "unicode_word.h"
#include "utf8.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) \
    do \
    { \
        if (!(x)) \
        { \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x); \
            return 1; \
        } \
    } while (0)

typedef litryn_result (*classify_fn)(const unsigned char *, size_t, size_t, size_t, unsigned char *,
                                     size_t, litryn_unicode_word_work *);
typedef void (*around_fn)(const unsigned char *, size_t, size_t *, size_t *,
                          litryn_unicode_word_work *);

static bool scalar_start(const unsigned char *text, size_t length, size_t at)
{
    return at >= length || (text[at] & 0xc0u) != 0x80u;
}

/* Every stretch of a text read alone takes the edges the whole text gives, and one visit short of
 * those it takes is refused. */
static int stretches(classify_fn classify, const unsigned char *text, size_t length,
                     const unsigned char *whole)
{
    static unsigned char edges[2049];
    for (size_t from = 0; from <= length; ++from)
    {
        for (size_t to = from; to <= length; ++to)
        {
            if (!scalar_start(text, length, from) || !scalar_start(text, length, to))
            {
                continue;
            }
            litryn_unicode_word_work work = {0};
            CHECK(classify(text, length, from, to, edges, SIZE_MAX, &work) == LITRYN_OK);
            for (size_t i = from; i <= to; ++i)
            {
                if (edges[i - from] != whole[i])
                {
                    fprintf(stderr, "[%zu, %zu] of %zu bytes, at %zu: %u, not %u\n", from, to,
                            length, i, edges[i - from], whole[i]);
                    return 1;
                }
            }
            const size_t visits = work.visits;
            work = (litryn_unicode_word_work){0};
            CHECK(classify(text, length, from, to, edges, visits, &work) == LITRYN_OK);
            work = (litryn_unicode_word_work){0};
            CHECK(!visits ||
                  classify(text, length, from, to, edges, visits - 1, &work) == LITRYN_ERROR_LIMIT);
        }
    }
    return 0;
}

static unsigned random_below(litryn_u32 *seed, unsigned n)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (*seed >> 8) % n;
}

/* `count` random scalars, a few of every class the two rule sets have, appended to `text`. */
static size_t random_text(litryn_u32 *seed, unsigned count, unsigned char *text)
{
    static const litryn_u32 scalars[] = {
        'a',  'b',   'A',    'Z',   '1',    '.',    ',',     ':',     ';',     '\'',  '"',
        '_',  ' ',   ' ',    '\t',  '\r',   '\n',   0x85,    0x2028,  0x300,   0x300, 0x200d,
        0xad, 0x5d0, 0x30ab, 0x661, 0x4e2d, 0x3002, 0x1f1e6, 0x1f1e6, 0x1f600, '!',   '?',
        ')',  '(',   0x2019, 0xb7,  0xaa,   0x3000, 0xa0,    0xe01,   0x2024};
    size_t length = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        length += litryn_utf8_encode_scalar(
            scalars[random_below(seed, sizeof(scalars) / sizeof(*scalars))], text + length);
    }
    return length;
}

/* Another text between two places alters no edge outside those `around` names. */
static int changes_stay_within(classify_fn classify, around_fn around, litryn_u32 seed)
{
    for (unsigned round = 0; round < 60000; ++round)
    {
        unsigned char texts[2][128];
        unsigned char edges[2][129];
        size_t lengths[2];
        const size_t from = random_text(&seed, random_below(&seed, 9), texts[0]);
        memcpy(texts[1], texts[0], from);
        size_t to[2];
        for (unsigned k = 0; k < 2; ++k)
        {
            to[k] = from + random_text(&seed, random_below(&seed, 6), texts[k] + from);
        }
        const size_t after = random_text(&seed, random_below(&seed, 9), texts[0] + to[0]);
        memcpy(texts[1] + to[1], texts[0] + to[0], after);
        for (unsigned k = 0; k < 2; ++k)
        {
            litryn_unicode_word_work work = {0};
            lengths[k] = to[k] + after;
            CHECK(classify(texts[k], lengths[k], 0, lengths[k], edges[k], SIZE_MAX, &work) ==
                  LITRYN_OK);
        }
        litryn_unicode_word_work work = {0};
        size_t low = from;
        size_t high = to[1];
        around(texts[1], lengths[1], &low, &high, &work);
        CHECK(low <= from && high >= to[1] && high <= lengths[1]);
        for (size_t i = 0; i <= lengths[1]; ++i)
        {
            if ((i < low && edges[1][i] != edges[0][i]) ||
                (i > high && edges[1][i] != edges[0][i - to[1] + to[0]]))
            {
                fprintf(stderr, "round %u: edge %zu outside [%zu, %zu] around [%zu, %zu]\n", round,
                        i, low, high, from, to[1]);
                return 1;
            }
        }
    }
    return 0;
}

/* What is read for a word's edges does not grow with the text around it. */
static int reads_near(classify_fn classify, around_fn around)
{
    static unsigned char text[600000];
    size_t visits[2];
    for (unsigned k = 0; k < 2; ++k)
    {
        const size_t length = k ? sizeof(text) : 6000;
        for (size_t i = 0; i < length; ++i)
        {
            text[i] = (unsigned char)"One word, and a sentence of it. "[i % 32];
        }
        litryn_unicode_word_work work = {0};
        unsigned char edges[256];
        size_t from = length / 64 * 32 + 5;
        size_t to = from;
        around(text, length, &from, &to, &work);
        CHECK(to - from < sizeof(edges));
        CHECK(classify(text, length, from, to, edges, SIZE_MAX, &work) == LITRYN_OK);
        visits[k] = work.visits;
    }
    CHECK(visits[0] == visits[1] && visits[0] < 2000);
    return 0;
}

/* The sentence corpus (SentenceBreakTest.txt): every boundary and non-boundary, and the work
 * bounded by the text's length. */
static int sentence_corpus(const char *path, size_t *vectors, size_t *positions)
{
    FILE *file = fopen(path, "rb");
    CHECK(file);
    char line[8192];
    size_t number = 0;
    while (fgets(line, sizeof(line), file))
    {
        ++number;
        if (line[0] == '#' || line[0] == '\n')
        {
            continue;
        }
        unsigned char text[2048];
        unsigned char expected[2049] = {0};
        unsigned char edges[2049];
        size_t length = 0;
        char *p = line;
        while (*p && *p != '#')
        {
            if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            {
                ++p;
                continue;
            }
            if ((unsigned char)p[0] == 0xc3u)
            {
                expected[length] = (unsigned char)p[1] == 0xb7u;
                ++*positions;
                p += 2;
                continue;
            }
            char *end;
            unsigned long scalar = strtoul(p, &end, 16);
            CHECK(end != p && length + 4 <= sizeof(text));
            length += litryn_utf8_encode_scalar((litryn_u32)scalar, text + length);
            p = end;
        }
        litryn_unicode_word_work work = {0};
        CHECK(litryn_unicode_sentence_classify(text, length, 0, length, edges, SIZE_MAX, &work) ==
              LITRYN_OK);
        for (size_t i = 0; i <= length; ++i)
        {
            if (edges[i] != (expected[i] ? LITRYN_SENTENCE_BOUNDARY : 0))
            {
                fprintf(stderr, "sentence corpus line %zu byte %zu expected %u got %u\n%s", number,
                        i, expected[i], edges[i], line);
                (void)fclose(file);
                return 1;
            }
        }
        CHECK(work.visits <= 96 * (length + 1));
        CHECK(!stretches(litryn_unicode_sentence_classify, text, length, edges));
        ++*vectors;
    }
    CHECK(fclose(file) == 0);
    /* A long tail after a full stop is scanned once, not once a space: two passes over its bytes,
     * each a table search a scalar. */
    static unsigned char tail[20003];
    static unsigned char marks[20004];
    tail[0] = 'a';
    tail[1] = '.';
    memset(tail + 2, ' ', 20000);
    tail[20002] = 'X';
    litryn_unicode_word_work work = {0};
    CHECK(litryn_unicode_sentence_classify(tail, sizeof(tail), 0, sizeof(tail), marks, SIZE_MAX,
                                           &work) == LITRYN_OK);
    CHECK(work.visits <= 48 * sizeof(tail) && !(marks[2] & LITRYN_SENTENCE_BOUNDARY) &&
          (marks[20002] & LITRYN_SENTENCE_BOUNDARY) && (marks[0] & LITRYN_SENTENCE_BOUNDARY));
    return 0;
}

/* Which scalars are of one grapheme with a space before them, and which with one after them. */
static int joins_spaces(void)
{
    static const struct
    {
        litryn_u32 scalar;
        bool before, after;
    } cases[] = {{'a', false, false},     {' ', false, false},     {0xe9, false, false},
                 {0x301, true, false},    {0x5b0, true, false},    {0x600, false, true},
                 {0x6dd, false, true},    {0x628, false, false},   {0x903, true, false},
                 {0xd4e, false, true},    {0xe33, true, false},    {0x11a8, false, false},
                 {0x200d, true, false},   {0x2019, false, false},  {0x3042, false, false},
                 {0xfffc, false, false},  {0x110bd, false, true},  {0x1f1e6, false, false},
                 {0x1f3fb, true, false},  {0x1f468, false, false}, {0xe0100, true, false},
                 {0x10ffff, false, false}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        unsigned char text[6] = {'x'};
        const size_t length = litryn_utf8_encode_scalar(cases[i].scalar, text + 1);
        text[1 + length] = 'x';
        CHECK(length);
        CHECK(litryn_unicode_joins_before(text + 1, length + 1) == cases[i].before);
        CHECK(litryn_unicode_joins_after(text, length + 1) == cases[i].after);
    }
    CHECK(!litryn_unicode_joins_before(NULL, 0) && !litryn_unicode_joins_after(NULL, 0));
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc == 3);
    FILE *file = fopen(argv[1], "rb");
    CHECK(file);
    char line[8192];
    size_t vectors = 0;
    size_t positions = 0;
    size_t number = 0;
    while (fgets(line, sizeof(line), file))
    {
        ++number;
        if (line[0] == '#' || line[0] == '\n')
        {
            continue;
        }
        unsigned char text[2048];
        unsigned char expected[2049] = {0};
        unsigned char edges[2049];
        size_t length = 0;
        char *p = line;
        while (*p && *p != '#')
        {
            if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            {
                ++p;
                continue;
            }
            if ((unsigned char)p[0] == 0xc3u)
            {
                expected[length] = (unsigned char)p[1] == 0xb7u;
                ++positions;
                p += 2;
                continue;
            }
            char *end;
            unsigned long scalar = strtoul(p, &end, 16);
            CHECK(end != p && length + 4 <= sizeof(text));
            length += litryn_utf8_encode_scalar((litryn_u32)scalar, text + length);
            p = end;
        }
        litryn_unicode_word_work work = {0};
        CHECK(litryn_unicode_word_classify(text, length, 0, length, edges, SIZE_MAX, &work) ==
              LITRYN_OK);
        for (size_t i = 0; i <= length; ++i)
        {
            if (!!(edges[i] & LITRYN_WORD_BOUNDARY) != !!expected[i])
            {
                fprintf(stderr, "corpus line %zu byte %zu expected %u got %u\n%s", number, i,
                        expected[i], edges[i], line);
                (void)fclose(file);
                return 1;
            }
        }
        CHECK(work.visits <= 96 * (length + 1) && work.bytes <= 3 * length);
        CHECK(!stretches(litryn_unicode_word_classify, text, length, edges));
        ++vectors;
    }
    CHECK(fclose(file) == 0);
    const classify_fn classify[] = {litryn_unicode_word_classify, litryn_unicode_sentence_classify};
    const around_fn around[] = {litryn_unicode_word_around, litryn_unicode_sentence_around};
    for (unsigned k = 0; k < 2; ++k)
    {
        CHECK(!changes_stay_within(classify[k], around[k], 71 + k) &&
              !reads_near(classify[k], around[k]));
    }
    size_t sentences = 0;
    size_t sentence_positions = 0;
    if (sentence_corpus(argv[2], &sentences, &sentence_positions) || joins_spaces())
        return 1;
    printf("Unicode 18 word conformance: %zu vectors, %zu positions; sentence conformance: %zu "
           "vectors, %zu positions, linear tails; every stretch of each takes the whole text's "
           "edges, and a change alters none outside the stretch around it\n",
           vectors, positions, sentences, sentence_positions);
    return 0;
}
