/* Official UAX #9 dependency proof. Only this probe constructs single-line L1/L2
 * results; Litryn production retains paragraph levels and logical run order. */
#include "test.h"
#include <SheenBidi/SheenBidi.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define CAPACITY 4096

typedef struct vector
{
    SBUInt32 input[CAPACITY];
    int levels[CAPACITY], order[CAPACITY];
    size_t length, order_length;
} vector;

static bool integers(char *text, int base, int *out, size_t *length)
{
    *length = 0;
    while (*text && *text != '#' && *text != '\n')
    {
        if (*text == ' ' || *text == '\t' || *text == '\r')
        {
            ++text;
            continue;
        }
        CHECK(*length < CAPACITY);
        if (*text == 'x')
        {
            out[(*length)++] = -1;
            ++text;
            continue;
        }
        char *end;
        errno = 0;
        long value = strtol(text, &end, base);
        CHECK(end != text && errno == 0 && value >= 0 && value <= 0x10ffffL);
        out[(*length)++] = (int)value;
        text = end;
    }
    return true;
}

static bool evaluate(const vector *v, unsigned direction, int base)
{
    SBCodepointSequence seq = {.stringEncoding = SBStringEncodingUTF32,
                               .stringBuffer = v->input,
                               .stringLength = v->length};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&seq);
    CHECK(algorithm != NULL);
    SBParagraphRef p = SBAlgorithmCreateParagraph(
        algorithm, 0, v->length, direction == 2 ? SBLevelDefaultLTR : (SBLevel)direction);
    CHECK(p != NULL && SBParagraphGetLength(p) == v->length);
    if (base >= 0)
        CHECK(SBParagraphGetBaseLevel(p) == (unsigned)base);
    SBLineRef line = SBParagraphCreateLine(p, 0, v->length);
    CHECK(line != NULL);
    const SBRun *runs = SBLineGetRunsPtr(line);
    size_t cursor = 0;
    size_t covered = 0;
    bool ok = true;
    for (size_t r = 0; r < SBLineGetRunCount(line); ++r)
    {
        CHECK(runs[r].offset <= v->length && runs[r].length <= v->length - runs[r].offset);
        for (size_t j = 0; j < runs[r].length; ++j)
        {
            size_t index = runs[r].offset + (runs[r].level % 2 ? runs[r].length - 1 - j : j);
            ++covered;
            if (v->levels[index] < 0)
                continue; /* X9 removed characters have no expectation. */
            if (v->levels[index] != runs[r].level || cursor >= v->order_length ||
                (size_t)v->order[cursor] != index)
                ok = false;
            ++cursor;
        }
    }
    ok = ok && covered == v->length && cursor == v->order_length;
    SBLineRelease(line);
    SBParagraphRelease(p);
    SBAlgorithmRelease(algorithm);
    CHECK(ok);
    return true;
}

static bool characters(const char *path)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    char line[16384];
    vector v = {0};
    size_t lines = 0;
    size_t count = 0;
    bool version = false;
    while (fgets(line, sizeof(line), file))
    {
        ++lines;
        if (strstr(line, "BidiCharacterTest-18.0.0.txt"))
            version = true;
        CHECK(strchr(line, '\n') != NULL || feof(file));
        if (line[0] == '#' || line[0] == '\n')
            continue;
        char *fields[5];
        fields[0] = line;
        for (size_t i = 1; i < 5; ++i)
        {
            char *separator = strchr(fields[i - 1], ';');
            CHECK(separator != NULL);
            *separator = 0;
            fields[i] = separator + 1;
        }
        int input[CAPACITY];
        size_t n;
        CHECK(integers(fields[0], 16, input, &v.length));
        for (size_t i = 0; i < v.length; ++i)
            v.input[i] = (SBUInt32)input[i];
        CHECK(integers(fields[3], 10, v.levels, &n) && n == v.length);
        CHECK(integers(fields[4], 10, v.order, &v.order_length));
        unsigned direction = (unsigned)strtoul(fields[1], NULL, 10);
        int base = (int)strtol(fields[2], NULL, 10);
        if (!evaluate(&v, direction, base))
        {
            fprintf(stderr, "BidiCharacterTest line %zu\n", lines);
            fclose(file);
            return false;
        }
        ++count;
    }
    CHECK(!ferror(file));
    fclose(file);
    CHECK(version && count == 91707);
    printf("PASS BidiCharacterTest Unicode 18.0.0: %zu vectors (levels, base, reorder)\n", count);
    return true;
}

static bool property(const char *name, SBUInt32 *out)
{
    const struct
    {
        const char *name;
        SBUInt32 scalar;
    } cases[] = {{"L", 0x61},     {"R", 0x5d0},    {"AL", 0x627},   {"EN", 0x30},
                 {"AN", 0x660},   {"ES", 0x2b},    {"ET", 0x24},    {"CS", 0x2c},
                 {"NSM", 0x300},  {"BN", 0},       {"B", 0x2029},   {"S", 9},
                 {"WS", 0x20},    {"ON", 0x21},    {"LRE", 0x202a}, {"RLE", 0x202b},
                 {"LRO", 0x202d}, {"RLO", 0x202e}, {"PDF", 0x202c}, {"LRI", 0x2066},
                 {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        if (strcmp(cases[i].name, name) == 0)
        {
            *out = cases[i].scalar;
            return true;
        }
    return false;
}

static bool properties(const char *path, bool negative)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    char line[16384];
    vector v = {0};
    size_t lines = 0;
    size_t vectors = 0;
    size_t cases = 0;
    size_t level_count = 0;
    bool version = false;
    while (fgets(line, sizeof(line), file))
    {
        ++lines;
        if (strstr(line, "BidiTest-18.0.0.txt"))
            version = true;
        CHECK(strchr(line, '\n') != NULL || feof(file));
        if (line[0] == '#' || line[0] == '\n')
            continue;
        if (strncmp(line, "@Levels:", 8) == 0)
        {
            CHECK(integers(line + 8, 10, v.levels, &level_count));
            continue;
        }
        if (strncmp(line, "@Reorder:", 9) == 0)
        {
            CHECK(integers(line + 9, 10, v.order, &v.order_length));
            continue;
        }
        if (line[0] == '@')
            continue;
        char *semi = strchr(line, ';');
        CHECK(semi != NULL);
        *semi = 0;
        unsigned mask = (unsigned)strtoul(semi + 1, NULL, 16);
        v.length = 0;
        char *token = strtok(line, " \t\r\n");
        while (token)
        {
            CHECK(v.length < CAPACITY && property(token, &v.input[v.length]));
            ++v.length;
            token = strtok(NULL, " \t\r\n");
        }
        CHECK(v.length == level_count);
        if (negative && vectors == 0)
            v.levels[0] = 111;
        for (unsigned bit = 0; bit < 3; ++bit)
            if (mask & (1u << bit))
            {
                if (!evaluate(&v, bit == 0 ? 2 : bit - 1, -1))
                {
                    fprintf(stderr, "BidiTest line %zu direction bit %u\n", lines, bit);
                    fclose(file);
                    return false;
                }
                ++cases;
            }
        ++vectors;
    }
    CHECK(!ferror(file));
    fclose(file);
    CHECK(version && vectors == 490846);
    printf("PASS BidiTest Unicode 18.0.0: %zu vectors, %zu direction cases (levels, reorder)\n",
           vectors, cases);
    return true;
}

static bool scripts(void)
{
    const struct
    {
        SBUInt32 scalar;
        const char *tag;
    } cases[] = {{0x18e00, "Jurc"}, {0x18e42, "Jurc"}, {0x19191, "Jurc"}, {0x19192, "Zzzz"},
                 {0x191a0, "Jurc"}, {0x191d2, "Jurc"}, {0x191d3, "Zzzz"}, {0x125a8, "Pcun"},
                 {0x12600, "Pcun"}, {0x1264b, "Pcun"}, {0x1264c, "Xsux"}, {0x3d000, "Seal"},
                 {0x3d100, "Seal"}, {0x3fc3f, "Seal"}, {0x3fc40, "Zzzz"}, {0x61, "Latn"},
                 {0x627, "Arab"},   {0x5d0, "Hebr"},   {0x20, "Zyyy"},    {0x300, "Zinh"},
                 {0x378, "Zzzz"}};

    CHECK(strcmp(SBVersionGetString(), "3.0.0") == 0);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        SBUInt32 tag = SBScriptGetUnicodeTag(SBCodepointGetScript(cases[i].scalar));
        unsigned char bytes[4] = {(unsigned char)(tag >> 24), (unsigned char)(tag >> 16),
                                  (unsigned char)(tag >> 8), (unsigned char)tag};
        if (memcmp(bytes, cases[i].tag, 4) != 0)
            fprintf(stderr, "script U+%04x: %.4s expected %s\n", cases[i].scalar, bytes,
                    cases[i].tag);
        CHECK(memcmp(bytes, cases[i].tag, 4) == 0);
    }
    puts("PASS Unicode 18 script ranges: Jurc Pcun Seal; Latn Arab Hebr Zyyy Zinh Zzzz controls");
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4)
        return 2;
    if (!scripts() || !properties(argv[1], argc == 4) || !characters(argv[2]))
        return 1;
    return 0;
}
