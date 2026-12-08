#include "optical_kerning_oracle.h"
#include "test.h"
#include <stdio.h>

/* `kerning: optical` (optical_kerning.h): exact profiles and moves against hand-computed values,
 * an independent slow reference over many outlines, and the profile cache with allocation
 * failure. */

/* A rectangle from (x0, y0) to (x1, y1), closed. */
static size_t rectangle(oracle_segment *s, long long x0, long long y0, long long x1, long long y1)
{
    s[0] = (oracle_segment){ORACLE_MOVE, {x0, y0}};
    s[1] = (oracle_segment){ORACLE_LINE, {x1, y0}};
    s[2] = (oracle_segment){ORACLE_LINE, {x1, y1}};
    s[3] = (oracle_segment){ORACLE_LINE, {x0, y1}};
    s[4] = (oracle_segment){ORACLE_CLOSE, {0}};
    return 5;
}

static bool same_profile(const litryn_optical_profile *a, const litryn_optical_profile *b)
{
    if (a->rows != b->rows)
        return false;
    for (int k = 0; k < LITRYN_OPTICAL_ROWS; ++k)
        if ((a->rows >> k & 1) && (a->left[k] != b->left[k] || a->right[k] != b->right[k]))
            return false;
    return true;
}

static bool exact_values(void)
{
    oracle_segment s[8];
    litryn_optical_profile stem, low, wide;
    /* A stem 100 units wide, 700 tall, at upem 1000: rows 0 to 21 (row 21 at 671.875). */
    oracle_build(s, rectangle(s, 100, 0, 200, 700), 1000, &stem);
    CHECK(stem.rows == (UINT32_C(1) << 22) - 1);
    for (int k = 0; k < 22; ++k)
        CHECK(stem.left[k] == 100 && stem.right[k] == 200);
    /* Advance 300: a gap of 200 with no depth; the target is 150, so the pair closes by 50. */
    CHECK(litryn_optical_pair(&stem, 300, &stem, 1000) == -50);
    /* Far apart: closed by a tenth of an em at most. */
    CHECK(litryn_optical_pair(&stem, 1000, &stem, 1000) == -100);
    /* Near: opened by a twentieth at most. */
    CHECK(litryn_optical_pair(&stem, 150, &stem, 1000) == 50);
    CHECK(litryn_optical_pair(&stem, 250, &stem, 1000) == 0);
    /* Every quantity scales with the em: upem 2048 gives 2048·150/1000 = 307 (floored). */
    oracle_segment big[8];
    litryn_optical_profile stem2048;
    oracle_build(big, rectangle(big, 205, 0, 410, 1434), 2048, &stem2048);
    CHECK(litryn_optical_pair(&stem2048, 615, &stem2048, 2048) == 307 - 410);
    /* A glyph with ink in fewer than eight band rows (a period) moves no pair. */
    oracle_build(s, rectangle(s, 100, 0, 200, 100), 1000, &low);
    CHECK(low.rows == 0x7 && litryn_optical_pair(&stem, 1000, &low, 1000) == 0);
    CHECK(litryn_optical_pair(&low, 1000, &stem, 1000) == 0);
    /* Depth: a glyph whose upper band stands back by 30 from its extreme (a step at 250). */
    s[0] = (oracle_segment){ORACLE_MOVE, {100, 0}};
    s[1] = (oracle_segment){ORACLE_LINE, {200, 0}};
    s[2] = (oracle_segment){ORACLE_LINE, {200, 250}};
    s[3] = (oracle_segment){ORACLE_LINE, {170, 250}};
    s[4] = (oracle_segment){ORACLE_LINE, {170, 500}};
    s[5] = (oracle_segment){ORACLE_LINE, {100, 500}};
    s[6] = (oracle_segment){ORACLE_CLOSE, {0}};
    oracle_build(s, 7, 1000, &wide);
    /* Rows 0-7 (to 234) stand at 200, rows 8-15 at 170 (depth 30): side 300 - 200 + 100 = 200,
     * depths 8·30 = 240 over 16 rows: gap 200 + 15 = 215, move -65. */
    CHECK(wide.right[7] == 200 && wide.right[8] == 170 && wide.right[15] == 170);
    CHECK(litryn_optical_pair(&wide, 300, &stem, 1000) == -65);
    /* The depth is limited to a twentieth of an em: a step back of 90 counts 50. */
    s[3].p[0] = s[4].p[0] = 110;
    oracle_build(s, 7, 1000, &wide);
    CHECK(litryn_optical_pair(&wide, 300, &stem, 1000) == 150 - (200 + 8 * 50 / 16));
    /* A row without ink counts the whole twentieth: a stem from 250 to 500 inks rows 8-15. */
    oracle_build(s, rectangle(s, 100, 250, 200, 500), 1000, &low);
    CHECK(litryn_optical_pair(&low, 300, &stem, 1000) == 150 - (200 + 8 * 50 / 16));
    /* Collision above the band: an arm at 600-640 reaching 280 over a stem at 100 (advance 300)
     * stands 120 from it; the guard keeps three quarters of the target (112): close by 8 only. */
    s[0] = (oracle_segment){ORACLE_MOVE, {100, 0}};
    s[1] = (oracle_segment){ORACLE_LINE, {140, 0}};
    s[2] = (oracle_segment){ORACLE_LINE, {140, 600}};
    s[3] = (oracle_segment){ORACLE_LINE, {280, 600}};
    s[4] = (oracle_segment){ORACLE_LINE, {280, 640}};
    s[5] = (oracle_segment){ORACLE_LINE, {100, 640}};
    s[6] = (oracle_segment){ORACLE_CLOSE, {0}};
    oracle_build(s, 7, 1000, &wide);
    CHECK(wide.right[19] == 280 && wide.right[10] == 140);
    CHECK(litryn_optical_pair(&wide, 300, &stem, 1000) == -8);
    /* Negative coordinates floor and ceil outward. */
    s[0] = (oracle_segment){ORACLE_MOVE, {-3, 0}};
    s[1] = (oracle_segment){ORACLE_LINE, {-1, 0}};
    s[2] = (oracle_segment){ORACLE_LINE, {-2, 1000}};
    s[3] = (oracle_segment){ORACLE_LINE, {-4, 1000}};
    s[4] = (oracle_segment){ORACLE_CLOSE, {0}};
    oracle_build(s, 5, 1000, &wide);
    /* Row 0 at 15.625: the right edge at -1 - 15.625/1000 = -1.015625: ceiling -1; the left at
     * -3 - 15.625/1000: floor -4. */
    CHECK(wide.left[0] == -4 && wide.right[0] == -1);
    /* Beyond ±65536, or an em outside 16-16384: no profile, no move. */
    oracle_build(s, rectangle(s, 0, 0, 70000, 700), 1000, &wide);
    CHECK(wide.rows == 0);
    oracle_build(s, rectangle(s, 0, 0, 100, 700), 8, &wide);
    CHECK(wide.rows == 0 && litryn_optical_pair(&stem, 300, &stem, 20000) == 0);
    puts("PASS optical kerning: exact profiles, moves, limits and guards");
    return true;
}

/* A deterministic pseudo-random outline: closed contours of lines, quadratics and cubics. */
static unsigned long long seed = 0x2545f4914f6cdd1dULL;

static long long next(long long low, long long high)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return low + (long long)(seed % (unsigned long long)(high - low + 1));
}

static size_t random_outline(oracle_segment *s, long long extent)
{
    size_t n = 0;
    const int contours = (int)next(1, 3);
    for (int c = 0; c < contours; ++c)
    {
        s[n++] =
            (oracle_segment){ORACLE_MOVE, {next(-extent / 4, extent), next(-extent / 4, extent)}};
        const int pieces = (int)next(1, 6);
        for (int i = 0; i < pieces; ++i)
        {
            oracle_segment g = {(oracle_kind)next(ORACLE_LINE, ORACLE_CUBIC), {0}};
            for (int j = 0; j < 6; ++j)
                g.p[j] = next(-extent / 4, extent);
            s[n++] = g;
        }
        if (next(0, 1))
            s[n++] = (oracle_segment){ORACLE_CLOSE, {0}};
    }
    return n;
}

static bool reference(void)
{
    static const unsigned upems[] = {1000, 2048, 1024, 16, 16384, 1};
    size_t compared = 0, moved = 0;
    for (int round = 0; round < 3000; ++round)
    {
        const unsigned upem = upems[round % 6];
        oracle_segment a[40], b[40];
        const size_t na = random_outline(a, round % 7 == 0 ? 70000 : (long long)upem);
        const size_t nb = random_outline(b, (long long)upem);
        litryn_optical_profile pa, pb, ra, rb;
        oracle_build(a, na, upem, &pa);
        oracle_build(b, nb, upem, &pb);
        oracle_profile(a, na, upem, &ra);
        oracle_profile(b, nb, upem, &rb);
        if (!same_profile(&pa, &ra) || !same_profile(&pb, &rb))
        {
            fprintf(stderr, "profile differs at round %d\n", round);
            return false;
        }
        for (int t = 0; t < 4; ++t)
        {
            const long long advance = next(-(long long)upem / 4, 2 * (long long)upem);
            const long long fast = litryn_optical_pair(&pa, advance, &pb, upem);
            if (fast != oracle_pair(&pa, advance, &pb, upem))
            {
                fprintf(stderr, "pair differs at round %d: %lld\n", round, fast);
                return false;
            }
            moved += fast != 0;
            ++compared;
        }
    }
    CHECK(compared == 12000 && moved > 1000);
    printf("PASS optical kerning: %zu pairs and their profiles equal the slow reference (%zu "
           "moved)\n",
           compared, moved);
    return true;
}

static bool cache(void)
{
    test_allocator_state state = {0};
    litryn_optical_cache c;
    litryn_optical_cache_init(&c, test_allocator_make(&state));
    const int faces[3] = {0};
    litryn_optical_profile p = {.rows = 1};
    for (litryn_u32 g = 0; g < 700; ++g)
    {
        for (int f = 0; f < 3; ++f)
        {
            p.left[0] = (litryn_i32)(g * 3 + (litryn_u32)f);
            CHECK(litryn_optical_cache_put(&c, &faces[f], g, &p) == LITRYN_OK);
        }
    }
    CHECK(c.count == 2100);
    for (litryn_u32 g = 0; g < 700; ++g)
        for (int f = 0; f < 3; ++f)
        {
            const litryn_optical_profile *found = litryn_optical_cache_find(&c, &faces[f], g);
            CHECK(found && found->left[0] == (litryn_i32)(g * 3 + (litryn_u32)f));
        }
    CHECK(!litryn_optical_cache_find(&c, &faces[0], 700));
    /* A failed growth leaves the cache as it was. */
    const size_t count = c.count, capacity = c.capacity;
    for (litryn_u32 g = 700; c.count + 1 <= c.capacity / 2; ++g)
        CHECK(litryn_optical_cache_put(&c, &faces[0], g, &p) == LITRYN_OK);
    const size_t full = c.count;
    state.fail = true;
    CHECK(litryn_optical_cache_put(&c, &faces[1], 5000, &p) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(c.count == full && !litryn_optical_cache_find(&c, &faces[1], 5000));
    CHECK(litryn_optical_cache_find(&c, &faces[2], 699) != NULL);
    state.fail = false;
    CHECK(litryn_optical_cache_put(&c, &faces[1], 5000, &p) == LITRYN_OK);
    CHECK(count < full && capacity <= c.capacity);
    litryn_optical_cache_destroy(&c);
    CHECK(state.live_count == 0);
    puts("PASS optical kerning: profile cache by face and glyph, growth and allocation failure");
    return true;
}

int main(void)
{
    CHECK(exact_values());
    CHECK(reference());
    CHECK(cache());
    return 0;
}
