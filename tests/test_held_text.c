#include "held_text.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* `length` bytes of a name: lowercase letters, by position. */
static void name_of(char *bytes, size_t length, unsigned seed)
{
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = (char)('a' + (seed + i) % 26);
    }
}

/* A name of each length around the old 64-byte field and far past it is held whole, NUL-ended,
 * and stays where it is while more are held: a name of no bytes is "" and takes nothing. */
static void boundaries(void)
{
    static const size_t lengths[] = {0, 1, 63, 64, 65, 300, 4095, 4096, 5000, 1};

    enum
    {
        COUNT = sizeof(lengths) / sizeof(lengths[0])
    };

    static char expected[COUNT][5001];
    test_allocator_state state = {0};
    litryn_held_text text;
    litryn_held_text_init(&text, test_allocator_make(&state));
    const char *held[COUNT];
    for (size_t i = 0; i < COUNT; ++i)
    {
        name_of(expected[i], lengths[i], (unsigned)i);
        expected[i][lengths[i]] = '\0';
        CHECK(litryn_held_text_hold(&text, expected[i], lengths[i], &held[i]) == LITRYN_OK);
    }
    CHECK(held[0][0] == '\0' && state.allocations >= 1);
    for (size_t i = 0; i < COUNT; ++i)
    {
        CHECK(strlen(held[i]) == lengths[i] && !strcmp(held[i], expected[i]));
    }
    const char *copy = NULL;
    CHECK(litryn_held_text_copy(&text, held[7], &copy) == LITRYN_OK);
    CHECK(copy != held[7] && !strcmp(copy, expected[7]));
    CHECK(litryn_held_text_copy(&text, NULL, &copy) == LITRYN_OK && !strcmp(copy, ""));
    char *made = NULL;
    CHECK(litryn_held_text_make(&text, 0, &made) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_held_text_make(&text, 3, &made) == LITRYN_OK && made[3] == '\0');
    memcpy(made, "abc", 3);
    CHECK(!strcmp(made, "abc") && !strcmp(held[8], expected[8]));
    CHECK(litryn_held_text_bytes(&text) >= 4096 + 5001);
    litryn_held_text_destroy(&text);
    litryn_held_text_destroy(&text);
    CHECK(state.live_count == 0 && litryn_held_text_bytes(&text) == 0);
    puts("PASS held text: names of 0 to 5000 bytes held whole and where they were");
}

/* A length past what memory can address is refused before anything is read or taken. */
static void overflow(void)
{
    test_allocator_state state = {0};
    litryn_held_text text;
    litryn_held_text_init(&text, test_allocator_make(&state));
    const char *out = "unchanged";
    char *made = NULL;
    CHECK(litryn_held_text_hold(&text, "x", SIZE_MAX, &out) == LITRYN_ERROR_OVERFLOW);
    CHECK(litryn_held_text_hold(&text, "x", SIZE_MAX - 1, &out) == LITRYN_ERROR_OVERFLOW);
    CHECK(litryn_held_text_make(&text, SIZE_MAX, &made) == LITRYN_ERROR_OVERFLOW);
    CHECK(!strcmp(out, "unchanged") && !made && state.attempts == 0);
    litryn_held_text_destroy(&text);
    puts("PASS held text: lengths past SIZE_MAX refused");
}

/* Every allocation may fail: the hold reports it, holds nothing, and every name held before
 * reads as it did. */
static void allocation_failure(void)
{
    static char name[6000];
    name_of(name, sizeof(name), 7);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_held_text text;
        litryn_held_text_init(&text, test_allocator_make(&state));
        const char *held[40];
        size_t made = 0;
        litryn_result r = LITRYN_OK;
        for (size_t i = 0; r == LITRYN_OK && i < 40; ++i)
        {
            const char *out = NULL;
            r = litryn_held_text_hold(&text, name, 1 + i * 150, &out);
            if (r == LITRYN_OK)
            {
                held[made++] = out;
            }
            else
            {
                CHECK(out == NULL);
            }
        }
        for (size_t i = 0; i < made; ++i)
        {
            CHECK(strlen(held[i]) == 1 + i * 150 && !memcmp(held[i], name, 1 + i * 150));
        }
        litryn_held_text_destroy(&text);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS held text: every allocation failure reported, earlier names kept");
}

/* Names held once: equal names, however long, are one pointer, held whole and NUL-ended; a name
 * of no bytes is "" and takes nothing; the table grows past many names and keeps every one. */
static void names_once(void)
{
    static const size_t lengths[] = {0, 1, 63, 64, 65, 300, 5000};

    enum
    {
        COUNT = sizeof(lengths) / sizeof(lengths[0])
    };

    static char bytes[COUNT][5001];
    test_allocator_state state = {0};
    litryn_held_names names;
    litryn_held_names_init(&names, test_allocator_make(&state));
    CHECK(!litryn_held_names_find(&names, "none"));
    const char *held[COUNT];
    for (size_t i = 0; i < COUNT; ++i)
    {
        name_of(bytes[i], lengths[i], 3);
        CHECK(litryn_held_names_hold(&names, bytes[i], lengths[i], &held[i]) == LITRYN_OK);
        CHECK(strlen(held[i]) == lengths[i] && !memcmp(held[i], bytes[i], lengths[i]));
    }
    CHECK(held[0][0] == '\0');
    for (size_t i = 0; i < COUNT; ++i)
    {
        const char *again = NULL;
        CHECK(litryn_held_names_hold(&names, bytes[i], lengths[i], &again) == LITRYN_OK);
        CHECK(again == held[i]);
        CHECK(litryn_held_names_copy(&names, held[i], &again) == LITRYN_OK && again == held[i]);
    }
    /* A name is found without holding it, one that is not there neither. */
    const size_t taken = litryn_held_names_bytes(&names);
    CHECK(litryn_held_names_find(&names, bytes[5]) == held[5]);
    CHECK(!litryn_held_names_find(&names, "none") && !litryn_held_names_find(&names, ""));
    CHECK(litryn_held_names_bytes(&names) == taken);
    /* A prefix is a name of its own. */
    const char *prefix = NULL;
    CHECK(litryn_held_names_hold(&names, bytes[6], 299, &prefix) == LITRYN_OK);
    CHECK(prefix != held[5] && strlen(prefix) == 299);
    /* Many names: the table grows, and each is found where it was. */
    const char *many[500];
    for (size_t i = 0; i < 500; ++i)
    {
        char name[16];
        const int n = snprintf(name, sizeof(name), "n%zu", i);
        CHECK(litryn_held_names_hold(&names, name, (size_t)n, &many[i]) == LITRYN_OK);
    }
    for (size_t i = 0; i < 500; ++i)
    {
        char name[16];
        const int n = snprintf(name, sizeof(name), "n%zu", i);
        const char *again = NULL;
        CHECK(litryn_held_names_hold(&names, name, (size_t)n, &again) == LITRYN_OK &&
              again == many[i] && !strcmp(again, name));
    }
    CHECK(litryn_held_names_bytes(&names) >= 5001 + 500);
    CHECK(litryn_held_names_hold(&names, "x", SIZE_MAX, &prefix) == LITRYN_ERROR_OVERFLOW);
    litryn_held_names_destroy(&names);
    litryn_held_names_destroy(&names);
    CHECK(state.live_count == 0);
    puts("PASS held names: equal names of 0 to 5000 bytes are one pointer, held whole");
}

/* Every allocation of holding names may fail: the hold reports it and holds nothing, every name
 * held before is still found as it was, and nothing is left when they are destroyed. */
static void names_allocation_failure(void)
{
    static char name[6000];
    name_of(name, sizeof(name), 11);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_held_names names;
        litryn_held_names_init(&names, test_allocator_make(&state));
        const char *held[80];
        size_t made = 0;
        litryn_result r = LITRYN_OK;
        for (size_t i = 0; r == LITRYN_OK && i < 80; ++i)
        {
            const char *out = NULL;
            const size_t taken = litryn_held_names_bytes(&names);
            r = litryn_held_names_hold(&names, name, 1 + i * 70, &out);
            if (r == LITRYN_OK)
            {
                held[made++] = out;
            }
            else
            {
                /* Nothing held: neither the table nor the text grew. */
                char spelled[1 + 79 * 70 + 1];
                memcpy(spelled, name, 1 + i * 70);
                spelled[1 + i * 70] = '\0';
                CHECK(out == NULL && litryn_held_names_bytes(&names) == taken &&
                      !litryn_held_names_find(&names, spelled));
            }
        }
        for (size_t i = 0; i < made; ++i)
        {
            const char *again = NULL;
            CHECK(strlen(held[i]) == 1 + i * 70 && !memcmp(held[i], name, 1 + i * 70));
            CHECK(litryn_held_names_hold(&names, name, 1 + i * 70, &again) == LITRYN_OK &&
                  again == held[i]);
        }
        litryn_held_names_destroy(&names);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS held names: every allocation failure reported, earlier names kept");
}

/* Names shared: what one holds the other finds at the same place, before and after either holds
 * more, and it stays there until the last of them is destroyed, in whichever order; text held
 * beside them too. Sets compare by their spellings. */
static void names_shared(void)
{
    for (int first_goes_first = 0; first_goes_first < 2; ++first_goes_first)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        litryn_held_names first;
        litryn_held_names second;
        litryn_held_names apart;
        litryn_held_names_init(&first, a);
        litryn_held_names_init(&apart, a);
        const char *one = NULL;
        const char *two = NULL;
        const char *other = NULL;
        CHECK(litryn_held_names_within(&first, &apart));
        CHECK(litryn_held_names_copy(&first, "one", &one) == LITRYN_OK);
        litryn_held_names_share(&second, &first);
        CHECK(litryn_held_names_copy(&second, "two", &two) == LITRYN_OK);
        CHECK(litryn_held_names_find(&second, "one") == one &&
              litryn_held_names_find(&first, "two") == two);
        CHECK(!litryn_held_names_within(&first, &apart) &&
              litryn_held_names_within(&apart, &first));
        CHECK(litryn_held_names_copy(&apart, "two", &other) == LITRYN_OK && other != two);
        CHECK(litryn_held_names_within(&apart, &first) &&
              !litryn_held_names_within(&first, &apart));
        CHECK(litryn_held_names_copy(&apart, "one", &other) == LITRYN_OK);
        CHECK(litryn_held_names_within(&first, &apart));
        litryn_held_text *text = NULL;
        const char *beside = NULL;
        CHECK(litryn_held_names_text(&second, &text) == LITRYN_OK &&
              litryn_held_text_hold(text, "beside", 6, &beside) == LITRYN_OK);
        CHECK(!litryn_held_names_find(&first, "beside"));
        litryn_held_names_destroy(first_goes_first ? &first : &second);
        CHECK(!strcmp(one, "one") && !strcmp(two, "two") && !strcmp(beside, "beside"));
        litryn_held_names_destroy(first_goes_first ? &second : &first);
        litryn_held_names_destroy(&apart);
        CHECK(state.live_count == 0);
    }
    puts("PASS held names: shared by two, each name in its place until the last is destroyed");
}

/* A name spelled while it is read: each length from none to far past its inline room reads whole
 * and NUL-ended, appended to and cut back; it is allocated only past its inline bytes and gives
 * all of it back when destroyed. */
static void spelling_boundaries(void)
{
    static const size_t lengths[] = {0, 1, 63, 64, 65, 127, 128, 129, 300, 5000};
    static char name[5001];
    name_of(name, 5000, 5);
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        test_allocator_state state = {0};
        litryn_spelling s;
        litryn_spelling_init(&s, test_allocator_make(&state));
        CHECK(s.length == 0 && !strcmp(s.bytes, ""));
        CHECK(litryn_spelling_append(&s, name, lengths[i]) == LITRYN_OK);
        CHECK(s.length == lengths[i] && strlen(s.bytes) == lengths[i] &&
              !memcmp(s.bytes, name, lengths[i]));
        CHECK(state.allocations == (lengths[i] + 1 > sizeof(s.small) ? 1u : 0u));
        CHECK(litryn_spelling_add(&s, ".x") == LITRYN_OK && s.length == lengths[i] + 2 &&
              !strcmp(s.bytes + lengths[i], ".x"));
        litryn_spelling_cut(&s, lengths[i]);
        CHECK(s.length == lengths[i] && s.bytes[lengths[i]] == '\0');
        litryn_spelling_cut(&s, lengths[i] + 10); /* Past its end: as it was. */
        CHECK(s.length == lengths[i]);
        litryn_spelling_destroy(&s);
        litryn_spelling_destroy(&s);
        CHECK(state.live_count == 0 && s.length == 0 && !strcmp(s.bytes, ""));
    }
    puts("PASS spelling: names of 0 to 5000 bytes spelled whole, inline while short");
}

/* A spelling past what memory can address is refused before anything is taken, and every
 * allocation failure leaves its text as it was. */
static void spelling_failure(void)
{
    test_allocator_state none = {0};
    litryn_spelling s;
    litryn_spelling_init(&s, test_allocator_make(&none));
    char *at = NULL;
    CHECK(litryn_spelling_append(&s, "abc", 3) == LITRYN_OK);
    CHECK(litryn_spelling_extend(&s, SIZE_MAX, &at) == LITRYN_ERROR_OVERFLOW);
    CHECK(litryn_spelling_extend(&s, SIZE_MAX - 3, &at) == LITRYN_ERROR_OVERFLOW);
    CHECK(!at && none.attempts == 0 && !strcmp(s.bytes, "abc"));
    litryn_spelling_destroy(&s);
    static char name[6000];
    name_of(name, sizeof(name), 9);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_spelling spelled;
        litryn_spelling_init(&spelled, test_allocator_make(&state));
        litryn_result r = LITRYN_OK;
        size_t length = 0;
        for (size_t i = 0; r == LITRYN_OK && i < 12; ++i)
        {
            r = litryn_spelling_append(&spelled, name + length, 1 + i * 90);
            length += r == LITRYN_OK ? 1 + i * 90 : 0;
            CHECK(spelled.length == length && !memcmp(spelled.bytes, name, length) &&
                  spelled.bytes[length] == '\0');
        }
        litryn_spelling_destroy(&spelled);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS spelling: overflow refused, every allocation failure leaves it as it was");
}

int main(void)
{
    boundaries();
    overflow();
    allocation_failure();
    names_once();
    names_allocation_failure();
    names_shared();
    spelling_boundaries();
    spelling_failure();
    return 0;
}
