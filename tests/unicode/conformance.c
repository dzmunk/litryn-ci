/* Test-only: official expected boundaries are parsed independently of utf8proc.
 * No Litryn source grammar is involved. The buffer limit rejects, never truncates. */
#include "test.h"
#include "utf8.h"
#include "utf8proc.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool conformance(const char *path, bool negative)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    char line[8192];
    size_t vectors = 0;
    size_t positions = 0;
    size_t nonbreaks = 0;
    bool version = false, ok = true;
    while (fgets(line, (int)sizeof(line), file) != NULL)
    {
        if (strstr(line, "GraphemeBreakTest-18.0.0.txt") != NULL)
        {
            version = true;
        }
        if (strchr(line, '\n') == NULL && !feof(file))
        {
            ok = false;
            break;
        }
        char *at = line;
        while (*at == ' ' || *at == '\t')
        {
            ++at;
        }
        if (*at == '#' || *at == '\n' || *at == '\0')
        {
            continue;
        }
        utf8proc_int32_t previous = 0;
        utf8proc_int32_t state = 0;
        bool first = true;
        for (;;)
        {
            bool expected;
            if (strncmp(at, "\xc3\xb7", 2) == 0)
            {
                expected = true;
            }
            else if (strncmp(at, "\xc3\x97", 2) == 0)
            {
                expected = false;
            }
            else
            {
                ok = false;
                break;
            }
            at += 2;
            while (*at == ' ' || *at == '\t')
            {
                ++at;
            }
            const bool end = *at == '#' || *at == '\n' || *at == '\0';
            bool actual = true; /* GB1 / GB2 are explicit stream endpoints. */
            if (!end)
            {
                char *next;
                errno = 0;
                unsigned long scalar = strtoul(at, &next, 16);
                if (next == at || errno != 0 || scalar > 0x10ffffUL ||
                    (scalar >= 0xd800UL && scalar <= 0xdfffUL))
                {
                    ok = false;
                    break;
                }
                unsigned char encoded[4];
                const utf8proc_ssize_t width =
                    utf8proc_encode_char((utf8proc_int32_t)scalar, encoded);
                litryn_utf8_decoder decoder = {.valid = true};
                if (width <= 0 || width > 4)
                {
                    ok = false;
                    break;
                }
                for (utf8proc_ssize_t byte = 0; byte < width; ++byte)
                {
                    const bool complete = litryn_utf8_decode_byte(&decoder, encoded[byte]);
                    if (!decoder.valid || complete != (byte + 1 == width))
                    {
                        ok = false;
                        break;
                    }
                }
                const litryn_u32 decoded = litryn_utf8_decoded_scalar(&decoder);
                if (!ok || decoded != scalar)
                {
                    ok = false;
                    break;
                }
                if (!first)
                {
                    actual = utf8proc_grapheme_break_stateful(previous, (utf8proc_int32_t)decoded,
                                                              &state);
                    if (negative && vectors == 0)
                    {
                        actual = !actual; /* Named wrong-boundary negative control. */
                    }
                }
                previous = (utf8proc_int32_t)scalar;
                first = false;
                at = next;
                while (*at == ' ' || *at == '\t')
                {
                    ++at;
                }
            }
            if (actual != expected || (first && end))
            {
                fprintf(stderr, "official boundary mismatch: vector %zu position %zu\n", vectors,
                        positions);
                ok = false;
                break;
            }
            ++positions;
            nonbreaks += expected ? 0u : 1u;
            if (end)
            {
                break;
            }
        }
        if (!ok)
        {
            break;
        }
        ++vectors;
    }
    ok = !ferror(file) && ok;
    CHECK(fclose(file) == 0);
    CHECK(ok && version && vectors == 853);
    printf("{\"test\":\"official\",\"unicode\":\"%s\",\"backend\":\"%s\","
           "\"vectors\":%zu,\"positions\":%zu,\"nonbreaks\":%zu,\"allocations\":0}\n",
           utf8proc_unicode_version(), utf8proc_version(), vectors, positions, nonbreaks);
    return true;
}

static utf8proc_int32_t scalar_at(size_t family, size_t at)
{
    const utf8proc_int32_t mixed[] = {'a', 0xe6, 0x3bb, 0x20ac, 0x1f600};
    const utf8proc_int32_t indic[] = {0x915, 0x94d, 0x937};
    switch (family)
    {
        case 0:
            return 'a';
        case 1:
            return mixed[at % 5];
        case 2:
            return at == 0 ? 'a' : 0x301;
        case 3:
            return 0x1f1e6 + (utf8proc_int32_t)(at % 26);
        default:
            return indic[at % 3];
    }
}

static bool stress(void)
{
    const size_t counts[] = {32, 1024, 1048576};
    for (size_t family = 0; family < 5; ++family)
    {
        for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); ++c)
        {
            double times[7];
            size_t clusters = 0;
            size_t bytes = 0;
            for (size_t sample = 0; sample < 7; ++sample)
            {
                utf8proc_int32_t state = 0;
                utf8proc_int32_t previous = 0;
                clusters = 1;
                bytes = 0;
                const clock_t start = clock();
                CHECK(start != (clock_t)-1);
                for (size_t at = 0; at < counts[c]; ++at)
                {
                    const utf8proc_int32_t scalar = scalar_at(family, at);
                    bytes += scalar < 0x80 ? 1u : scalar < 0x800 ? 2u : scalar < 0x10000 ? 3u : 4u;
                    if (at != 0 && utf8proc_grapheme_break_stateful(previous, scalar, &state))
                    {
                        ++clusters;
                    }
                    previous = scalar;
                }
                const clock_t stop = clock();
                CHECK(stop != (clock_t)-1 && stop >= start);
                times[sample] = (double)(stop - start) * 1000.0 / (double)CLOCKS_PER_SEC;
            }
            CHECK((family != 0 || clusters == counts[c]) && (family != 2 || clusters == 1) &&
                  (family != 3 || clusters == (counts[c] + 1) / 2));
            for (size_t i = 1; i < 7; ++i)
            {
                for (size_t j = i; j > 0 && times[j] < times[j - 1]; --j)
                {
                    const double value = times[j];
                    times[j] = times[j - 1];
                    times[j - 1] = value;
                }
            }
            printf(
                "{\"test\":\"scan\",\"family\":%zu,\"scalars\":%zu,\"equivalent_utf8_bytes\":%zu,"
                "\"calls\":%zu,\"clusters\":%zu,\"median_ms\":%.6f,\"state_bytes\":%zu,"
                "\"allocations\":0,\"samples\":7,\"clock_ticks_per_second\":%ld}\n",
                family, counts[c], bytes, counts[c] - 1, clusters, times[3],
                sizeof(utf8proc_int32_t), (long)CLOCKS_PER_SEC);
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    if (strcmp(utf8proc_unicode_version(), "18.0.0") != 0 ||
        strcmp(utf8proc_version(), "2.12.0") != 0 || argc < 2 || argc > 3)
    {
        return EXIT_FAILURE;
    }
    const bool negative = argc == 3 && strcmp(argv[2], "--negative-control") == 0;
    if (argc == 3 && !negative)
    {
        return EXIT_FAILURE;
    }
    return conformance(argv[1], negative) && (negative || stress()) ? EXIT_SUCCESS : EXIT_FAILURE;
}
