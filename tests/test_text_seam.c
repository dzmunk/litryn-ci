/* Where an edit's text joins the kept text beside it as it is displayed (src/text_seam.h), by the
 * rules of UAX #29, case by case. */
#include "test.h"
#include "text_seam.h"
#include <stdlib.h>

#define ACUTE "\xCC\x81"
#define JOINER "\xE2\x80\x8D"
#define WOMAN "\xF0\x9F\x91\xA9"
#define TONE "\xF0\x9F\x8F\xBD"
#define FLAG_D "\xF0\x9F\x87\xA9"
#define FLAG_E "\xF0\x9F\x87\xAA"
#define FLAG_F "\xF0\x9F\x87\xAB"
#define FLAG_R "\xF0\x9F\x87\xB7"
#define KA "\xE0\xA4\x95"
#define VIRAMA "\xE0\xA5\x8D"
#define SSA "\xE0\xA4\xB7"
#define GA "\xEA\xB0\x80"
#define KIYEOK "\xE1\x86\xA8"
#define NUMBER_SIGN "\xD8\x80"

static const struct
{
    const char *left, *typed, *right;
    bool apart;
    size_t joined;
} seams[] = {
    {"a", "", "b", true, 0},
    {"a", "b", "c", true, 0},
    {"a", "", "", true, 0},
    {"", "", ACUTE, true, 0},
    {"a", "", ACUTE "b", false, 2},
    {"a", "", ACUTE ACUTE "b", false, 4},
    {"a" ACUTE, "", ACUTE, false, 2},
    {"a", ACUTE, "b", false, 0},
    {"a", "\t", ACUTE, false, 2},
    /* Regional indicators go by twos, counted from the first of them. */
    {FLAG_D, "", FLAG_E "a", false, 4},
    {FLAG_D FLAG_E, "", FLAG_F FLAG_R, true, 0},
    {FLAG_D FLAG_E FLAG_F, "", FLAG_R FLAG_D, false, 4},
    {FLAG_D FLAG_E FLAG_F, FLAG_R, FLAG_D, false, 0},
    {"a" ACUTE FLAG_D, "", FLAG_E, false, 4},
    /* A joiner joins two pictographs, whatever extends the first, and nothing else. */
    {WOMAN JOINER, "", WOMAN, false, 4},
    {WOMAN TONE JOINER, "", WOMAN "a", false, 4},
    {"a" JOINER, "", WOMAN, true, 0},
    {WOMAN, "", WOMAN, true, 0},
    {WOMAN, JOINER, WOMAN, false, 4},
    /* A virama joins the consonants beside it, whatever extends the first. */
    {KA VIRAMA, "", SSA, false, 3},
    {KA VIRAMA JOINER, "", SSA, false, 3},
    {KA ACUTE VIRAMA, "", SSA, false, 3},
    {KA, "", SSA, true, 0},
    {GA, "", KIYEOK GA, false, 3},
    {GA KIYEOK, "", GA, true, 0},
    {NUMBER_SIGN, "", "1", false, 1},
};

static bool seam_is(const unsigned char *left, size_t length, size_t i)
{
    bool apart;
    size_t joined;
    CHECK(litryn_text_seam(left, length, (const unsigned char *)seams[i].typed,
                           strlen(seams[i].typed), (const unsigned char *)seams[i].right,
                           strlen(seams[i].right), &apart, &joined) == LITRYN_OK);
    if (apart != seams[i].apart || joined != seams[i].joined)
    {
        fprintf(stderr, "seam %zu after %zu bytes: %s, %zu joined\n", i, length,
                apart ? "apart" : "one grapheme", joined);
        return false;
    }
    return true;
}

/* What stands before the last letter of the kept text decides nothing and is not read, however
 * much there is of it: bytes that are no text stand there. */
static bool seams_told(void)
{
    enum
    {
        BEFORE = 1 << 16
    };

    unsigned char *kept = malloc(BEFORE + 64);
    CHECK(kept);
    memset(kept, 0xFF, BEFORE);
    kept[BEFORE - 1] = 'a';
    for (size_t i = 0; i < sizeof(seams) / sizeof(*seams); ++i)
    {
        const size_t length = strlen(seams[i].left);
        memcpy(kept + BEFORE, seams[i].left, length);
        CHECK(seam_is((const unsigned char *)seams[i].left, length, i));
        CHECK(!length || seam_is(kept, BEFORE + length, i));
    }
    free(kept);
    return true;
}

int main(void)
{
    CHECK(seams_told());
    puts("PASS an edit's seams, read from the last letter before it");
    return 0;
}
