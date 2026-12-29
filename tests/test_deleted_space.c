/* Which space goes with a deleted selection (src/deleted_space.h), row by row, against tables
 * written by hand. */
#include "deleted_space.h"
#include "test.h"

/* W a word, S a space, L a line ending, E an edge, O an opening mark, C a closing one, Q a
 * quotation mark. */
static const char letters[] = "WSLEOCQ";

static litryn_deleted_beside beside(char letter)
{
    size_t i = 0;
    while (letters[i] != letter)
    {
        ++i;
    }
    return (litryn_deleted_beside)i;
}

typedef struct character
{
    litryn_u32 scalar;
    char kind;
} character;

static const character characters[] = {
    {'a', 'W'},    {'7', 'W'},    {0xE9, 'W'},   {0x5B57, 'W'}, {'-', 'W'},    {0x2013, 'W'},
    {0x2014, 'W'}, {'/', 'W'},    {'%', 'W'},    {'&', 'W'},    {'@', 'W'},    {0xBF, 'W'},
    {0xA1, 'W'},   {0xB7, 'W'},   {',', 'C'},    {'.', 'C'},    {';', 'C'},    {':', 'C'},
    {'!', 'C'},    {'?', 'C'},    {0x2026, 'C'}, {')', 'C'},    {']', 'C'},    {'}', 'C'},
    {0x300D, 'C'}, {0x300B, 'C'}, {0xFF09, 'C'}, {'(', 'O'},    {'[', 'O'},    {'{', 'O'},
    {0x300C, 'O'}, {0x300A, 'O'}, {0xFF08, 'O'}, {0x201E, 'O'}, {0x201A, 'O'}, {'\'', 'Q'},
    {'"', 'Q'},    {0x2018, 'Q'}, {0x2019, 'Q'}, {0x201C, 'Q'}, {0x201D, 'Q'}, {0xAB, 'Q'},
    {0xBB, 'Q'},   {0x2039, 'Q'}, {0x203A, 'Q'}};

/* What a quotation mark is by what stands beyond it, W S L E O C in turn. */
static const char quoted_before[] = "WOOOOW";
static const char quoted_after[] = "WCCCWC";

/* What stands before the selection down, what stands after it across, W S L E O C: `<` the space
 * before goes, `>` the one after it, `.` neither. */
static const char spaces[6][7] = {
    "......", /* W */
    ".><<.<", /* S */
    ".>><.<", /* L */
    ".>>...", /* E */
    ".>>...", /* O */
    "......", /* C */
};

static bool characters_told(void)
{
    for (size_t i = 0; i < sizeof(characters) / sizeof(characters[0]); ++i)
    {
        const litryn_deleted_beside is = litryn_deleted_beside_of(characters[i].scalar);
        if (is != beside(characters[i].kind))
        {
            fprintf(stderr, "U+%04X is %c, not %c\n", (unsigned)characters[i].scalar, letters[is],
                    characters[i].kind);
            return false;
        }
    }
    return true;
}

static bool quotes_told(void)
{
    for (size_t i = 0; i < 6; ++i)
    {
        const litryn_deleted_beside beyond = beside(letters[i]);
        CHECK(litryn_deleted_quote(beyond, false) == beside(quoted_before[i]));
        CHECK(litryn_deleted_quote(beyond, true) == beside(quoted_after[i]));
    }
    return true;
}

static bool spaces_told(void)
{
    for (size_t before = 0; before < 6; ++before)
    {
        for (size_t after = 0; after < 6; ++after)
        {
            const litryn_deleted_space goes =
                litryn_deleted_space_of(beside(letters[before]), beside(letters[after]));
            const char told = goes == LITRYN_DELETED_SPACE_BEFORE  ? '<'
                              : goes == LITRYN_DELETED_SPACE_AFTER ? '>'
                                                                   : '.';
            if (told != spaces[before][after])
            {
                fprintf(stderr, "%c before and %c after: %c, not %c\n", letters[before],
                        letters[after], told, spaces[before][after]);
                return false;
            }
        }
    }
    return true;
}

int main(void)
{
    CHECK(characters_told());
    CHECK(quotes_told());
    CHECK(spaces_told());
    return 0;
}
