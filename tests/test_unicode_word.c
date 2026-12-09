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

/* The sentence corpus (SentenceBreakTest.txt): every boundary and non-boundary, the word bits
 * left as they were, and the work within its reservation. */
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
        for (size_t i = 0; i <= length; ++i)
            edges[i] = (unsigned char)(i % 2 ? 0xf7u : 0x08u);
        litryn_unicode_word_work work;
        CHECK(litryn_unicode_sentence_classify(text, length, edges, sizeof(edges), sizeof(text),
                                               1000000, &work) == LITRYN_OK);
        for (size_t i = 0; i <= length; ++i)
        {
            const bool boundary = (edges[i] & LITRYN_SENTENCE_BOUNDARY) != 0;
            if (boundary != !!expected[i] || (edges[i] & 0xf7u) != (i % 2 ? 0xf7u : 0))
            {
                fprintf(stderr, "sentence corpus line %zu byte %zu expected %u got %u\n%s", number,
                        i, expected[i], edges[i], line);
                (void)fclose(file);
                return 1;
            }
        }
        CHECK(work.visits <= 96 * (length + 1));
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
    litryn_unicode_word_work work;
    CHECK(litryn_unicode_sentence_classify(tail, sizeof(tail), marks, sizeof(marks), sizeof(tail),
                                           96 * (sizeof(tail) + 1), &work) == LITRYN_OK);
    CHECK(work.visits <= 48 * sizeof(tail) && !(marks[2] & LITRYN_SENTENCE_BOUNDARY) &&
          (marks[20002] & LITRYN_SENTENCE_BOUNDARY) && (marks[0] & LITRYN_SENTENCE_BOUNDARY));
    /* Refusals leave the edges as they were. */
    unsigned char untouched[4] = {0xa5, 0xa5, 0xa5, 0xa5};
    CHECK(litryn_unicode_sentence_classify((const unsigned char *)"\xc0\xaf", 2, untouched, 4, 8,
                                           1000, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_unicode_sentence_classify((const unsigned char *)"ab", 2, untouched, 4, 8, 100,
                                           &work) == LITRYN_ERROR_LIMIT);
    CHECK(untouched[0] == 0xa5 && untouched[3] == 0xa5);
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
        litryn_unicode_word_work work;
        CHECK(litryn_unicode_word_classify(text, length, edges, sizeof(edges), sizeof(text),
                                           1000000, &work) == LITRYN_OK);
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
        /* Independent resource admission boundaries, including empty input.
         * Classification work reserves 96*(length+1); byte cap is input bytes,
         * not the separately reported repeated decoder byte visits. */
        for (unsigned axis = 0; axis < 3; ++axis)
            for (unsigned delta = 0; delta < 3; ++delta)
            {
                size_t required = axis == 0 ? length : axis == 1 ? length + 1 : 96 * (length + 1);
                if (!required && !delta)
                    continue;
                size_t limit = required + delta - 1;
                unsigned char trial[2049];
                memset(trial, 0xa5, sizeof(trial));
                litryn_unicode_word_work measurement = {1, 2, 3, 4};
                litryn_result result = litryn_unicode_word_classify(
                    text, length, trial, axis == 1 ? limit : sizeof(trial),
                    axis == 0 ? limit : sizeof(text), axis == 2 ? limit : 1000000, &measurement);
                CHECK(result == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
                if (delta)
                    CHECK(!memcmp(trial, edges, length + 1) && measurement.visits == work.visits);
                else
                {
                    CHECK(measurement.bytes == 1 && measurement.visits == 4);
                    for (size_t i = 0; i < sizeof(trial); ++i)
                        CHECK(trial[i] == 0xa5);
                }
            }
        ++vectors;
    }
    CHECK(fclose(file) == 0);
    const unsigned char invalid[][4] = {
        {0xc0, 0xaf}, {0xed, 0xa0, 0x80}, {0xf4, 0x90, 0x80, 0x80}, {0xe2, 0x82}, {0x80}};
    const size_t lengths[] = {2, 3, 4, 2, 1};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(*lengths); ++i)
    {
        unsigned char edges[8];
        memset(edges, 0xa5, sizeof(edges));
        litryn_unicode_word_work work = {1, 2, 3, 4};
        CHECK(litryn_unicode_word_classify(invalid[i], lengths[i], edges, sizeof(edges), 8, 1000,
                                           &work) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(edges[0] == 0xa5 && edges[7] == 0xa5 && work.visits == 4);
    }
    for (size_t i = 0; i < sizeof(lengths) / sizeof(*lengths); ++i)
    {
        size_t visits = 0;
        CHECK(!litryn_unicode_word_valid(invalid[i], lengths[i], &visits) && visits);
    }
    /* Edges never depend on text past a line feed: each segment classified alone (ending before
     * the line feed, and before a carriage return joined to it) gives every edge, boundary and
     * token mark alike, that the whole text gives. The editing capture relies on it. */
    const char *pieces[] = {"",
                            " ",
                            "x",
                            "can't stop",
                            "a.b",
                            "3.14",
                            "e\xcc\x81x",
                            "\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7\xf0\x9f\x87\xa8",
                            "word. ",
                            "\r",
                            "\xe2\x80\xa8z",
                            "a\xe2\x80\x8d"};
    const char *joins[] = {"\n", "\r\n", "\n\n", "\r\n\n"};
    size_t joined = 0;
    for (size_t a = 0; a < sizeof(pieces) / sizeof(*pieces); ++a)
        for (size_t b = 0; b < sizeof(pieces) / sizeof(*pieces); ++b)
            for (size_t j = 0; j < sizeof(joins) / sizeof(*joins); ++j)
            {
                unsigned char text[128];
                const int n =
                    snprintf((char *)text, sizeof(text), "%s%s%s", pieces[a], joins[j], pieces[b]);
                CHECK(n > 0 && (size_t)n < sizeof(text));
                const size_t length = (size_t)n;
                size_t visits = 0;
                CHECK(litryn_unicode_word_valid(text, length, &visits) && visits == length);
                unsigned char whole[129];
                unsigned char parts[129];
                litryn_unicode_word_work work;
                CHECK(litryn_unicode_word_classify(text, length, whole, sizeof(whole), 1000, 100000,
                                                   &work) == LITRYN_OK);
                memset(parts, 0, sizeof(parts));
                size_t start = 0;
                for (;;)
                {
                    const unsigned char *feed = memchr(text + start, '\n', length - start);
                    size_t end = feed ? (size_t)(feed - text) : length;
                    if (feed && end > start && text[end - 1] == '\r')
                        --end;
                    unsigned char local[129];
                    CHECK(litryn_unicode_word_classify(text + start, end - start, local,
                                                       sizeof(local), 1000, 100000,
                                                       &work) == LITRYN_OK);
                    memcpy(parts + start, local, end - start + 1);
                    if (!feed)
                        break;
                    /* The joined pair and the line feed: boundaries before and after, no token. */
                    for (size_t k = end + 1; k <= (size_t)(feed - text); ++k)
                        parts[k] = whole[k];
                    start = (size_t)(feed - text) + 1;
                }
                for (size_t i = 0; i <= length; ++i)
                {
                    if (parts[i] != whole[i])
                    {
                        fprintf(stderr, "segment edge %zu of '%s' + join %zu + '%s': %u != %u\n", i,
                                pieces[a], j, pieces[b], parts[i], whole[i]);
                        return 1;
                    }
                }
                ++joined;
            }
    size_t sentences = 0;
    size_t sentence_positions = 0;
    if (sentence_corpus(argv[2], &sentences, &sentence_positions))
        return 1;
    printf("Unicode 18 word conformance: %zu vectors, %zu positions; strict UTF-8 atomic refusal; "
           "%zu joined texts classify alike by line-feed segment; sentence conformance: %zu "
           "vectors, %zu positions, linear tails\n",
           vectors, positions, joined, sentences, sentence_positions);
    return 0;
}
