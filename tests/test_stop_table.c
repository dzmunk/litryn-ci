#include "stop_table.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

/* `count` lengths of `first`, `first + 1`… seventy-seconds of an inch: points. */
static void dash_of(litryn_quantity_length *dash, size_t count, uint64_t first)
{
    for (size_t i = 0; i < count; ++i)
    {
        dash[i] = (litryn_quantity_length){.absolute = {first + i, 72, false}, .em = {0, 1, false}};
    }
}

static bool same_dash(const litryn_stop_table *t, size_t handle,
                      const litryn_quantity_length *expected, size_t count)
{
    const litryn_quantity_length *read = NULL;
    size_t n = 0;
    if (!litryn_stop_table_dash(t, handle, &read, &n) || n != count)
    {
        return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (read[i].absolute.numerator != expected[i].absolute.numerator ||
            read[i].absolute.denominator != expected[i].absolute.denominator ||
            read[i].absolute.negative != expected[i].absolute.negative ||
            read[i].em.numerator != expected[i].em.numerator ||
            read[i].em.denominator != expected[i].em.denominator)
        {
            return false;
        }
    }
    return true;
}

/* The empty list is handle zero in every table, without one; equal lists share one handle, unequal
 * ones never do, however many lengths; a copy names every list by the same handle, and a
 * translation reads a list in one table and names it in another. */
static void shares_dashes(void)
{
    litryn_stop_table t;
    CHECK(litryn_stop_table_init(&t, litryn_allocator_system()) == LITRYN_OK);
    size_t h = 1;
    CHECK(litryn_stop_table_intern_dash(&t, NULL, 0, &h) == LITRYN_OK && h == 0);
    const litryn_quantity_length *read = NULL;
    size_t n = 1;
    CHECK(litryn_stop_table_dash(NULL, 0, &read, &n) && !n && !read);
    CHECK(!litryn_stop_table_dash(&t, 1, &read, &n) && !n);
    CHECK(t.dashes.lists.length == 0);

    static litryn_quantity_length many[700], again[700];
    static const size_t counts[] = {1, 2, 9, 13, 700};
    size_t handles[5];
    for (size_t k = 0; k < 5; ++k)
    {
        dash_of(many, counts[k], 1);
        CHECK(litryn_stop_table_intern_dash(&t, many, counts[k], &handles[k]) == LITRYN_OK &&
              handles[k]);
        for (size_t j = 0; j < k; ++j)
        {
            CHECK(handles[j] != handles[k]); /* A list and its prefix differ. */
        }
    }
    for (size_t k = 0; k < 5; ++k)
    {
        dash_of(again, counts[k], 1);
        CHECK(litryn_stop_table_intern_dash(&t, again, counts[k], &h) == LITRYN_OK &&
              h == handles[k] && same_dash(&t, h, again, counts[k]));
    }
    /* One length differing, its last, or only in its sign or its em part, is another list. */
    dash_of(again, 700, 1);
    again[699].absolute.numerator += 1;
    CHECK(litryn_stop_table_intern_dash(&t, again, 700, &h) == LITRYN_OK && h != handles[4]);
    dash_of(again, 2, 1);
    again[1].em = (litryn_quantity_rational){0, 2, false};
    CHECK(litryn_stop_table_intern_dash(&t, again, 2, &h) == LITRYN_OK && h != handles[1]);
    /* Many lists: the index grows and every handle still reads its own list. */
    size_t made[1000];
    for (size_t i = 0; i < 1000; ++i)
    {
        dash_of(many, 1 + i % 3, i + 1000);
        CHECK(litryn_stop_table_intern_dash(&t, many, 1 + i % 3, &made[i]) == LITRYN_OK);
    }
    for (size_t i = 0; i < 1000; ++i)
    {
        dash_of(many, 1 + i % 3, i + 1000);
        CHECK(same_dash(&t, made[i], many, 1 + i % 3));
    }
    CHECK(litryn_stop_table_bytes(&t) >= t.dashes.elements.length * sizeof(litryn_quantity_length));

    /* A copy names every list by the same handle. */
    litryn_stop_table u;
    CHECK(litryn_stop_table_init(&u, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_stop_table_copy(&u, &t) == LITRYN_OK);
    dash_of(many, 700, 1);
    CHECK(same_dash(&u, handles[4], many, 700));
    CHECK(litryn_stop_table_intern_dash(&u, many, 700, &h) == LITRYN_OK && h == handles[4]);
    CHECK(litryn_stop_table_copy(&u, &t) == LITRYN_ERROR_INVALID_ARGUMENT); /* Not empty. */

    /* A translation into a table holding other lists: the same list, under its own handle. */
    litryn_stop_table v;
    CHECK(litryn_stop_table_init(&v, litryn_allocator_system()) == LITRYN_OK);
    dash_of(again, 4, 500);
    size_t other = 0;
    CHECK(litryn_stop_table_intern_dash(&v, again, 4, &other) == LITRYN_OK && other == 1);
    CHECK(litryn_stop_table_translate_dash(&v, &t, handles[2], &h) == LITRYN_OK && h == 2);
    dash_of(many, 9, 1);
    CHECK(same_dash(&v, h, many, 9));
    size_t twice = 0;
    CHECK(litryn_stop_table_translate_dash(&v, &u, handles[2], &twice) == LITRYN_OK && twice == h);
    CHECK(litryn_stop_table_translate_dash(&v, &t, 0, &h) == LITRYN_OK && h == 0);
    CHECK(litryn_stop_table_translate_dash(&v, &v, other, &h) == LITRYN_OK && h == other);
    CHECK(litryn_stop_table_translate_dash(&v, &t, SIZE_MAX, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_stop_table_destroy(&v);
    litryn_stop_table_destroy(&u);
    litryn_stop_table_destroy(&t);
    puts("PASS stop lists: empty as handle zero, any number of lengths, one handle per distinct "
         "dash, copies keeping handles, translations between tables");
}

/* `count` stops from black to `last`, evenly spaced, the first a spot ink's. */
static void stops_of(litryn_gradient_stop *stops, size_t count, litryn_u32 last)
{
    for (size_t i = 0; i < count; ++i)
    {
        stops[i] = (litryn_gradient_stop){
            .rgb = (litryn_u32)(i * last / (count > 1 ? count - 1 : 1)),
            .ink = {.space = i ? LITRYN_INK_RGB : LITRYN_INK_SPOT, .spot = 3, .value = {7}},
            .at = {i, count > 1 ? count - 1 : 1, false}};
    }
}

static bool same_stops(const litryn_stop_table *t, size_t handle,
                       const litryn_gradient_stop *expected, size_t count)
{
    const litryn_gradient_stop *read = NULL;
    size_t n = 0;
    if (!litryn_stop_table_gradient(t, handle, &read, &n) || n != count)
    {
        return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (read[i].rgb != expected[i].rgb || !litryn_ink_equal(&read[i].ink, &expected[i].ink) ||
            read[i].at.numerator != expected[i].at.numerator ||
            read[i].at.denominator != expected[i].at.denominator)
        {
            return false;
        }
    }
    return true;
}

/* Gradient stops as dashes: empty as handle zero, equal lists one handle, a list of two, nine,
 * twelve or hundreds of stops whole, a stop differing only in its ink, its position or its colour
 * another list; dashes and stops apart in one table; copies and translations keep every list, and
 * gradients compare across tables stop by stop. */
static void shares_gradients(void)
{
    litryn_stop_table t;
    CHECK(litryn_stop_table_init(&t, litryn_allocator_system()) == LITRYN_OK);
    size_t h = 1;
    CHECK(litryn_stop_table_intern_gradient(&t, NULL, 0, &h) == LITRYN_OK && h == 0);
    const litryn_gradient_stop *read = NULL;
    size_t n = 1;
    CHECK(litryn_stop_table_gradient(NULL, 0, &read, &n) && !n && !read);
    CHECK(!litryn_stop_table_gradient(&t, 1, &read, &n) && !n);
    static litryn_gradient_stop many[600], again[600];
    static const size_t counts[] = {2, 9, 12, 600};
    size_t handles[4];
    for (size_t k = 0; k < 4; ++k)
    {
        stops_of(many, counts[k], 0xffffffu);
        CHECK(litryn_stop_table_intern_gradient(&t, many, counts[k], &handles[k]) == LITRYN_OK &&
              handles[k] == k + 1);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        stops_of(again, counts[k], 0xffffffu);
        CHECK(litryn_stop_table_intern_gradient(&t, again, counts[k], &h) == LITRYN_OK &&
              h == handles[k] && same_stops(&t, h, again, counts[k]));
    }
    stops_of(again, 12, 0xffffffu);
    again[11].ink.value[3] = 1;
    CHECK(litryn_stop_table_intern_gradient(&t, again, 12, &h) == LITRYN_OK && h != handles[2]);
    stops_of(again, 12, 0xffffffu);
    again[5].at.numerator += 1;
    CHECK(litryn_stop_table_intern_gradient(&t, again, 12, &h) == LITRYN_OK && h != handles[2]);
    stops_of(again, 12, 0xfffffeu);
    CHECK(litryn_stop_table_intern_gradient(&t, again, 12, &h) == LITRYN_OK && h != handles[2]);
    /* Dashes are another kind: their first handle is one too, and the stops' stays theirs. */
    const litryn_quantity_length one = {.absolute = {1, 72, false}, .em = {0, 1, false}};
    CHECK(litryn_stop_table_intern_dash(&t, &one, 1, &h) == LITRYN_OK && h == 1);
    stops_of(many, 2, 0xffffffu);
    CHECK(same_stops(&t, handles[0], many, 2));

    litryn_stop_table u;
    CHECK(litryn_stop_table_init(&u, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_stop_table_copy(&u, &t) == LITRYN_OK);
    stops_of(many, 600, 0xffffffu);
    CHECK(same_stops(&u, handles[3], many, 600));
    CHECK(litryn_stop_table_copy(&u, &t) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_stop_table v;
    CHECK(litryn_stop_table_init(&v, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_stop_table_translate_gradient(&v, &t, handles[2], &h) == LITRYN_OK && h == 1);
    stops_of(many, 12, 0xffffffu);
    CHECK(same_stops(&v, h, many, 12));
    size_t twice = 0;
    CHECK(litryn_stop_table_translate_gradient(&v, &u, handles[2], &twice) == LITRYN_OK &&
          twice == h);
    CHECK(litryn_stop_table_translate_gradient(&v, &t, SIZE_MAX, &h) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    /* Equal across tables by their stops, in one by their handles. */
    const litryn_gradient in_t = {.angle = {90, 1, false}, .count = 12, .stops = handles[2]};
    const litryn_gradient in_v = {.angle = {90, 1, false}, .count = 12, .stops = 1};
    litryn_gradient turned = in_v;
    turned.angle.numerator = 45;
    litryn_gradient other = in_t;
    other.stops = handles[1];
    CHECK(litryn_stop_table_gradient_equal(&t, &in_t, &v, &in_v) &&
          litryn_stop_table_gradient_equal(&t, &in_t, &t, &in_t) &&
          !litryn_stop_table_gradient_equal(&t, &in_t, &v, &turned) &&
          !litryn_stop_table_gradient_equal(&t, &other, &v, &in_v) &&
          !litryn_stop_table_gradient_equal(&t, &other, &t, &in_t));
    litryn_stop_table_destroy(&v);
    litryn_stop_table_destroy(&u);
    litryn_stop_table_destroy(&t);
    puts("PASS stop lists: gradients of any number of stops, one handle per distinct list, kept "
         "apart from dashes, copied, translated and compared across tables");
}

/* Every allocation may fail: an intern, a copy or a translation reports it, and every handle
 * reads as before. */
static void allocation_failure(void)
{
    static litryn_quantity_length dash[64];
    static litryn_gradient_stop stops[64];
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_stop_table t;
        litryn_result r = litryn_stop_table_init(&t, test_allocator_make(&state));
        size_t handles[24] = {0};
        size_t made = 0;
        for (size_t i = 0; r == LITRYN_OK && i < 24; ++i)
        {
            dash_of(dash, 1 + i * 2, i + 1);
            const size_t before = t.dashes.lists.length;
            r = litryn_stop_table_intern_dash(&t, dash, 1 + i * 2, &handles[i]);
            made += r == LITRYN_OK;
            CHECK(r == LITRYN_OK || t.dashes.lists.length == before);
        }
        for (size_t i = 0; i < made; ++i)
        {
            dash_of(dash, 1 + i * 2, i + 1);
            CHECK(same_dash(&t, handles[i], dash, 1 + i * 2));
        }
        size_t shades[12] = {0};
        size_t shaded = 0;
        for (size_t i = 0; r == LITRYN_OK && i < 12; ++i)
        {
            stops_of(stops, 2 + i * 3, 0x10101u * (litryn_u32)(i + 1));
            const size_t before = t.stops.lists.length;
            r = litryn_stop_table_intern_gradient(&t, stops, 2 + i * 3, &shades[i]);
            shaded += r == LITRYN_OK;
            CHECK(r == LITRYN_OK || t.stops.lists.length == before);
        }
        for (size_t i = 0; i < shaded; ++i)
        {
            stops_of(stops, 2 + i * 3, 0x10101u * (litryn_u32)(i + 1));
            CHECK(same_stops(&t, shades[i], stops, 2 + i * 3));
        }
        litryn_stop_table u;
        if (r == LITRYN_OK)
        {
            r = litryn_stop_table_init(&u, test_allocator_make(&state));
            if (r == LITRYN_OK)
            {
                r = litryn_stop_table_copy(&u, &t);
                CHECK(r == LITRYN_OK || (!u.dashes.lists.length && !u.dashes.elements.length &&
                                         !u.stops.lists.length && !u.stops.elements.length));
                litryn_stop_table_destroy(&u);
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_stop_table_init(&u, test_allocator_make(&state));
            for (size_t i = 0; r == LITRYN_OK && i < 24; ++i)
            {
                size_t h = 0;
                const size_t before = u.dashes.lists.length;
                r = litryn_stop_table_translate_dash(&u, &t, handles[i], &h);
                CHECK(r == LITRYN_OK || u.dashes.lists.length == before);
            }
            for (size_t i = 0; r == LITRYN_OK && i < 12; ++i)
            {
                size_t h = 0;
                const size_t before = u.stops.lists.length;
                r = litryn_stop_table_translate_gradient(&u, &t, shades[i], &h);
                CHECK(r == LITRYN_OK || u.stops.lists.length == before);
            }
            litryn_stop_table_destroy(&u);
        }
        litryn_stop_table_destroy(&t);
        CHECK(state.live_count == 0);
        if (r == LITRYN_OK)
        {
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    puts("PASS stop lists: every allocation failure reported, earlier handles kept");
}

/* A count past the address space is refused before any element is read; a NULL list with a count
 * is no list. */
static void overflow(void)
{
    litryn_stop_table t;
    CHECK(litryn_stop_table_init(&t, litryn_allocator_system()) == LITRYN_OK);
    const litryn_quantity_length one = {.absolute = {1, 72, false}, .em = {0, 1, false}};
    size_t h = 0;
    CHECK(litryn_stop_table_intern_dash(&t, &one, SIZE_MAX, &h) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_stop_table_intern_dash(&t, &one, SIZE_MAX / sizeof(one) + 1, &h) ==
          LITRYN_ERROR_LIMIT);
    CHECK(t.dashes.lists.length == 0 && t.dashes.elements.length == 0);
    CHECK(litryn_stop_table_intern_dash(&t, NULL, 1, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_gradient_stop stop = {.at = {0, 1, false}};
    CHECK(litryn_stop_table_intern_gradient(&t, &stop, SIZE_MAX, &h) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_stop_table_intern_gradient(&t, &stop, SIZE_MAX / sizeof(stop) + 1, &h) ==
          LITRYN_ERROR_LIMIT);
    CHECK(t.stops.lists.length == 0 && t.stops.elements.length == 0);
    CHECK(litryn_stop_table_intern_gradient(&t, NULL, 2, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_stop_table_destroy(&t);
    puts("PASS stop lists: counts past the address space refused");
}

int main(void)
{
    shares_dashes();
    shares_gradients();
    allocation_failure();
    overflow();
    return EXIT_SUCCESS;
}
