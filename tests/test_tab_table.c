#include "tab_table.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

/* A list of `count` stops an inch apart from `first` inches, each with `leader` as its leader. */
static litryn_tab_stops list_of(litryn_tab_stop *stops, size_t count, uint64_t first,
                                const char *leader)
{
    const size_t length = leader ? strlen(leader) : 0;
    for (size_t i = 0; i < count; ++i)
    {
        stops[i] = (litryn_tab_stop){.at_numerator = first + i,
                                     .at_denominator = 1,
                                     .leader_length = length,
                                     .align = (unsigned char)(i % 4)};
    }
    return (litryn_tab_stops){.stop = stops, .count = count, .text = (const unsigned char *)leader};
}

static bool same(const litryn_tab_stops *a, const litryn_tab_stops *b)
{
    if (a->count != b->count)
    {
        return false;
    }
    for (size_t i = 0; i < a->count; ++i)
    {
        const litryn_tab_stop *x = &a->stop[i], *y = &b->stop[i];
        if (x->at_numerator != y->at_numerator || x->at_denominator != y->at_denominator ||
            x->align != y->align || x->end != y->end || x->leader_length != y->leader_length ||
            (x->leader_length &&
             memcmp(a->text + x->leader, b->text + y->leader, x->leader_length)))
        {
            return false;
        }
    }
    return true;
}

/* Every word a list gives for a key, into out; how many. */
static size_t words_of(const litryn_tab_stops *s, uint64_t *out, size_t capacity)
{
    litryn_tab_words w = {0};
    size_t n = 0;
    uint64_t word = 0;
    while (litryn_tab_stops_word(s, &w, &word))
    {
        CHECK(n < capacity);
        out[n++] = word;
    }
    return n;
}

/* The engine's own lists have fixed handles in every table; an equal list written in a document
 * is theirs too. Equal lists share one handle, unequal ones never do, however many stops and
 * however long a leader. */
static void shares_lists(void)
{
    litryn_tab_table t;
    CHECK(litryn_tab_table_init(&t, litryn_allocator_system()) == LITRYN_OK);
    litryn_tab_stops read;
    CHECK(litryn_tab_table_stops(NULL, (litryn_tab_held){.list = LITRYN_TAB_LIST_EQUATION}, &read));
    CHECK(read.count == 2 && read.stop[0].align == LITRYN_TAB_ALIGN_CENTER && read.stop[1].end);
    const litryn_tab_stop end = {.at_denominator = 1, .align = LITRYN_TAB_ALIGN_END, .end = true};
    size_t h = 0;
    CHECK(litryn_tab_table_intern(&t, &(litryn_tab_stops){.stop = &end, .count = 1}, &h) ==
              LITRYN_OK &&
          h == LITRYN_TAB_LIST_LINE_END);
    CHECK(litryn_tab_table_intern(&t, &(litryn_tab_stops){0}, &h) == LITRYN_OK &&
          h == LITRYN_TAB_LIST_NONE);
    CHECK(t.lists.length == 0);

    /* Two hundred stops, each with a leader of three hundred bytes. */
    static litryn_tab_stop many[200], again[200];
    char leader[301];
    memset(leader, '.', 300);
    leader[300] = 0;
    leader[299] = ' ';
    const litryn_tab_stops a = list_of(many, 200, 1, leader);
    size_t first = 0, second = 0;
    CHECK(litryn_tab_table_intern(&t, &a, &first) == LITRYN_OK &&
          first >= LITRYN_TAB_LIST_BUILT_IN);
    const litryn_tab_stops b = list_of(again, 200, 1, leader);
    CHECK(litryn_tab_table_intern(&t, &b, &second) == LITRYN_OK && second == first);
    CHECK(litryn_tab_table_stops(
        &t, (litryn_tab_held){.size_numerator = 1, .size_denominator = 2, .list = first}, &read));
    CHECK(same(&read, &a) && read.size_numerator == 1 && read.size_denominator == 2);
    /* A leader differing only in its last byte is another list, and gives other words. */
    char other[301];
    memcpy(other, leader, sizeof(other));
    other[299] = '.';
    const litryn_tab_stops c = list_of(again, 200, 1, other);
    CHECK(litryn_tab_table_intern(&t, &c, &second) == LITRYN_OK && second != first);
    static uint64_t wa[16384], wc[16384];
    const size_t na = words_of(&a, wa, 16384), nc = words_of(&c, wc, 16384);
    CHECK(na == nc && memcmp(wa, wc, na * sizeof(uint64_t)));
    /* Many lists: the index grows and every handle still reads its own list. */
    size_t handles[1000];
    litryn_tab_stop one[3];
    for (size_t i = 0; i < 1000; ++i)
    {
        const litryn_tab_stops l = list_of(one, 1 + i % 3, i + 1, i % 2 ? "-" : NULL);
        CHECK(litryn_tab_table_intern(&t, &l, &handles[i]) == LITRYN_OK);
    }
    for (size_t i = 0; i < 1000; ++i)
    {
        const litryn_tab_stops l = list_of(one, 1 + i % 3, i + 1, i % 2 ? "-" : NULL);
        CHECK(litryn_tab_table_stops(&t, (litryn_tab_held){.list = handles[i]}, &read) &&
              same(&read, &l));
        size_t h2 = 0;
        CHECK(litryn_tab_table_intern(&t, &l, &h2) == LITRYN_OK && h2 == handles[i]);
    }
    /* A translation into a table holding other lists: the same list, under its own handle there,
     * but for the engine's own lists, whose handles are the same in every table. */
    litryn_tab_table u;
    CHECK(litryn_tab_table_init(&u, litryn_allocator_system()) == LITRYN_OK);
    const litryn_tab_stops l = list_of(one, 2, 5000, NULL);
    size_t other_list = 0;
    CHECK(litryn_tab_table_intern(&u, &l, &other_list) == LITRYN_OK &&
          other_list == LITRYN_TAB_LIST_BUILT_IN);
    CHECK(litryn_tab_table_translate(&u, &t, first, &h) == LITRYN_OK && h == other_list + 1);
    CHECK(litryn_tab_table_stops(&u, (litryn_tab_held){.list = h}, &read) && same(&read, &a));
    size_t twice = 0;
    CHECK(litryn_tab_table_translate(&u, &t, first, &twice) == LITRYN_OK && twice == h);
    CHECK(litryn_tab_table_translate(&t, &t, second, &twice) == LITRYN_OK && twice == second);
    CHECK(litryn_tab_table_translate(&u, NULL, LITRYN_TAB_LIST_EQUATION, &twice) == LITRYN_OK &&
          twice == LITRYN_TAB_LIST_EQUATION);
    CHECK(litryn_tab_table_translate(&u, NULL, first, &twice) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_tab_table_translate(&u, &t, SIZE_MAX, &twice) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(u.lists.length == 2);
    CHECK(!litryn_tab_table_stops(&u, (litryn_tab_held){.list = SIZE_MAX}, &read) && !read.count);
    /* Equal across tables by their stops, in one by their handles; no handle of none is. */
    CHECK(litryn_tab_table_equal(&t, first, &u, h) &&
          litryn_tab_table_equal(&t, first, &t, first) &&
          litryn_tab_table_equal(NULL, LITRYN_TAB_LIST_LINE_END, &u, LITRYN_TAB_LIST_LINE_END) &&
          !litryn_tab_table_equal(&t, second, &u, h) &&
          !litryn_tab_table_equal(&t, first, &u, other_list) &&
          !litryn_tab_table_equal(&t, first, &t, second) &&
          !litryn_tab_table_equal(&t, SIZE_MAX, &u, SIZE_MAX));
    litryn_tab_table_destroy(&u);
    litryn_tab_table_destroy(&t);
    puts("PASS tab lists: fixed engine lists, any number of stops and any leader length, one "
         "handle per distinct list, translated and compared across tables");
}

/* Every allocation may fail: an intern or a translation reports it, and every handle reads as
 * before. */
static void allocation_failure(void)
{
    static litryn_tab_stop stops[40];
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_tab_table t;
        litryn_result r = litryn_tab_table_init(&t, test_allocator_make(&state));
        size_t handles[20] = {0};
        size_t made = 0;
        for (size_t i = 0; r == LITRYN_OK && i < 20; ++i)
        {
            const litryn_tab_stops l = list_of(stops, 1 + i * 2, i + 1, "· ");
            r = litryn_tab_table_intern(&t, &l, &handles[i]);
            made += r == LITRYN_OK;
        }
        for (size_t i = 0; i < made; ++i)
        {
            const litryn_tab_stops l = list_of(stops, 1 + i * 2, i + 1, "· ");
            litryn_tab_stops read;
            CHECK(litryn_tab_table_stops(&t, (litryn_tab_held){.list = handles[i]}, &read) &&
                  same(&read, &l));
        }
        litryn_tab_table u;
        if (r == LITRYN_OK)
        {
            r = litryn_tab_table_init(&u, test_allocator_make(&state));
            for (size_t i = 0; r == LITRYN_OK && i < 20; ++i)
            {
                size_t h = 0;
                const size_t before = u.lists.length;
                r = litryn_tab_table_translate(&u, &t, handles[19 - i], &h);
                CHECK(r == LITRYN_OK ? h == LITRYN_TAB_LIST_BUILT_IN + i
                                     : u.lists.length == before);
            }
            litryn_tab_table_destroy(&u);
        }
        litryn_tab_table_destroy(&t);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS tab lists: every allocation failure reported, earlier handles kept");
}

/* Lengths past the address space are refused, never wrapped. */
static void overflow(void)
{
    litryn_tab_table t;
    CHECK(litryn_tab_table_init(&t, litryn_allocator_system()) == LITRYN_OK);
    const unsigned char text[2] = {'.', '.'};
    const litryn_tab_stop huge[2] = {
        {.at_numerator = 1, .at_denominator = 1, .leader_length = 1},
        {.at_numerator = 2, .at_denominator = 1, .leader = 1, .leader_length = SIZE_MAX}};
    size_t h = 0;
    CHECK(litryn_tab_table_intern(&t, &(litryn_tab_stops){.stop = huge, .count = 2, .text = text},
                                  &h) == LITRYN_ERROR_LIMIT);
    CHECK(t.lists.length == 0 && t.stops.length == 0 && t.text.length == 0);
    CHECK(litryn_tab_table_intern(&t, &(litryn_tab_stops){.count = 1}, &h) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_tab_table_destroy(&t);
    puts("PASS tab lists: lengths past the address space refused");
}

int main(void)
{
    shares_lists();
    allocation_failure();
    overflow();
    return EXIT_SUCCESS;
}
