#include "optical_kerning.h"
#include <stdint.h>
#include <string.h>

struct litryn_optical_entry
{
    const void *face;
    litryn_u32 glyph;
    bool used;
    litryn_optical_profile profile;
};

/* floor(n / d) and ceil(n / d), d positive. */
static litryn_i64 floor_div(litryn_i64 n, litryn_i64 d)
{
    litryn_i64 q = n / d;
    return q - (n % d != 0 && n < 0);
}

static litryn_i64 ceil_div(litryn_i64 n, litryn_i64 d)
{
    litryn_i64 q = n / d;
    return q + (n % d != 0 && n > 0);
}

static bool usable_upem(litryn_u32 upem)
{
    return upem >= 16 && upem <= 16384;
}

/* One chord between grid points (1/GRID units). */
static void chord(litryn_optical_outline *o, litryn_i64 x0, litryn_i64 y0, litryn_i64 x1,
                  litryn_i64 y1)
{
    const litryn_i64 low = y0 < y1 ? y0 : y1, high = y0 < y1 ? y1 : y0;
    litryn_optical_profile *p = &o->profile;
    for (int k = 0; k < LITRYN_OPTICAL_ROWS; ++k)
    {
        const litryn_i64 h = (litryn_i64)(2 * k + 1) * o->upem * (LITRYN_OPTICAL_GRID / 64);
        if (h < low || h > high)
        {
            continue;
        }
        litryn_i64 left, right;
        if (y0 == y1)
        {
            left = floor_div(x0 < x1 ? x0 : x1, LITRYN_OPTICAL_GRID);
            right = ceil_div(x0 < x1 ? x1 : x0, LITRYN_OPTICAL_GRID);
        }
        else
        {
            /* x = x0 + (h - y0)(x1 - x0)/(y1 - y0), over GRID: exact in 64 bits, every grid
             * coordinate within ±2^28. */
            litryn_i64 dy = y1 - y0;
            litryn_i64 n = x0 * dy + (h - y0) * (x1 - x0);
            if (dy < 0)
            {
                dy = -dy;
                n = -n;
            }
            left = floor_div(n, dy * LITRYN_OPTICAL_GRID);
            right = ceil_div(n, dy * LITRYN_OPTICAL_GRID);
        }
        const litryn_u32 bit = UINT32_C(1) << k;
        if (!(p->rows & bit) || left < p->left[k])
        {
            p->left[k] = (litryn_i32)left;
        }
        if (!(p->rows & bit) || right > p->right[k])
        {
            p->right[k] = (litryn_i32)right;
        }
        p->rows |= bit;
    }
}

static bool within(litryn_i64 x, litryn_i64 y)
{
    return x >= -LITRYN_OPTICAL_COORDINATE && x <= LITRYN_OPTICAL_COORDINATE &&
           y >= -LITRYN_OPTICAL_COORDINATE && y <= LITRYN_OPTICAL_COORDINATE;
}

void litryn_optical_outline_begin(litryn_optical_outline *o, litryn_u32 upem)
{
    *o = (litryn_optical_outline){.upem = upem, .beyond = !usable_upem(upem)};
}

void litryn_optical_outline_move(litryn_optical_outline *o, litryn_i64 x, litryn_i64 y)
{
    litryn_optical_outline_close(o);
    o->beyond |= !within(x, y);
    o->x = o->start_x = x;
    o->y = o->start_y = y;
    o->open = true;
}

void litryn_optical_outline_line(litryn_optical_outline *o, litryn_i64 x, litryn_i64 y)
{
    o->beyond |= !within(x, y);
    if (!o->beyond)
    {
        chord(o, o->x * LITRYN_OPTICAL_GRID, o->y * LITRYN_OPTICAL_GRID, x * LITRYN_OPTICAL_GRID,
              y * LITRYN_OPTICAL_GRID);
    }
    o->x = x;
    o->y = y;
    o->open = true;
}

void litryn_optical_outline_quadratic(litryn_optical_outline *o, litryn_i64 cx, litryn_i64 cy,
                                      litryn_i64 x, litryn_i64 y)
{
    o->beyond |= !within(cx, cy) || !within(x, y);
    if (!o->beyond)
    {
        /* ((N-i)² P0 + 2i(N-i) C + i² P2) / N², on the grid (GRID / N² = 16). */
        const litryn_i64 n = LITRYN_OPTICAL_STEPS, unit = LITRYN_OPTICAL_GRID / (n * n);
        litryn_i64 px = o->x * LITRYN_OPTICAL_GRID, py = o->y * LITRYN_OPTICAL_GRID;
        for (litryn_i64 i = 1; i <= n; ++i)
        {
            const litryn_i64 a = (n - i) * (n - i), b = 2 * i * (n - i), c = i * i;
            const litryn_i64 qx = (a * o->x + b * cx + c * x) * unit;
            const litryn_i64 qy = (a * o->y + b * cy + c * y) * unit;
            chord(o, px, py, qx, qy);
            px = qx;
            py = qy;
        }
    }
    o->x = x;
    o->y = y;
    o->open = true;
}

void litryn_optical_outline_cubic(litryn_optical_outline *o, litryn_i64 ax, litryn_i64 ay,
                                  litryn_i64 bx, litryn_i64 by, litryn_i64 x, litryn_i64 y)
{
    o->beyond |= !within(ax, ay) || !within(bx, by) || !within(x, y);
    if (!o->beyond)
    {
        /* ((N-i)³ P0 + 3(N-i)² i A + 3(N-i) i² B + i³ P3) / N³, on the grid (GRID = N³). */
        const litryn_i64 n = LITRYN_OPTICAL_STEPS;
        litryn_i64 px = o->x * LITRYN_OPTICAL_GRID, py = o->y * LITRYN_OPTICAL_GRID;
        for (litryn_i64 i = 1; i <= n; ++i)
        {
            const litryn_i64 j = n - i;
            const litryn_i64 a = j * j * j, b = 3 * j * j * i, c = 3 * j * i * i, d = i * i * i;
            const litryn_i64 qx = a * o->x + b * ax + c * bx + d * x;
            const litryn_i64 qy = a * o->y + b * ay + c * by + d * y;
            chord(o, px, py, qx, qy);
            px = qx;
            py = qy;
        }
    }
    o->x = x;
    o->y = y;
    o->open = true;
}

void litryn_optical_outline_close(litryn_optical_outline *o)
{
    if (o->open && !o->beyond && (o->x != o->start_x || o->y != o->start_y))
    {
        chord(o, o->x * LITRYN_OPTICAL_GRID, o->y * LITRYN_OPTICAL_GRID,
              o->start_x * LITRYN_OPTICAL_GRID, o->start_y * LITRYN_OPTICAL_GRID);
    }
    o->x = o->start_x;
    o->y = o->start_y;
    o->open = false;
}

void litryn_optical_outline_end(litryn_optical_outline *o, litryn_optical_profile *out)
{
    litryn_optical_outline_close(o);
    if (o->beyond)
    {
        *out = (litryn_optical_profile){0};
        return;
    }
    *out = o->profile;
}

/* A side's whole depth over the band: each row's distance back from the extreme, at most `limit`,
 * a row without ink `limit`. */
static litryn_i64 side_depth(const litryn_optical_profile *p, bool right, litryn_i64 extreme,
                             litryn_i64 limit)
{
    litryn_i64 sum = 0;
    for (int k = 0; k < LITRYN_OPTICAL_BAND; ++k)
    {
        litryn_i64 depth = limit;
        if (p->rows & (UINT32_C(1) << k))
        {
            depth = right ? extreme - p->right[k] : p->left[k] - extreme;
            depth = depth < limit ? depth : limit;
        }
        sum += depth;
    }
    return sum;
}

/* The band's rightmost (right) or leftmost extent; false with fewer than eight rows of ink. */
static bool extreme_of(const litryn_optical_profile *p, bool right, litryn_i64 *out)
{
    int inked = 0;
    for (int k = 0; k < LITRYN_OPTICAL_BAND; ++k)
    {
        if (p->rows & (UINT32_C(1) << k))
        {
            const litryn_i64 x = right ? p->right[k] : p->left[k];
            *out = inked == 0 || (right ? x > *out : x < *out) ? x : *out;
            ++inked;
        }
    }
    return inked >= LITRYN_OPTICAL_BAND / 2;
}

litryn_i32 litryn_optical_pair(const litryn_optical_profile *first, litryn_i64 first_advance,
                               const litryn_optical_profile *second, litryn_u32 upem)
{
    litryn_i64 right = 0, left = 0;
    if (!usable_upem(upem) || first_advance < -LITRYN_OPTICAL_COORDINATE ||
        first_advance > LITRYN_OPTICAL_COORDINATE || !extreme_of(first, true, &right) ||
        !extreme_of(second, false, &left))
    {
        return 0;
    }
    const litryn_i64 em = upem, limit = em / 20;
    const litryn_i64 sum = LITRYN_OPTICAL_BAND * (first_advance - right + left) +
                           side_depth(first, true, right, limit) +
                           side_depth(second, false, left, limit);
    const litryn_i64 gap = floor_div(sum, LITRYN_OPTICAL_BAND);
    const litryn_i64 target = floor_div(em * LITRYN_OPTICAL_TARGET, 1000);
    const litryn_i64 high = em / 20;
    litryn_i64 low = -(em / 10);
    const litryn_u32 shared = first->rows & second->rows;
    for (int k = 0; k < LITRYN_OPTICAL_ROWS; ++k)
    {
        if (shared & (UINT32_C(1) << k))
        {
            /* Never nearer than a fiftieth of an em in the band, or three quarters of the target
             * above it (unmeasured: a capital's arm over an ascender); a pair nearer already is
             * not closed. */
            const litryn_i64 nearest = k < LITRYN_OPTICAL_BAND ? em / 50 : target * 3 / 4;
            const litryn_i64 room = nearest - (first_advance - first->right[k] + second->left[k]);
            const litryn_i64 bound = room < 0 ? room : 0;
            low = bound > low ? bound : low;
        }
    }
    litryn_i64 move = target - gap;
    move = move < low ? low : move > high ? high : move;
    return (litryn_i32)move;
}

void litryn_optical_cache_init(litryn_optical_cache *c, litryn_allocator allocator)
{
    *c = (litryn_optical_cache){.allocator = allocator};
}

void litryn_optical_cache_destroy(litryn_optical_cache *c)
{
    if (c->entries)
    {
        litryn_deallocate(c->allocator, c->entries, c->capacity * sizeof(*c->entries),
                          _Alignof(litryn_optical_entry));
    }
    *c = (litryn_optical_cache){.allocator = c->allocator};
}

static size_t slot(const void *face, litryn_u32 glyph, size_t capacity)
{
    uint64_t h = (uint64_t)(uintptr_t)face * UINT64_C(0x9e3779b97f4a7c15) ^ glyph;
    h ^= h >> 29;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 32;
    return (size_t)(h & (capacity - 1));
}

const litryn_optical_profile *litryn_optical_cache_find(const litryn_optical_cache *c,
                                                        const void *face, litryn_u32 glyph)
{
    if (!c->capacity)
    {
        return NULL;
    }
    for (size_t i = slot(face, glyph, c->capacity);; i = (i + 1) & (c->capacity - 1))
    {
        const litryn_optical_entry *e = &c->entries[i];
        if (!e->used)
        {
            return NULL;
        }
        if (e->face == face && e->glyph == glyph)
        {
            return &e->profile;
        }
    }
}

static void place(litryn_optical_entry *entries, size_t capacity, const litryn_optical_entry *e)
{
    size_t i = slot(e->face, e->glyph, capacity);
    while (entries[i].used)
    {
        i = (i + 1) & (capacity - 1);
    }
    entries[i] = *e;
}

litryn_result litryn_optical_cache_put(litryn_optical_cache *c, const void *face, litryn_u32 glyph,
                                       const litryn_optical_profile *profile)
{
    if (litryn_optical_cache_find(c, face, glyph))
    {
        return LITRYN_OK;
    }
    if (2 * (c->count + 1) > c->capacity)
    {
        const size_t capacity = c->capacity ? 2 * c->capacity : 64;
        if (capacity > SIZE_MAX / 2 / sizeof(*c->entries))
        {
            return LITRYN_ERROR_LIMIT;
        }
        void *memory = NULL;
        const litryn_result status = litryn_allocate(c->allocator, capacity * sizeof(*c->entries),
                                                     _Alignof(litryn_optical_entry), &memory);
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_optical_entry *entries = memory;
        memset(entries, 0, capacity * sizeof(*entries));
        for (size_t i = 0; i < c->capacity; ++i)
        {
            if (c->entries[i].used)
            {
                place(entries, capacity, &c->entries[i]);
            }
        }
        if (c->entries)
        {
            litryn_deallocate(c->allocator, c->entries, c->capacity * sizeof(*c->entries),
                              _Alignof(litryn_optical_entry));
        }
        c->entries = entries;
        c->capacity = capacity;
    }
    const litryn_optical_entry e = {
        .face = face, .glyph = glyph, .used = true, .profile = *profile};
    place(c->entries, c->capacity, &e);
    ++c->count;
    return LITRYN_OK;
}
