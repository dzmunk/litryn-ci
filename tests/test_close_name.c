/* The current names closest to one that names nothing (src/close_name.h): cases worked out by hand,
 * then names drawn at random against a reference that counts edits and orders names by itself. */
#include "close_name.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

/* Offers the names of `offered`, a space between two, and writes those found to be close to `out`
 * the same way. */
static void find(litryn_close_name *search, const char *offered, char *out)
{
    size_t count = 0;
    for (const char *at = offered; *at; at += strspn(at, " "))
    {
        const size_t length = strcspn(at, " ");
        litryn_close_name_offer(search, at, length);
        at += length;
    }
    const litryn_close_found *found = litryn_close_name_found(search, &count);
    for (size_t i = 0; i < count; ++i)
    {
        if (i)
        {
            *out++ = ' ';
        }
        memcpy(out, found[i].name, found[i].length);
        out += found[i].length;
    }
    *out = '\0';
}

static void check_close(litryn_allocator allocator, const char *written, const char *offered,
                        const char *close)
{
    char found[2048];
    litryn_close_name search;
    CHECK(strlen(offered) < sizeof(found));
    CHECK(litryn_close_name_start(&search, allocator, (const unsigned char *)written,
                                  strlen(written)) == LITRYN_OK);
    find(&search, offered, found);
    litryn_close_name_finish(&search);
    litryn_close_name_finish(&search);
    if (strcmp(found, close))
    {
        fprintf(stderr, "close to %s of %s: %s, expected %s\n", written, offered, found, close);
        exit(EXIT_FAILURE);
    }
}

static void test_by_hand(void)
{
    static const struct
    {
        const char *written, *offered, *close;
    } cases[] = {
        /* A letter less, more or another, or two neighbours swapped: one edit each. */
        {"emp", "emph strong", "emph"},
        {"emphh", "emph strong", "emph"},
        {"enph", "emph strong", "emph"},
        {"emhp", "emph strong", "emph"},
        /* A name of four letters or fewer may be one edit away, a longer one two. */
        {"mhpe", "emph", ""},
        {"haedign", "heading", "heading"},
        {"haedigm", "heading", ""},
        {"zzzzzz", "emph heading", ""},
        /* The nearest first, then the nearest in letter case, then the first in byte order. */
        {"titel", "tile title", "title tile"},
        {"Strong", "Strung strong", "strong Strung"},
        {"Strng", "strong Strong", "Strong strong"},
        {"cat", "car cab bat", "bat cab car"},
        {"head", "heads he", "heads"},
        {"heads", "headsup headset", "headset headsup"},
        /* Three at most, each once, whichever are offered first. */
        {"cat", "cut cot cut car cab bat bat", "bat cab car"},
        {"cat", "bat bat cab car cot cut", "bat cab car"},
        /* A name there is has no close one. */
        {"emph", "emphs emph empha", ""},
        {"emph", "", ""},
        {"", "a b", ""},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        check_close((litryn_allocator){0}, cases[i].written, cases[i].offered, cases[i].close);
    }
    printf("PASS close names: %zu cases worked out by hand\n", sizeof(cases) / sizeof(*cases));
}

/* `section-` forty times and `end`, a space before it unless it is the first in `out`. */
static void add_long(char *out, const char *end)
{
    strcat(out, *out ? " " : "");
    for (size_t i = 0; i < 40; ++i)
    {
        strcat(out, "section-");
    }
    strcat(out, end);
}

/* Names longer than what a search holds itself, for which it allocates once. */
static void test_long(void)
{
    char written[512] = "";
    char offered[2048] = "";
    char close[1024] = "";
    add_long(written, "itnro");
    add_long(offered, "Intro");
    add_long(offered, "outro");
    add_long(offered, "intro");
    add_long(offered, "intro-extra");
    add_long(close, "intro");
    add_long(close, "Intro");
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    check_close(allocator, written, offered, close);
    check_close(allocator, written, written, "");
    CHECK(state.allocations == 2 && !state.live_count);

    litryn_close_name search;
    char found[16];
    state.fail = true;
    CHECK(litryn_close_name_start(&search, allocator, (const unsigned char *)written,
                                  strlen(written)) == LITRYN_ERROR_OUT_OF_MEMORY);
    find(&search, offered, found);
    CHECK(!*found);
    litryn_close_name_finish(&search);
    CHECK(!state.live_count && !state.metadata_error);
    puts("PASS close names: names of any length, and none without the memory for one");
}

enum
{
    MOST_NAMES = 9,  /* Offered to one search. */
    MOST_LETTERS = 6 /* Of a name. */
};

static char letter(char c, bool fold)
{
    return fold && c < 'a' ? (char)(c - 'A' + 'a') : c;
}

/* The reference: the edits between a[0 .. n) and b[0 .. m), each way their ends can go tried. */
static size_t edits_between(const char *a, size_t n, const char *b, size_t m, bool fold)
{
    if (!n || !m)
    {
        return n + m;
    }
    const char x = letter(a[n - 1], fold);
    const char y = letter(b[m - 1], fold);
    size_t least = edits_between(a, n - 1, b, m - 1, fold) + (x != y);
    const size_t more = edits_between(a, n, b, m - 1, fold) + 1;
    const size_t less = edits_between(a, n - 1, b, m, fold) + 1;
    least = more < least ? more : least;
    least = less < least ? less : least;
    if (n > 1 && m > 1 && x == letter(b[m - 2], fold) && y == letter(a[n - 2], fold))
    {
        const size_t swapped = edits_between(a, n - 2, b, m - 2, fold) + 1;
        least = swapped < least ? swapped : least;
    }
    return least;
}

typedef struct ranked
{
    size_t edits, exact; /* Letter case aside, and in it. */
    const char *name;
} ranked;

static int in_order(const void *left, const void *right)
{
    const ranked *a = left;
    const ranked *b = right;
    return a->edits != b->edits   ? (a->edits > b->edits) - (a->edits < b->edits)
           : a->exact != b->exact ? (a->exact > b->exact) - (a->exact < b->exact)
                                  : strcmp(a->name, b->name);
}

/* The reference's choice of `count` names: all of them ranked, the first three that differ. */
static void choose(const char *written, char names[][MOST_LETTERS + 1], size_t count, char *out)
{
    const size_t length = strlen(written);
    ranked all[MOST_NAMES];
    size_t kept = 0;
    size_t taken = 0;
    *out = '\0';
    for (size_t i = 0; i < count; ++i)
    {
        const size_t letters = strlen(names[i]);
        const ranked one = {.edits = edits_between(written, length, names[i], letters, true),
                            .exact = edits_between(written, length, names[i], letters, false),
                            .name = names[i]};
        if (!one.exact)
        {
            return;
        }
        if (one.edits <= (length <= 4 ? 1u : 2u))
        {
            all[kept++] = one;
        }
    }
    qsort(all, kept, sizeof(*all), in_order);
    for (size_t i = 0; i < kept && taken < 3; ++i)
    {
        if (!i || strcmp(all[i].name, all[i - 1].name))
        {
            strcat(strcat(out, taken++ ? " " : ""), all[i].name);
        }
    }
}

static uint32_t draw(uint32_t *random, uint32_t below)
{
    *random = *random * 1664525u + 1013904223u;
    return (*random >> 12) % below;
}

static void draw_name(uint32_t *random, char *out)
{
    const size_t length = 1 + draw(random, MOST_LETTERS);
    for (size_t i = 0; i < length; ++i)
    {
        out[i] = "abcAB"[draw(random, 5)];
    }
    out[length] = '\0';
}

static void test_against_reference(void)
{
    const size_t searches = test_size_reduced() ? 1000 : 10000;
    size_t suggested = 0;
    uint32_t random = 7;
    for (size_t i = 0; i < searches; ++i)
    {
        char written[MOST_LETTERS + 1];
        char names[MOST_NAMES][MOST_LETTERS + 1];
        char offered[MOST_NAMES * (MOST_LETTERS + 1) + 1] = "";
        char close[MOST_NAMES * (MOST_LETTERS + 1) + 1];
        const size_t count = 1 + draw(&random, MOST_NAMES);
        draw_name(&random, written);
        for (size_t k = 0; k < count; ++k)
        {
            draw_name(&random, names[k]);
            strcat(strcat(offered, k ? " " : ""), names[k]);
        }
        choose(written, names, count, close);
        suggested += *close != '\0';
        check_close((litryn_allocator){0}, written, offered, close);
    }
    CHECK(suggested > searches / 4);
    printf("PASS close names: %zu searches as the reference has them, %zu with names\n", searches,
           suggested);
}

int main(void)
{
    test_by_hand();
    test_long();
    test_against_reference();
    return EXIT_SUCCESS;
}
