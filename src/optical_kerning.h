#ifndef LITRYN_OPTICAL_KERNING_H
#define LITRYN_OPTICAL_KERNING_H
#include "litryn/allocator.h"
#include "litryn/types.h"
#include <stdbool.h>

/* `kerning: optical` (LANGUAGE §6): spacing read from the letters' outlines, in whole design
 * units of the face, independent of any shaper's kerning and the same on every platform. The
 * method is optical spacing's published one (side bearings measured from the outlines' extents at
 * several heights, with a depth limit, against a target gap), applied to each pair of letters.
 *
 * A glyph's profile is the horizontal extent of its outline at LITRYN_OPTICAL_ROWS heights,
 * row k at (2k + 1) / 64 em above the baseline, so rows 0 to 15 cover the band from the baseline
 * to half an em (lowercase letters and the lower part of capitals) and rows 16 to 31 the half em
 * above it. An outline is integer design units: lines exactly, each quadratic or cubic Bézier as
 * 16 chords through its points at t = i/16, kept exactly on a grid of 1/4096 unit; a row's left
 * extent is the floor of its leftmost crossing, its right extent the ceiling of its rightmost.
 *
 * A pair (litryn_optical_pair) is measured in the band. The first glyph's side is its advance
 * less its rightmost extent in the band, plus, for each band row, how far its outline there
 * stands back from that extent, at most a twentieth of an em (a row without ink counts that
 * twentieth); the second's likewise from its leftmost extent. The optical gap is the two sides'
 * sum with each row's depth averaged over the 16 rows, floored. The pair moves by the target
 * gap, LITRYN_OPTICAL_TARGET thousandths of an em, less that gap, at most a tenth of an em closer
 * and a twentieth further. It never closes the glyphs to nearer than a fiftieth of an em at a
 * band row where both have ink, or than three quarters of the target at a row above the band
 * (unmeasured there: a capital's arm over an ascender, `Th`); a pair nearer already is not
 * closed. A glyph with ink in fewer than eight band rows (punctuation, a space) moves no pair.
 * Every quantity scales with the em, so one answer in design units serves every size. */
enum
{
    LITRYN_OPTICAL_ROWS = 32,
    LITRYN_OPTICAL_BAND = 16,   /* rows measured; the rest guard against collision */
    LITRYN_OPTICAL_STEPS = 16,  /* chords per curve */
    LITRYN_OPTICAL_GRID = 4096, /* STEPS cubed: Bézier points exact on this grid */
    LITRYN_OPTICAL_TARGET = 150,
    LITRYN_OPTICAL_COORDINATE = 65536 /* design coordinates beyond ±this give no profile */
};

typedef struct litryn_optical_profile
{
    litryn_i32 left[LITRYN_OPTICAL_ROWS], right[LITRYN_OPTICAL_ROWS];
    litryn_u32 rows; /* bit k: the outline crosses row k */
} litryn_optical_profile;

/* An outline being read, as a drawing callback gives it (move, line, curves, close; y up). */
typedef struct litryn_optical_outline
{
    litryn_u32 upem;
    litryn_i64 x, y, start_x, start_y; /* design units */
    bool open, beyond;
    litryn_optical_profile profile;
} litryn_optical_outline;

void litryn_optical_outline_begin(litryn_optical_outline *, litryn_u32 upem);
void litryn_optical_outline_move(litryn_optical_outline *, litryn_i64 x, litryn_i64 y);
void litryn_optical_outline_line(litryn_optical_outline *, litryn_i64 x, litryn_i64 y);
void litryn_optical_outline_quadratic(litryn_optical_outline *, litryn_i64 cx, litryn_i64 cy,
                                      litryn_i64 x, litryn_i64 y);
void litryn_optical_outline_cubic(litryn_optical_outline *, litryn_i64 ax, litryn_i64 ay,
                                  litryn_i64 bx, litryn_i64 by, litryn_i64 x, litryn_i64 y);
void litryn_optical_outline_close(litryn_optical_outline *);
/* The profile; no rows when a coordinate lay beyond LITRYN_OPTICAL_COORDINATE. */
void litryn_optical_outline_end(litryn_optical_outline *, litryn_optical_profile *out);

/* The adjustment to the first glyph's advance, in design units (negative closes the pair). */
litryn_i32 litryn_optical_pair(const litryn_optical_profile *first, litryn_i64 first_advance,
                               const litryn_optical_profile *second, litryn_u32 upem);

/* Profiles by face (an opaque token, one face instance) and glyph, the allocator's, for one
 * operation. Only speed depends on it: a missing cache gives the same answers. */
typedef struct litryn_optical_entry litryn_optical_entry;

typedef struct litryn_optical_cache
{
    litryn_allocator allocator;
    litryn_optical_entry *entries;
    size_t capacity, count;
} litryn_optical_cache;

void litryn_optical_cache_init(litryn_optical_cache *, litryn_allocator);
void litryn_optical_cache_destroy(litryn_optical_cache *);
const litryn_optical_profile *litryn_optical_cache_find(const litryn_optical_cache *,
                                                        const void *face, litryn_u32 glyph);
/* On failure the cache is unchanged. */
litryn_result litryn_optical_cache_put(litryn_optical_cache *, const void *face, litryn_u32 glyph,
                                       const litryn_optical_profile *);
#endif
