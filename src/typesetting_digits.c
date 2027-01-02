#include "typesetting_digits.h"
#include "typesetting_analysis.h"
#include "typesetting_run_text.h"
#include "typesetting_shape.h"
#include "utf8.h"

#include <stddef.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

enum
{
    REACH = 4,    /* The characters beside a number that may set its digits otherwise. */
    SHOWN = 2,    /* Those of them that a face draws, at least, where the text goes on. */
    MIDDLE = 5,   /* The digits of a longer number, its first and last among them, set there. */
    LONGEST = 16, /* The digits of a run asked about. */
    BACK = 64,    /* The characters before it among which a letter settles the face before it. */
    BESIDE = 8,   /* And those that tell whether one starts a grapheme. */
    AROUND = REACH + MIDDLE + REACH,
    BETWEEN = REACH - 1, /* The characters between two numbers one of which is beside the other. */
    APART = 3,           /* The spaces that keep pairs set in one line from one another. */
    LINE = LITRYN_TYPESETTING_DIGITS * (1 + BETWEEN + 1 + APART),
    TEXTS = 8,
    PLACES = 256,
    BETWEENS = 16,
    MARKERS = 16
};

static const unsigned char ten[] = "0123456789";

/* The digits of a text by themselves and beside one another. */
typedef struct digit_text
{
    /* It is found again by its typography record, the face of the text before it and its script. */
    litryn_u64 values, before;
    litryn_typesetting_script script;
    litryn_u32 made;  /* Of those made, which, from one on; zero for none. */
    unsigned feature; /* What its script's glyphs are the face's own by, FEATURE_COUNT for none. */
    litryn_typesetting_digit_glyphs glyphs;
    litryn_typesetting_shaper_glyph alone[LITRYN_TYPESETTING_DIGITS];
    bool paired; /* `own` tells of each digit beside another too (set_pairs). */
    litryn_label_digits own;
} digit_text;

/* A number between the characters beside it, whose own digits and those of other numbers are 0s. */
typedef struct digit_place
{
    litryn_u32 text; /* Its digit_text (made); zero for none. */
    litryn_u32 value[AROUND];
    litryn_u16 others; /* A bit for each character that is another number's digit. */
    unsigned char count, first, digits;
} digit_place;

/* What a number holds itself at a place, and whether the shaper lets the text be cut on either side
 * of it, whichever digits are there: then nothing past the characters right beside it counts. */
typedef struct digit_known
{
    digit_place place;
    litryn_label_digits own;
    bool apart;
} digit_known;

/* What stands between two numbers, and which digits the one before it holds as its last and the one
 * after it as its first. */
typedef struct digit_between
{
    litryn_u32 text; /* As a place's. */
    litryn_u32 value[BETWEEN];
    size_t count;
    litryn_u16 last, first;
    bool apart; /* As of a place, beside each of the two. */
} digit_between;

/* A list's marker, and whether its text needs to hold no digit itself. */
typedef struct digit_marker
{
    litryn_u32 made; /* Its digit_text (made); zero for none. */
    bool free;
    litryn_marker_text text;
} digit_marker;

typedef struct digit_memory
{
    digit_text texts[TEXTS];
    digit_known places[PLACES]; /* Each where its own number says (place_slot). */
    digit_between betweens[BETWEENS];
    digit_marker markers[MARKERS];
    litryn_u32 made, between, marker;
} digit_memory;

/* One question being answered. */
typedef struct asker
{
    const litryn_typesetting_digits_request *r;
    const litryn_label_question *q;
    litryn_shape_analysis text;
    unsigned char letters; /* The script of its letters where all of it is plain, zero for none. */
    litryn_vector starts;  /* size_t: where each of its characters starts, and where it ends. */
    litryn_vector script;  /* unsigned char: a script's text. */
    litryn_shape_output zeros, set;
    litryn_vector pairs; /* litryn_typesetting_digit_pair: of the marker asked about. */
    litryn_typography_cursor contexts;
    size_t item; /* The last run's. */
    bool free;   /* The text is a marker that holds no digit itself (ask_marker). */
    digit_memory *memory;
} asker;

/* What a run of digits stands in: its text of one key, one level and one script. */
typedef struct standing
{
    size_t first, end; /* Its characters. */
    size_t item, context;
    const litryn_typography_values *values;
    unsigned char level;
    litryn_typesetting_shape_request q; /* As that text's, but for the text. */
    size_t from, to;                    /* With the characters beside them that are read. */
    litryn_typesetting_face before;     /* That of the text before it, zero for none. */
    bool apart; /* Its digits are text like any other: they are not set in one way there. */
} standing;

static bool stands_so(const litryn_typesetting_shaper_glyph *a,
                      const litryn_typesetting_shaper_glyph *b)
{
    return a->x_advance == b->x_advance && a->y_advance == b->y_advance &&
           a->x_offset == b->x_offset && a->y_offset == b->y_offset;
}

/* Text of `count` characters, `length` bytes, set by itself as `q` asks: *set where a shaper does.
 */
static litryn_result set_text(litryn_shape_output *out, litryn_typesetting_shape_request q,
                              litryn_typesetting_shape_fn shape, void *user,
                              const unsigned char *bytes, size_t length,
                              const litryn_typesetting_display_scalar *scalars, size_t count,
                              bool *set)
{
    q.domain = LITRYN_TYPESETTING_DISPLAY;
    q.utf8 = bytes;
    q.logical_start = q.context_start = 0;
    q.logical_length = q.context_length = length;
    q.pre_context = q.post_context = NULL;
    q.pre_context_count = q.post_context_count = 0;
    q.beginning = q.ending = true;
    q.level = 0;
    q.direction = LITRYN_TYPESETTING_LTR;
    litryn_typesetting_outcome outcome;
    TRY(litryn_shape_collect(out, &q, scalars, count, sizeof(*scalars),
                             offsetof(litryn_typesetting_display_scalar, byte_start),
                             sizeof(size_t), shape, user, &outcome));
    *set = outcome == LITRYN_TYPESETTING_SHAPED;
    return LITRYN_OK;
}

/* `count` digits set so, at most two of each: *alike where every one stands as it does by itself.
 */
static litryn_result set_digits(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                                litryn_typesetting_shape_fn shape, void *user,
                                const unsigned char *digits, size_t count, const digit_text *t,
                                bool *alike)
{
    litryn_typesetting_display_scalar scalars[2 * LITRYN_TYPESETTING_DIGITS + 1];
    for (size_t i = 0; i < count; ++i)
    {
        scalars[i] = (litryn_typesetting_display_scalar){digits[i], i, 1};
    }
    TRY(set_text(out, *q, shape, user, digits, count, scalars, count, alike));
    const litryn_typesetting_shaper_glyph *g = out->wire.data;
    *alike = *alike && out->wire.length == count;
    for (size_t i = 0; *alike && i < count; ++i)
    {
        const litryn_typesetting_shaper_glyph *alone = &t->alone[digits[i] - '0'];
        *alike = g[i].glyph == alone->glyph && stands_so(&g[i], alone);
    }
    return LITRYN_OK;
}

/* Each digit by itself: t's glyphs, its 0 and those that stand otherwise. */
static litryn_result set_ten(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                             litryn_typesetting_shape_fn shape, void *user, digit_text *t)
{
    const litryn_typesetting_display_scalar scalar = {.value = '0', .byte_length = 1};
    for (size_t d = 0; d < LITRYN_TYPESETTING_DIGITS; ++d)
    {
        litryn_typesetting_display_scalar one = scalar;
        one.value = ten[d];
        bool set;
        TRY(set_text(out, *q, shape, user, ten + d, 1, &one, 1, &set));
        const litryn_typesetting_shaper_glyph *g = out->wire.data;
        const bool alone = set && out->wire.length == 1 && g->glyph;
        t->glyphs.glyph[d] = set && out->wire.length ? (litryn_u32)g->glyph : 0;
        t->alone[d] = alone ? *g : (litryn_typesetting_shaper_glyph){0};
        if (!alone || !stands_so(g, &t->alone[0]))
        {
            t->own.always |= (litryn_u16)(d ? 1u << d : LITRYN_LABEL_DIGITS_ALL);
        }
    }
    if ((t->own.always | 1u) == LITRYN_LABEL_DIGITS_ALL)
    {
        litryn_label_digits_hold(&t->own); /* The 0 alone stands for no other. */
    }
    return LITRYN_OK;
}

litryn_result litryn_typesetting_digits_set(litryn_shape_output *output,
                                            const litryn_typesetting_shape_request *q,
                                            litryn_typesetting_shape_fn shape, void *user,
                                            litryn_typesetting_digit_glyphs *out)
{
    digit_text t = {0};
    TRY(set_ten(output, q, shape, user, &t));
    *out = t.glyphs;
    return LITRYN_OK;
}

/* The characters a marker's digits are set beside, by themselves: the digits first. */
typedef struct marker_alone
{
    litryn_u32 value[LITRYN_TYPESETTING_DIGITS + LITRYN_MARKER_CHARACTERS];
    litryn_typesetting_shaper_glyph glyph[LITRYN_TYPESETTING_DIGITS + LITRYN_MARKER_CHARACTERS];
    size_t count;
} marker_alone;

/* Pairs of the characters of a marker_alone, by their places there: a bit of `right` of the first
 * for each character after it. */
typedef struct marker_pairs
{
    litryn_u64 right[LITRYN_TYPESETTING_DIGITS + LITRYN_MARKER_CHARACTERS];
} marker_pairs;

_Static_assert(LITRYN_TYPESETTING_DIGITS + LITRYN_MARKER_CHARACTERS <= 64, "a bit for each");

/* `count` characters set by themselves, each one glyph: *set where they are. */
static litryn_result set_characters(litryn_shape_output *out,
                                    const litryn_typesetting_shape_request *q,
                                    litryn_typesetting_shape_fn shape, void *user,
                                    const litryn_u32 *value, size_t count, bool *set)
{
    unsigned char bytes[4 * LINE];
    litryn_typesetting_display_scalar scalars[LINE];
    size_t length = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t size = litryn_utf8_encode_scalar(value[i], bytes + length);
        scalars[i] = (litryn_typesetting_display_scalar){value[i], length, size};
        length += size;
    }
    TRY(set_text(out, *q, shape, user, bytes, length, scalars, count, set));
    *set = *set && out->wire.length == count;
    for (size_t i = 0; *set && i < count; ++i)
    {
        const litryn_typesetting_shaper_glyph *g =
            (const litryn_typesetting_shaper_glyph *)out->wire.data + i;
        *set = g->glyph && g->cluster_start == scalars[i].byte_start;
    }
    return LITRYN_OK;
}

/* What glyph `g` takes more than `alone`; false where it is another or is raised. */
static bool place_more(const litryn_typesetting_shaper_glyph *g,
                       const litryn_typesetting_shaper_glyph *alone, litryn_typesetting_place *out)
{
    const int64_t advance = g->x_advance - alone->x_advance;
    const int64_t offset = g->x_offset - alone->x_offset;
    *out = (litryn_typesetting_place){(int32_t)advance, (int32_t)offset};
    return g->glyph == alone->glyph && g->y_advance == alone->y_advance &&
           g->y_offset == alone->y_offset && out->advance == advance && out->offset == offset;
}

/* The digits and what stands beside one in marker `m`, each by itself: the digits as `t` has them
 * (set_ten). */
static litryn_result set_alone(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                               litryn_typesetting_shape_fn shape, void *user,
                               const litryn_marker_text *m, const digit_text *t, marker_alone *a,
                               bool *set)
{
    *set = true;
    for (a->count = 0; a->count < LITRYN_TYPESETTING_DIGITS; ++a->count)
    {
        a->value[a->count] = ten[a->count];
        a->glyph[a->count] = t->alone[a->count];
        *set = *set && a->glyph[a->count].glyph;
    }
    for (size_t i = 0; i < m->count; ++i)
    {
        size_t at = 0;
        while (at < a->count && a->value[at] != m->value[i])
        {
            ++at;
        }
        a->value[at] = m->value[i];
        a->count += at == a->count;
    }
    for (size_t i = LITRYN_TYPESETTING_DIGITS; *set && i < a->count; ++i)
    {
        TRY(set_characters(out, q, shape, user, a->value + i, 1, set));
        a->glyph[i] = *set ? *(const litryn_typesetting_shaper_glyph *)out->wire.data
                           : (litryn_typesetting_shaper_glyph){0};
    }
    return LITRYN_OK;
}

static bool marker_digit(const litryn_marker_text *m, size_t i)
{
    return i < m->count && (m->digits >> i & 1u);
}

/* The pairs with a digit that characters of marker `m`, of `a`, can come to stand in: of its
 * numbers' digits, and of them with another character, no digit its text holds itself. */
static marker_pairs pairs_of(const litryn_marker_text *m, const marker_alone *a)
{
    const litryn_u64 digits = (UINT64_C(1) << LITRYN_TYPESETTING_DIGITS) - 1;
    marker_pairs p = {{0}};
    for (size_t i = 0; i + 1 < m->count; ++i)
    {
        const bool before = marker_digit(m, i);
        const bool after = marker_digit(m, i + 1);
        size_t other = LITRYN_TYPESETTING_DIGITS;
        while (other < a->count && a->value[other] != m->value[before ? i + 1 : i])
        {
            ++other;
        }
        for (size_t d = 0; before && d < LITRYN_TYPESETTING_DIGITS; ++d)
        {
            p.right[d] |= after ? digits : other < a->count ? UINT64_C(1) << other : 0;
        }
        if (after && !before && other < a->count)
        {
            p.right[other] |= digits;
        }
    }
    return p;
}

/* Of the pairs `p`, those one of whose characters stands otherwise in a line that has each of them
 * once: no other stands otherwise by itself. */
static litryn_result meet_pairs(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                                litryn_typesetting_shape_fn shape, void *user,
                                const marker_alone *a, marker_pairs *p, bool *set)
{
    enum
    {
        DIGITS = LITRYN_TYPESETTING_DIGITS,
        MOST = DIGITS * DIGITS + LITRYN_MARKER_CHARACTERS * 2 * DIGITS + 1
    };

    unsigned char text[MOST];
    size_t count = 0;
    /* 0 010203 … 1 1213 … 9, each digit beside each, */
    for (size_t i = 0; p->right[0] & 1u && i < DIGITS; ++i)
    {
        text[count++] = (unsigned char)i;
        for (size_t k = i + 1; k < DIGITS; ++k)
        {
            text[count++] = (unsigned char)i;
            text[count++] = (unsigned char)k;
        }
    }
    /* and 0.1.2. … 9. for each other character. */
    for (size_t k = DIGITS; k < a->count; ++k)
    {
        for (size_t d = 0; (p->right[k] || p->right[0] >> k & 1u) && d < DIGITS; ++d)
        {
            text[count++] = (unsigned char)d;
            text[count++] = (unsigned char)k;
        }
    }
    text[count++] = 0; /* What a first 0 stands after. */
    marker_pairs met = {{0}};
    for (size_t at = 0; *set && at + 1 < count; at += LINE - 1)
    {
        litryn_u32 line[LINE];
        const size_t length = count - at < LINE ? count - at : LINE;
        for (size_t i = 0; i < length; ++i)
        {
            line[i] = a->value[text[at + i]];
        }
        TRY(set_characters(out, q, shape, user, line, length, set));
        for (size_t i = 0; *set && i < length; ++i)
        {
            const size_t x = text[at + i];
            litryn_typesetting_place more;
            if (place_more((const litryn_typesetting_shaper_glyph *)out->wire.data + i,
                           a->glyph + x, &more) &&
                !more.advance && !more.offset)
            {
                continue;
            }
            met.right[x] |= i + 1 < length ? UINT64_C(1) << text[at + i + 1] : 0;
            met.right[i ? text[at + i - 1] : x] |= i ? UINT64_C(1) << x : 0;
        }
    }
    for (size_t i = 0; i < a->count; ++i)
    {
        p->right[i] &= met.right[i];
    }
    return LITRYN_OK;
}

/* Whether spaces beside a character of `a` change nothing of it: several pairs take one line. */
static litryn_result set_spaced(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                                litryn_typesetting_shape_fn shape, void *user,
                                const marker_alone *a, bool *spaced)
{
    litryn_u32 line[LINE];
    *spaced = a->count <= LINE / (1 + APART);
    for (size_t i = 0; *spaced && i < a->count * (1 + APART); ++i)
    {
        line[i] = i % (1 + APART) ? ' ' : a->value[i / (1 + APART)];
    }
    TRY(*spaced ? set_characters(out, q, shape, user, line, a->count * (1 + APART), spaced)
                : LITRYN_OK);
    for (size_t i = 0; *spaced && i < a->count; ++i)
    {
        litryn_typesetting_place more;
        *spaced =
            place_more((const litryn_typesetting_shaper_glyph *)out->wire.data + i * (1 + APART),
                       a->glyph + i, &more) &&
            !more.advance && !more.offset;
    }
    return LITRYN_OK;
}

/* Appends to `pairs` what the characters of each pair of `p` take more beside each other, as many
 * of them in one line as `each`. */
static litryn_result set_apart(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                               litryn_typesetting_shape_fn shape, void *user, const marker_alone *a,
                               const marker_pairs *p, size_t each, litryn_vector *pairs, bool *set)
{
    const size_t step = 2 + APART;
    const size_t all = a->count * a->count;
    for (size_t next = 0; *set && next < all;)
    {
        size_t of[LINE / (2 + APART)];
        size_t count = 0;
        litryn_u32 line[LINE];
        for (; count < each && next < all; ++next)
        {
            if (p->right[next / a->count] >> next % a->count & 1u)
            {
                of[count++] = next;
            }
        }
        for (size_t i = 0; i < count * step; ++i)
        {
            const size_t pair = of[i / step];
            line[i] = i % step > 1 ? ' ' : a->value[i % step ? pair % a->count : pair / a->count];
        }
        TRY(count ? set_characters(out, q, shape, user, line, count * step - APART, set)
                  : LITRYN_OK);
        const litryn_typesetting_shaper_glyph *g = out->wire.data;
        for (size_t i = 0; *set && i < count; ++i)
        {
            const size_t left = of[i] / a->count;
            const size_t right = of[i] % a->count;
            litryn_typesetting_digit_pair pair = {.character = {a->value[left], a->value[right]}};
            *set = place_more(g + i * step, a->glyph + left, &pair.place[0]) &&
                   place_more(g + i * step + 1, a->glyph + right, &pair.place[1]);
            if (*set && (pair.place[0].advance || pair.place[0].offset || pair.place[1].advance ||
                         pair.place[1].offset))
            {
                TRY(litryn_vector_append(pairs, &pair, 1));
            }
        }
    }
    return LITRYN_OK;
}

/* litryn_typesetting_marker_set with the digits by themselves as `t` has them (set_ten). */
static litryn_result set_marker(litryn_shape_output *out, const litryn_typesetting_shape_request *q,
                                litryn_typesetting_shape_fn shape, void *user,
                                const litryn_marker_text *m, const digit_text *t,
                                litryn_typesetting_digit_glyphs *glyphs, litryn_vector *pairs,
                                bool *set)
{
    marker_alone a;
    *glyphs = (litryn_typesetting_digit_glyphs){.first_pair = (litryn_u32)pairs->length};
    TRY(set_alone(out, q, shape, user, m, t, &a, set));
    for (size_t d = 0; *set && d < LITRYN_TYPESETTING_DIGITS; ++d)
    {
        litryn_typesetting_shaper_glyph zero = a.glyph[0];
        zero.glyph = a.glyph[d].glyph;
        glyphs->glyph[d] = (litryn_u32)a.glyph[d].glyph;
        *set = place_more(a.glyph + d, &zero, &glyphs->place[d]);
    }
    marker_pairs p = pairs_of(m, &a);
    bool any = false;
    bool spaced = false;
    TRY(*set ? meet_pairs(out, q, shape, user, &a, &p, set) : LITRYN_OK);
    for (size_t i = 0; *set && i < a.count; ++i)
    {
        any = any || p.right[i];
    }
    TRY(any ? set_spaced(out, q, shape, user, &a, &spaced) : LITRYN_OK);
    TRY(any ? set_apart(out, q, shape, user, &a, &p, spaced ? LINE / (2 + APART) : 1, pairs, set)
            : LITRYN_OK);
    glyphs->pair_count = (litryn_u32)pairs->length - glyphs->first_pair;
    return LITRYN_OK;
}

litryn_result litryn_typesetting_marker_set(litryn_shape_output *out,
                                            const litryn_typesetting_shape_request *q,
                                            litryn_typesetting_shape_fn shape, void *user,
                                            const litryn_marker_text *m,
                                            litryn_typesetting_digit_glyphs *glyphs,
                                            litryn_vector *pairs, bool *set)
{
    digit_text t = {0};
    TRY(set_ten(out, q, shape, user, &t));
    return set_marker(out, q, shape, user, m, &t, glyphs, pairs, set);
}

/* What the `side` of two characters takes more beside the other. */
static litryn_typesetting_place pair_place(const litryn_typesetting_digit_pair *pairs, size_t count,
                                           litryn_u32 left, litryn_u32 right, unsigned side)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (pairs[i].character[0] == left && pairs[i].character[1] == right)
        {
            return pairs[i].place[side];
        }
    }
    return (litryn_typesetting_place){0};
}

litryn_typesetting_place
litryn_typesetting_marker_place(const litryn_typesetting_digit_glyphs *glyphs,
                                const litryn_typesetting_digit_pair *pairs,
                                const litryn_marker_text *m, const litryn_u32 *shown, size_t i)
{
    litryn_typesetting_place p = {0};
    if (marker_digit(m, i))
    {
        p = glyphs->place[shown[i] - '0'];
    }
    pairs += glyphs->pair_count ? glyphs->first_pair : 0;
    for (unsigned side = 0; side < 2 && glyphs->pair_count; ++side)
    {
        /* It is the right one of the pair it ends, and the left one of the one it begins. */
        const size_t left = side ? i - 1 : i;
        if ((side && !i) || left + 1 >= m->count ||
            !(marker_digit(m, left) || marker_digit(m, left + 1)))
        {
            continue;
        }
        const litryn_typesetting_place now =
            pair_place(pairs, glyphs->pair_count, shown[left], shown[left + 1], side);
        const litryn_typesetting_place was =
            pair_place(pairs, glyphs->pair_count, m->value[left], m->value[left + 1], side);
        p.advance += now.advance - was.advance;
        p.offset += now.offset - was.offset;
    }
    return p;
}

/* Which digits stand otherwise beside another than by themselves. A 0 is what the text holds for
 * any of them, so where one stands otherwise beside that, each is held. */
static litryn_result set_pairs(asker *a, const litryn_typesetting_shape_request *q, digit_text *t)
{
    const litryn_typesetting_digits_request *r = a->r;
    for (unsigned c = 0; c < LITRYN_TYPESETTING_DIGITS && t->own.always != LITRYN_LABEL_DIGITS_ALL;
         ++c)
    {
        /* Each digit after a c and before one. */
        unsigned char text[2 * LITRYN_TYPESETTING_DIGITS + 1];
        for (size_t d = 0; d < LITRYN_TYPESETTING_DIGITS; ++d)
        {
            text[2 * d] = ten[c];
            text[2 * d + 1] = ten[d];
        }
        text[sizeof(text) - 1] = ten[c];
        bool alike;
        TRY(set_digits(&a->set, q, r->shape, r->shape_user, text, sizeof(text), t, &alike));
        bool found = alike;
        for (size_t i = 0; !alike && i < sizeof(text) - 1; ++i)
        {
            const unsigned x = (unsigned)(text[i] - '0');
            const unsigned y = (unsigned)(text[i + 1] - '0');
            bool pair;
            TRY(set_digits(&a->set, q, r->shape, r->shape_user, text + i, 2, t, &pair));
            if (!pair)
            {
                found = true;
                t->own.after[x] |= (litryn_u16)(1u << y);
                t->own.always |= x && y ? 0 : LITRYN_LABEL_DIGITS_ALL;
            }
        }
        if (!found)
        {
            litryn_label_digits_hold(&t->own);
        }
    }
    t->paired = true;
    return LITRYN_OK;
}

static const litryn_typography_context *context_of(asker *a, size_t item)
{
    return litryn_typography_context_in(litryn_typography_store_of(a->q->typography), &a->contexts,
                                        a->q->items[item].context);
}

static size_t start_of(const asker *a, size_t character)
{
    return ((const size_t *)a->starts.data)[character];
}

/* The item character i is in, from one near it on. */
static size_t item_of(const asker *a, size_t i, size_t near)
{
    const litryn_text_item *items = a->q->items;
    const size_t at = a->q->start + start_of(a, i);
    while (near && items[near].logical_start > at)
    {
        --near;
    }
    while (near + 1 < a->q->item_count &&
           at - items[near].logical_start >= items[near].logical_length)
    {
        ++near;
    }
    return near;
}

/* Whether character i, in item `item`, is of the text that s stands in: *item is the last one found
 * so. An object there may be a margin note that joins what stands on its two sides. */
static litryn_result of_text(asker *a, standing *s, size_t i, size_t *item, bool *out)
{
    const litryn_u32 value = ((const litryn_u32 *)a->text.codepoints.data)[i];
    const size_t k = item_of(a, i, *item);
    const litryn_text_item *in = &a->q->items[k];
    *out = false;
    s->apart |= in->kind == LITRYN_TEXT_ITEM_OBJECT;
    if (value == '\t' || in->kind == LITRYN_TEXT_ITEM_HARD_BREAK || s->apart)
    {
        return LITRYN_OK;
    }
    litryn_typesetting_key key;
    const litryn_run_text own = {s->context, &s->q.key, s->level, s->q.script};
    litryn_run_text text = {in->context, &s->q.key, ((const unsigned char *)a->text.levels.data)[i],
                            ((const litryn_typesetting_script *)a->text.scripts.data)[i]};
    if (k != *item && in->context != s->context)
    {
        const litryn_typography_context *c = context_of(a, k);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->script_depth > 1)
        {
            return LITRYN_OK;
        }
        key = litryn_typesetting_key_of(c->values);
        text.key = &key;
    }
    TRY(litryn_run_goes_on(a->q->typography, &a->contexts, &own, &text, out));
    *item = *out ? k : *item;
    return LITRYN_OK;
}

/* Whether character i starts a grapheme. */
static litryn_result opens(const asker *a, size_t i, bool *out)
{
    const litryn_u32 *text = a->text.codepoints.data;
    *out = !i || (text[i - 1] >= ' ' && text[i - 1] <= '~' && text[i] >= ' ' && text[i] <= '~');
    if (*out)
    {
        return LITRYN_OK;
    }
    bool starts[4 * (BESIDE + 1)];
    const size_t from = start_of(a, i > BESIDE ? i - BESIDE : 0);
    TRY(litryn_typesetting_grapheme_starts(a->q->bytes + from, start_of(a, i + 1) - from, starts));
    *out = starts[start_of(a, i) - from];
    return LITRYN_OK;
}

/* A character beside s's digits, of the text they stand in or the first that is not. A soft hyphen
 * is set as the text before it is, and a mark as its base, whatever their own style. */
static litryn_result read_beside(const asker *a, standing *s, size_t i, bool on, size_t *shown)
{
    const litryn_u32 value = ((const litryn_u32 *)a->text.codepoints.data)[i];
    bool starts = true;
    TRY(on ? LITRYN_OK : opens(a, i, &starts));
    s->apart |= !starts || value == 0xad;
    *shown += !litryn_shape_transparent(value);
    return LITRYN_OK;
}

/* The font s's text takes for the characters `text`, one grapheme, `ends` where each ends in
 * `bytes`. */
static litryn_result font_of(const asker *a, standing *s, const litryn_u32 *text,
                             const size_t *ends, size_t count, const unsigned char *bytes,
                             litryn_typesetting_font *out)
{
    litryn_typesetting_scalar scalars[BACK];
    for (size_t i = 0; i < count; ++i)
    {
        const size_t start = i ? ends[i - 1] : 0;
        scalars[i] = (litryn_typesetting_scalar){.value = text[i],
                                                 .logical_start = (litryn_u32)start,
                                                 .logical_length = (litryn_u32)(ends[i] - start),
                                                 .level = s->level,
                                                 .script = s->q.script};
    }
    TRY(litryn_run_font(a->r->resolve_font, a->r->font_user, &s->q, bytes, scalars, count,
                        s->before, out));
    s->apart |= !out->found;
    return LITRYN_OK;
}

static litryn_result digit_font(const asker *a, standing *s, unsigned digit,
                                litryn_typesetting_font *out)
{
    const litryn_u32 value = ten[digit];
    const size_t end = 1;
    return font_of(a, s, &value, &end, 1, ten + digit, out);
}

/* The face of s's text up to character `to`, set from character `at` on, which starts a grapheme:
 * s->before. With `one`, apart where it has several. */
static litryn_result face_before(const asker *a, standing *s, size_t at, size_t to, bool one)
{
    const litryn_u32 *text = a->text.codepoints.data;
    s->apart |= to - at > BACK;
    while (at < to && !s->apart)
    {
        size_t ends[BACK];
        size_t count = 0;
        bool on = false;
        while (!on && at + count < to)
        {
            ends[count] = start_of(a, at + count + 1) - start_of(a, at);
            ++count;
            TRY(at + count < to ? opens(a, at + count, &on) : LITRYN_OK);
        }
        litryn_typesetting_font font;
        TRY(font_of(a, s, text + at, ends, count, a->q->bytes + start_of(a, at), &font));
        s->apart |= one && s->before.value && s->before.value != font.face.value;
        s->before = font.face;
        at += count;
    }
    return LITRYN_OK;
}

/* Reads the text s stands in back from its digits, to a letter that settles the face of what
 * follows it or to where it begins, and takes the face before them from there. */
static litryn_result read_before(asker *a, standing *s)
{
    const litryn_u32 *text = a->text.codepoints.data;
    size_t from = s->first;
    size_t item = s->item;
    size_t shown = 0;
    bool on = true;
    bool settled = false;
    while (from && on && !settled && !s->apart && s->first - from < BACK)
    {
        TRY(of_text(a, s, from - 1, &item, &on));
        s->apart |= on && s->first - from == REACH && shown < SHOWN;
        TRY(read_beside(a, s, from - 1, on, &shown));
        if (on)
        {
            --from;
            /* A face without them has them made of its capitals, a text of its own. */
            s->apart |= litryn_typesetting_small_capital(&s->q.key, text[from]) != 0;
            s->from = s->first - from <= REACH ? from : s->from;
            if (s->first - from >= REACH && litryn_shape_settles(text[from]))
            {
                TRY(opens(a, from, &settled));
            }
        }
    }
    bool starts;
    TRY(opens(a, from, &starts)); /* A mark of theirs there stands on what is before them. */
    s->apart |= !settled && (!starts || ((from || a->q->before) && on));
    return s->apart ? LITRYN_OK : face_before(a, s, from, s->first, false);
}

/* Reads what stands after s's digits. */
static litryn_result read_after(asker *a, standing *s)
{
    const litryn_u32 *text = a->text.codepoints.data;
    size_t item = s->item;
    size_t shown = 0;
    bool on = true;
    while (s->to < a->text.codepoints.length && on && !s->apart)
    {
        TRY(of_text(a, s, s->to, &item, &on));
        if (s->to - s->end == REACH)
        {
            s->apart |= on && shown < SHOWN;
            break;
        }
        TRY(read_beside(a, s, s->to, on, &shown));
        if (on)
        {
            s->apart |= litryn_typesetting_small_capital(&s->q.key, text[s->to++]) != 0;
        }
    }
    s->apart |= a->q->after && on && s->to == a->text.codepoints.length;
    return LITRYN_OK;
}

/* The one face the ten digits have there, and its token; apart where they have several. */
static litryn_result one_face(asker *a, standing *s)
{
    for (unsigned d = 0; d < LITRYN_TYPESETTING_DIGITS && !s->apart; ++d)
    {
        litryn_typesetting_font font;
        TRY(digit_font(a, s, d, &font));
        s->apart |= d && font.face.value != s->q.face.value;
        s->q.face = font.face;
        s->q.font_token = font.token;
    }
    return LITRYN_OK;
}

/* The script a number stands in, and the numbers in it. */
typedef struct script_of
{
    litryn_run_script text;
    size_t run, run_end;
    bool digits; /* It is nothing else. */
} script_of;

static litryn_text_item read_item(void *user, size_t i)
{
    return ((const asker *)user)->q->items[i];
}

static bool run_within(const asker *a, size_t k, const litryn_run_script *script)
{
    const size_t start = a->q->runs[k].at.start;
    return start >= script->start && start < script->end;
}

/* The script of s's digits, those of run r. An object in it may be maths, which no face's own
 * glyphs stand beside; and a script of several faces has each choose its glyphs by all of its text,
 * so by these digits too. */
static litryn_result script_text(asker *a, standing *s, size_t r, script_of *out)
{
    const litryn_run_items items = {read_item, a, 0, a->q->item_count};
    *out = (script_of){.run = r};
    TRY(litryn_run_script_of(a->q->typography, &a->contexts, &items, s->item, &out->text));
    s->apart |= out->text.objects || (a->q->before && out->text.start == a->q->start) ||
                (a->q->after && out->text.end == a->q->start + a->q->length);
    while (out->run && run_within(a, out->run - 1, &out->text))
    {
        --out->run;
    }
    size_t shown = 0;
    for (out->run_end = out->run;
         out->run_end < a->q->run_count && run_within(a, out->run_end, &out->text); ++out->run_end)
    {
        shown += a->q->runs[out->run_end].at.length;
    }
    out->digits = !out->text.nested && shown == out->text.end - out->text.start;
    size_t from = s->first;
    size_t to = s->end;
    while (from && a->q->start + start_of(a, from) > out->text.start)
    {
        --from;
    }
    while (to < a->text.codepoints.length && a->q->start + start_of(a, to) < out->text.end)
    {
        ++to;
    }
    if (out->text.nested || s->apart || (from == s->first && to == s->end))
    {
        return LITRYN_OK;
    }
    size_t item = s->item;
    for (size_t i = from; i < to && !s->apart; ++i)
    {
        bool on;
        TRY(of_text(a, s, i, &item, &on));
        s->apart |= !on;
    }
    const litryn_typesetting_face before = s->before;
    s->before = (litryn_typesetting_face){0};
    TRY(face_before(a, s, from, to, true));
    s->before = before;
    return LITRYN_OK;
}

/* The glyphs a script's digits take: *feature of its face, where it has all of the script's text
 * whichever digits its numbers show, FEATURE_COUNT where it never does; apart otherwise. */
static litryn_result script_feature(asker *a, standing *s, const script_of *in, unsigned *feature)
{
    *feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    if (!a->r->script_glyphs || in->text.nested)
    {
        return LITRYN_OK;
    }
    litryn_vector_clear(&a->script);
    TRY(litryn_vector_append(&a->script, a->q->bytes + (in->text.start - a->q->start),
                             in->digits ? 1 : in->text.end - in->text.start));
    unsigned char *text = a->script.data;
    for (size_t d = 0; d < LITRYN_TYPESETTING_DIGITS && !s->apart; ++d)
    {
        text[0] = in->digits ? ten[d] : text[0];
        for (size_t i = in->run; !in->digits && i < in->run_end; ++i)
        {
            const litryn_text_digits *at = &a->q->runs[i].at;
            memset(text + (at->start - in->text.start), ten[d], at->length);
        }
        unsigned one;
        TRY(litryn_run_script_feature(a->r->script_glyphs, a->r->script_glyphs_user, s->q.face,
                                      s->q.key.position, text, a->script.length, &one));
        s->apart |= d && one != *feature;
        *feature = one;
    }
    return LITRYN_OK;
}

/* The key s's digits are set in, with their script's own glyphs. */
static litryn_typesetting_shape_request as_set(const standing *s, unsigned feature)
{
    litryn_typesetting_shape_request q = s->q;
    if (feature != LITRYN_TYPOGRAPHY_FEATURE_COUNT)
    {
        q.key.features_on |= UINT64_C(1) << feature;
        q.key.features_off &= ~(UINT64_C(1) << feature);
    }
    return q;
}

/* The digits of s's text, those of run r: found again, or in `made`. */
static litryn_result read_digits(asker *a, standing *s, size_t r, digit_text *made,
                                 digit_text **out)
{
    digit_memory *m = a->memory;
    script_of in = {.digits = true};
    const bool script = s->q.key.position != LITRYN_TYPOGRAPHY_POSITION_NORMAL;
    TRY(script ? script_text(a, s, r, &in) : LITRYN_OK);
    if (s->apart)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; in.digits && i < TEXTS; ++i)
    {
        digit_text *t = &m->texts[i];
        if (t->made && t->values == (litryn_u64)(uintptr_t)s->values &&
            t->before == s->before.value && !memcmp(&t->script, &s->q.script, sizeof(t->script)))
        {
            litryn_typesetting_font font;
            TRY(digit_font(a, s, 0, &font));
            s->q.face = font.face;
            s->q.font_token = font.token;
            *out = t;
            return LITRYN_OK;
        }
    }
    *made = (digit_text){.values = (litryn_u64)(uintptr_t)s->values,
                         .before = s->before.value,
                         .script = s->q.script,
                         .made = ++m->made,
                         .feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT};
    *out = made;
    TRY(one_face(a, s));
    TRY(script && !s->apart ? script_feature(a, s, &in, &made->feature) : LITRYN_OK);
    if (s->apart)
    {
        litryn_label_digits_hold(&made->own);
    }
    else
    {
        const litryn_typesetting_shape_request q = as_set(s, made->feature);
        TRY(set_ten(&a->set, &q, a->r->shape, a->r->shape_user, made));
    }
    if (in.digits)
    {
        digit_text *kept = &m->texts[made->made % TEXTS];
        *kept = *made;
        *out = kept;
    }
    return LITRYN_OK;
}

/* Characters set by themselves, and where each starts and the last ends. */
typedef struct digit_line
{
    litryn_u32 value[LINE];
    size_t starts[LINE + 1];
    size_t count;
} digit_line;

/* A place being set. */
typedef struct place_text
{
    const digit_place *place;
    const digit_text *text;
    const litryn_typesetting_shape_request *q;
    digit_line zeros; /* Its characters. */
    unsigned cuts;    /* A bit for each that a number starts at or ends before. */
    bool apart;       /* Whether every line set of it can be cut there (line_cut). */
} place_text;

static place_text place_make(const litryn_typesetting_shape_request *q, const digit_text *t,
                             const digit_place *o)
{
    const unsigned digits = ((1u << o->digits) - 1u) << o->first | o->others;
    place_text p = {.place = o, .text = t, .q = q, .cuts = digits ^ digits << 1, .apart = true};
    p.zeros.count = o->count;
    memcpy(p.zeros.value, o->value, o->count * sizeof(*o->value));
    return p;
}

static litryn_result set_line(const asker *a, const litryn_typesetting_shape_request *q,
                              digit_line *l, litryn_shape_output *out, bool *set)
{
    unsigned char bytes[4 * LINE];
    litryn_typesetting_display_scalar scalars[LINE];
    for (size_t i = 0; i < l->count; ++i)
    {
        const size_t size = litryn_utf8_encode_scalar(l->value[i], bytes + l->starts[i]);
        scalars[i] = (litryn_typesetting_display_scalar){l->value[i], l->starts[i], size};
        l->starts[i + 1] = l->starts[i] + size;
    }
    return set_text(out, *q, a->r->shape, a->r->shape_user, bytes, l->starts[l->count], scalars,
                    l->count, set);
}

/* Whether the shaper lets line `l`, set in `out`, be cut before the characters `cuts`, a bit for
 * each: what stands on one side of a cut changes nothing on the other, but for how the two glyphs
 * at it are kerned (PARAGRAPH_OPTIMIZATION "Reshaped patches"). */
static bool line_cut(const digit_line *l, const litryn_shape_output *out, unsigned cuts)
{
    bool cut = true;
    for (size_t i = 1; cut && i < l->count; ++i)
    {
        cut = !(cuts >> i & 1u) ||
              litryn_shape_certified(out, l->starts[i], LITRYN_TYPESETTING_UNSAFE_TO_CONCAT);
    }
    return cut;
}

/* The character of a line that a cluster starts with. */
static size_t line_character(const digit_line *l, size_t byte)
{
    size_t i = 0;
    while (l->starts[i] < byte)
    {
        ++i;
    }
    return i;
}

/* Whether line `l` stands as `zeros` does, set in a->zeros, whose 0s are digits in it: but for
 * those digits' own glyphs. */
static litryn_result line_alike(asker *a, const litryn_typesetting_shape_request *q,
                                const digit_text *t, const digit_line *zeros, digit_line *l,
                                bool *alike)
{
    TRY(set_line(a, q, l, &a->set, alike));
    const litryn_typesetting_shaper_glyph *was = a->zeros.wire.data;
    const litryn_typesetting_shaper_glyph *is = a->set.wire.data;
    const litryn_u32 *glyph = t->glyphs.glyph;
    *alike = *alike && a->zeros.wire.length == a->set.wire.length;
    size_t at = 0;
    for (size_t i = 0; *alike && i < a->set.wire.length; ++i)
    {
        while (l->starts[at] < is[i].cluster_start)
        {
            ++at;
        }
        *alike = is[i].cluster_start == was[i].cluster_start && stands_so(&is[i], &was[i]) &&
                 (l->value[at] == zeros->value[at]
                      ? was[i].glyph == is[i].glyph
                      : was[i].glyph == glyph[0] && is[i].glyph == glyph[l->value[at] - '0']);
    }
    return LITRYN_OK;
}

/* Whether the place stands with `digit` for the 0s of `at`, a bit a character, as it does. */
static litryn_result place_alike(asker *a, place_text *p, unsigned at, unsigned digit, bool *alike)
{
    digit_line l = p->zeros;
    for (size_t i = 0; i < l.count; ++i)
    {
        l.value[i] = at >> i & 1u ? ten[digit] : l.value[i];
    }
    TRY(line_alike(a, p->q, p->text, &p->zeros, &l, alike));
    p->apart = p->apart && line_cut(&l, &a->set, p->cuts);
    return LITRYN_OK;
}

/* Whether each of the place's own digits, 0s, is there by its glyph alone. */
static bool place_shown(const asker *a, const place_text *p)
{
    const litryn_typesetting_shaper_glyph *g = a->zeros.wire.data;
    const size_t first = p->place->first;
    size_t shown = 0;
    for (size_t i = 0; i < a->zeros.wire.length; ++i)
    {
        const size_t at = line_character(&p->zeros, g[i].cluster_start);
        if (at >= first && at < first + p->place->digits)
        {
            if (at != first + shown || g[i].glyph != p->text->glyphs.glyph[0])
            {
                return false;
            }
            ++shown;
        }
    }
    return shown == p->place->digits;
}

/* Whether `digit` stands as a 0 does as the first of the number and as its last. */
static litryn_result ends_alike(asker *a, place_text *p, unsigned digit, bool *head, bool *tail)
{
    const unsigned first = 1u << p->place->first;
    const unsigned last = 1u << (p->place->first + p->place->digits) >> 1;
    TRY(place_alike(a, p, first | last, digit, head));
    *tail = *head;
    if (*head || first == last)
    {
        return LITRYN_OK;
    }
    TRY(place_alike(a, p, first, digit, head));
    TRY(place_alike(a, p, last, digit, tail));
    if (*head && *tail)
    {
        /* Only both of them do not: two side by side are set_pairs'. */
        *head = *tail = p->place->digits == 2 && (p->text->own.after[digit] >> digit & 1u) != 0;
    }
    return LITRYN_OK;
}

/* The last digit of a number and the first of the one after it. */
typedef struct digit_ends
{
    unsigned char last, first;
} digit_ends;

/* `count` pairs with b between each, spaces after each but the last. */
static digit_line ends_line(const digit_between *b, const digit_ends *ends, size_t count)
{
    digit_line l = {.count = 0};
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; i && k < APART; ++k)
        {
            l.value[l.count++] = ' ';
        }
        l.value[l.count++] = ten[ends[i].last];
        memcpy(l.value + l.count, b->value, b->count * sizeof(*b->value));
        l.count += b->count;
        l.value[l.count++] = ten[ends[i].first];
    }
    return l;
}

/* Whether `count` pairs stand with b between them as those `shown` for them do, which have a 0 for
 * a digit read late: all set in one line. */
static litryn_result ends_stand(asker *a, const litryn_typesetting_shape_request *q,
                                const digit_text *t, const digit_between *b, const digit_ends *ends,
                                const digit_ends *shown, size_t count, bool *alike)
{
    digit_line zeros = ends_line(b, shown, count);
    digit_line l = ends_line(b, ends, count);
    TRY(set_line(a, q, &zeros, &a->zeros, alike));
    return *alike ? line_alike(a, q, t, &zeros, &l, alike) : LITRYN_OK;
}

/* Which of ten pairs do not, a bit for each. */
static litryn_result ask_ends(asker *a, const litryn_typesetting_shape_request *q,
                              const digit_text *t, const digit_between *b, const digit_ends *ends,
                              const digit_ends *shown, litryn_u16 *differ)
{
    bool all;
    *differ = 0;
    TRY(ends_stand(a, q, t, b, ends, shown, LITRYN_TYPESETTING_DIGITS, &all));
    for (size_t i = 0; i < LITRYN_TYPESETTING_DIGITS && !all; ++i)
    {
        bool one;
        TRY(ends_stand(a, q, t, b, ends + i, shown + i, 1, &one));
        *differ |= (litryn_u16)(one ? 0u : 1u << i);
    }
    return LITRYN_OK;
}

/* Which digits stand otherwise than a 0 as the first or the last of the place's number. */
static litryn_result ask_place(asker *a, const litryn_typesetting_shape_request *q,
                               const digit_text *t, const digit_place *place, digit_known *out)
{
    place_text p = place_make(q, t, place);
    bool set;
    *out = (digit_known){.place = *place};
    TRY(set_line(a, q, &p.zeros, &a->zeros, &set));
    if (!set || !place_shown(a, &p))
    {
        litryn_label_digits_hold(&out->own);
        return LITRYN_OK;
    }
    p.apart = line_cut(&p.zeros, &a->zeros, p.cuts);
    for (unsigned d = 1; d < LITRYN_TYPESETTING_DIGITS; ++d)
    {
        bool head;
        bool tail;
        TRY(ends_alike(a, &p, d, &head, &tail));
        out->own.first |= (litryn_u16)(head ? 0u : 1u << d);
        out->own.last |= (litryn_u16)(tail ? 0u : 1u << d);
    }
    out->apart = p.apart;
    return LITRYN_OK;
}

/* The digits held beside b: each that stands otherwise there than a 0, and both of a pair that
 * does not stand as each of them has the other stand. No pair does that where the text can be cut
 * beside each digit. */
static litryn_result ask_between(asker *a, const litryn_typesetting_shape_request *q,
                                 const digit_text *t, digit_between *b)
{
    digit_place pair = {.text = b->text,
                        .count = (unsigned char)(b->count + 2),
                        .digits = 1,
                        .others = (litryn_u16)(2u << b->count)};
    pair.value[0] = pair.value[b->count + 1] = '0';
    memcpy(pair.value + 1, b->value, b->count * sizeof(*b->value));
    digit_known one;
    TRY(ask_place(a, q, t, &pair, &one));
    b->last = one.own.last | one.own.always;
    b->apart = one.apart;
    pair.first = (unsigned char)(b->count + 1);
    pair.others = 1;
    TRY(ask_place(a, q, t, &pair, &one));
    b->first = one.own.first | one.own.always;
    b->apart = b->apart && one.apart;
    const unsigned last = b->last | t->own.always;
    const unsigned first = b->first | t->own.always;
    for (unsigned char c = 1; c < LITRYN_TYPESETTING_DIGITS && !b->apart; ++c)
    {
        digit_ends ends[LITRYN_TYPESETTING_DIGITS];
        digit_ends shown[LITRYN_TYPESETTING_DIGITS];
        for (unsigned char d = 0; d < LITRYN_TYPESETTING_DIGITS; ++d)
        {
            ends[d] = (digit_ends){c, d};
            shown[d] = (digit_ends){last >> c & 1u ? c : 0, first >> d & 1u ? d : 0};
        }
        litryn_u16 differ;
        TRY(ask_ends(a, q, t, b, ends, shown, &differ));
        b->last |= (litryn_u16)(differ ? 1u << c : 0u);
        b->first |= differ;
    }
    return LITRYN_OK;
}

/* What stands between a number and another, `count` characters from `value` on. */
static litryn_result find_between(asker *a, const litryn_typesetting_shape_request *q,
                                  const digit_text *t, const litryn_u32 *value, size_t count,
                                  const digit_between **out)
{
    digit_memory *m = a->memory;
    size_t slot = 0;
    while (slot < BETWEENS &&
           (m->betweens[slot].text != t->made || m->betweens[slot].count != count ||
            memcmp(m->betweens[slot].value, value, count * sizeof(*value)) != 0))
    {
        ++slot;
    }
    if (slot == BETWEENS)
    {
        digit_between b = {.text = t->made, .count = count};
        memcpy(b.value, value, count * sizeof(*value));
        TRY(ask_between(a, q, t, &b));
        slot = m->between++ % BETWEENS;
        m->betweens[slot] = b;
    }
    *out = &m->betweens[slot];
    return LITRYN_OK;
}

/* Whether character i of the place is another number's digit. */
static bool of_other(const digit_place *o, size_t i)
{
    return i < AROUND && (o->others >> i & 1u) != 0;
}

/* What the place's number holds of another near it, whichever that one's digits are; not *apart
 * where more than what is right beside a digit counts between the two. */
static litryn_result ask_others(asker *a, const litryn_typesetting_shape_request *q,
                                const digit_text *t, const digit_place *o, litryn_label_digits *own,
                                bool *apart)
{
    const digit_between *b;
    const size_t end = (size_t)o->first + o->digits;
    size_t count = 0;
    while (count < o->first && !of_other(o, o->first - 1 - count))
    {
        ++count;
    }
    if (count && count < o->first)
    {
        TRY(find_between(a, q, t, o->value + (o->first - count), count, &b));
        own->first |= b->first;
        *apart = *apart && b->apart;
    }
    count = 0;
    while (end + count < o->count && !of_other(o, end + count))
    {
        ++count;
    }
    if (count && end + count < o->count)
    {
        TRY(find_between(a, q, t, o->value + end, count, &b));
        own->last |= b->last;
        *apart = *apart && b->apart;
    }
    return LITRYN_OK;
}

/* The characters around run r, which stands as s says. */
static digit_place place_of(const asker *a, const standing *s, size_t r, const digit_text *t)
{
    const litryn_u32 *text = a->text.codepoints.data;
    const litryn_label_run *runs = a->q->runs;
    const size_t digits = s->end - s->first;
    digit_place p = {.text = t->made,
                     .first = (unsigned char)(s->first - s->from),
                     .digits = (unsigned char)(digits < MIDDLE ? digits : MIDDLE)};
    size_t k = r;
    while (k && runs[r].at.start - runs[k - 1].at.start < 4 * REACH + LONGEST)
    {
        --k;
    }
    for (size_t i = s->from; i < s->to; ++i)
    {
        const size_t at = a->q->start + start_of(a, i);
        while (k < a->q->run_count && runs[k].at.start + runs[k].at.length <= at)
        {
            ++k;
        }
        const bool digit = k < a->q->run_count && runs[k].at.start <= at;
        if (digit && k == r && i - s->first >= p.digits)
        {
            continue;
        }
        p.others |= (litryn_u16)(digit && k != r ? 1u << p.count : 0u);
        p.value[p.count++] = digit ? '0' : text[i];
    }
    return p;
}

static bool place_same(const digit_place *a, const digit_place *b)
{
    return a->text == b->text && a->others == b->others && a->count == b->count &&
           a->first == b->first && a->digits == b->digits &&
           !memcmp(a->value, b->value, a->count * sizeof(*a->value));
}

static size_t place_slot(const digit_place *p)
{
    litryn_u32 number = p->text ^ (litryn_u32)p->others << 8 ^ (litryn_u32)p->first << 24 ^
                        (litryn_u32)p->digits << 28;
    for (size_t i = 0; i < p->count; ++i)
    {
        number = (number ^ p->value[i]) * 0x9e3779b1u;
        number ^= number >> 15;
    }
    return number % PLACES;
}

static litryn_result find_place(asker *a, const litryn_typesetting_shape_request *q,
                                const digit_text *t, const digit_place *place,
                                const digit_known **out)
{
    digit_known *known = &a->memory->places[place_slot(place)];
    if (!place_same(&known->place, place))
    {
        digit_known asked;
        TRY(ask_place(a, q, t, place, &asked));
        *known = asked;
    }
    *out = known;
    return LITRYN_OK;
}

/* The place with the one character on either side of its number alone. */
static digit_place place_near(const digit_place *o)
{
    const size_t end = (size_t)o->first + o->digits;
    const size_t from = o->first ? o->first - 1u : 0;
    digit_place near = {.text = o->text,
                        .count = (unsigned char)((end < o->count ? end + 1 : end) - from),
                        .first = (unsigned char)(o->first - from),
                        .digits = o->digits};
    memcpy(near.value, o->value + from, near.count * sizeof(*near.value));
    return near;
}

/* What the characters beside run r have it hold. Where the text can be cut on either side of the
 * number, with any digit there, only how it is kerned with the glyph right beside it counts: one
 * drawn, for kerning passes over any other. */
static litryn_result ask_beside(asker *a, const standing *s, size_t r, const digit_text *t,
                                litryn_label_digits *own)
{
    if (s->from == s->first && s->to == s->end)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_shape_request q = as_set(s, t->feature);
    const digit_place place = place_of(a, s, r, t);
    const digit_place near = place_near(&place);
    const digit_known *known = NULL;
    bool apart = !litryn_shape_transparent(near.value[0]) &&
                 !litryn_shape_transparent(near.value[near.count - 1]);
    TRY(ask_others(a, &q, t, &place, own, &apart));
    if (apart && near.count < place.count)
    {
        TRY(find_place(a, &q, t, &near, &known));
        apart = known->apart;
        if (apart)
        {
            place_text p = place_make(&q, t, &place);
            TRY(set_line(a, &q, &p.zeros, &a->zeros, &apart));
            apart = apart && line_cut(&p.zeros, &a->zeros, p.cuts);
        }
    }
    else
    {
        apart = false;
    }
    TRY(apart ? LITRYN_OK : find_place(a, &q, t, &place, &known));
    litryn_label_digits_join(own, &known->own);
    return LITRYN_OK;
}

/* Whether what the paragraph holds besides the question's text has no say in how s's digits are
 * read: a letter before them settles that (litryn_shape_settles), with nothing between that reaches
 * past it, or, where the paragraph begins with that text, any letter of it. */
static bool stands_alone(const asker *a, const standing *s)
{
    const litryn_u32 *text = a->text.codepoints.data;
    if (!a->q->before)
    {
        return !a->q->after || a->letters;
    }
    size_t i = s->first;
    while (i && !litryn_shape_settles(text[i - 1]) &&
           litryn_shape_reach_of(text[i - 1]) == LITRYN_SHAPE_NEAR)
    {
        --i;
    }
    return i && litryn_shape_settles(text[i - 1]);
}

/* What run r stands in, but for what is beside it. */
static litryn_result stand(asker *a, const litryn_label_run *run, standing *s)
{
    const litryn_label_question *q = a->q;
    const size_t at = run->at.start - q->start;
    size_t low = 0;
    size_t high = a->text.codepoints.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (start_of(a, middle) < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    *s = (standing){.first = low, .end = low + run->at.length};
    s->from = s->first;
    s->to = s->end;
    if (!run->at.length || s->end > a->text.codepoints.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->item = a->item = item_of(a, s->first, a->item);
    s->context = q->items[s->item].context;
    const litryn_typography_context *c = context_of(a, s->item);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->values = c->values;
    s->level = ((const unsigned char *)a->text.levels.data)[s->first];
    s->q.key = litryn_typesetting_key_of(c->values);
    s->q.script = ((const litryn_typesetting_script *)a->text.scripts.data)[s->first];
    TRY(litryn_typography_get_text(q->typography, s->q.key.family, &s->q.family));
    TRY(litryn_typography_get_text(q->typography, s->q.key.language, &s->q.language));
    TRY(litryn_typesetting_key_features(q->typography, &s->q.key, &s->q.features));
    /* A first line's style, a script in a script and text to the left are not read here. */
    s->apart = run->at.length > LONGEST || s->level % 2 || c->first_line.held ||
               c->script_depth > 1 || item_of(a, s->end - 1, s->item) != s->item ||
               !stands_alone(a, s);
    bool on;
    TRY(opens(a, s->first, &on));
    s->apart |= !on;
    TRY(s->end < a->text.codepoints.length ? opens(a, s->end, &on) : LITRYN_OK);
    s->apart |= !on;
    return LITRYN_OK;
}

/* The question's marker, all text of one style and one face, every digit in it a number's; *read
 * false for another. */
static litryn_result marker_text(asker *a, standing *s, litryn_marker_text *m, bool *read)
{
    const litryn_u32 *text = a->text.codepoints.data;
    const litryn_label_run *runs = a->q->runs;
    const size_t count = a->text.codepoints.length;
    *read = count <= LITRYN_MARKER_CHARACTERS;
    *m = (litryn_marker_text){.count = *read ? (litryn_u32)count : 0};
    size_t run = 0;
    size_t item = s->item;
    for (size_t i = 0; *read && i < count; ++i)
    {
        const size_t at = a->q->start + start_of(a, i);
        while (run < a->q->run_count && runs[run].at.start + runs[run].at.length <= at)
        {
            ++run;
        }
        const bool digit = run < a->q->run_count && runs[run].at.start <= at;
        bool on;
        bool starts;
        litryn_typesetting_font font;
        unsigned char bytes[4];
        const size_t end = litryn_utf8_encode_scalar(text[i], bytes);
        TRY(of_text(a, s, i, &item, &on));
        TRY(opens(a, i, &starts));
        TRY(font_of(a, s, text + i, &end, 1, bytes, &font));
        m->value[i] = digit ? '0' : text[i];
        m->digits |= digit ? UINT32_C(1) << i : 0;
        *read = on && starts && !s->apart && font.face.value == s->q.face.value &&
                (digit || !(text[i] >= '0' && text[i] <= '9')) &&
                !litryn_shape_transparent(text[i]) &&
                !litryn_typesetting_small_capital(&s->q.key, text[i]);
    }
    return LITRYN_OK;
}

/* Whether marker `m`, set with the digits of each of `count` rows of `shown`, several in one line
 * with spaces between them, stands as they and the pairs of them say; `a->zeros` is its text's. */
static litryn_result markers_stand(asker *a, const litryn_typesetting_shape_request *q,
                                   const litryn_marker_text *m,
                                   const litryn_typesetting_digit_glyphs *glyphs,
                                   litryn_u32 (*shown)[LITRYN_MARKER_CHARACTERS], size_t count,
                                   bool *stand)
{
    const size_t step = m->count + APART;
    litryn_u32 line[LINE] = {0};
    for (size_t i = 0; i < count * step - APART; ++i)
    {
        line[i] = i % step < m->count ? shown[i / step][i % step] : ' ';
    }
    TRY(set_characters(&a->set, q, a->r->shape, a->r->shape_user, line, count * step - APART,
                       stand));
    for (size_t at = 0; *stand && at < count * step - APART; ++at)
    {
        const size_t i = at % step;
        if (i >= m->count)
        {
            continue;
        }
        const litryn_u32 *row = shown[at / step];
        litryn_typesetting_shaper_glyph was =
            ((const litryn_typesetting_shaper_glyph *)a->zeros.wire.data)[i];
        const litryn_typesetting_place place =
            litryn_typesetting_marker_place(glyphs, a->pairs.data, m, row, i);
        litryn_typesetting_place more;
        *stand = !marker_digit(m, i) || was.glyph == glyphs->glyph[0];
        was.glyph = marker_digit(m, i) ? glyphs->glyph[row[i] - '0'] : was.glyph;
        *stand = *stand &&
                 place_more((const litryn_typesetting_shaper_glyph *)a->set.wire.data + at, &was,
                            &more) &&
                 more.advance == place.advance && more.offset == place.offset;
    }
    return LITRYN_OK;
}

/* Whether the question's marker, in which run r stands as s says, needs to hold no digit itself:
 * each has one glyph, and where each character stands follows from it and those right beside it,
 * tried with every digit in every place and with each after each. */
static litryn_result ask_marker(asker *a, standing s, const digit_text *t, bool *out)
{
    digit_memory *m = a->memory;
    litryn_marker_text text;
    TRY(marker_text(a, &s, &text, out));
    if (!*out)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < MARKERS; ++i)
    {
        const digit_marker *k = &m->markers[i];
        if (k->made && k->made == t->made && !memcmp(&k->text, &text, sizeof(text)))
        {
            *out = k->free;
            return LITRYN_OK;
        }
    }
    const litryn_typesetting_digits_request *r = a->r;
    const litryn_typesetting_shape_request q = as_set(&s, t->feature);
    litryn_typesetting_digit_glyphs glyphs;
    litryn_vector_clear(&a->pairs);
    TRY(set_marker(&a->set, &q, r->shape, r->shape_user, &text, t, &glyphs, &a->pairs, out));
    litryn_u32 shown[2 * LITRYN_TYPESETTING_DIGITS][LITRYN_MARKER_CHARACTERS];
    const size_t rows = sizeof(shown) / sizeof(*shown);
    for (unsigned k = 0; k < rows; ++k)
    {
        unsigned digit = k;
        for (size_t i = 0; i < text.count; ++i)
        {
            shown[k][i] =
                marker_digit(&text, i) ? ten[digit % LITRYN_TYPESETTING_DIGITS] : text.value[i];
            digit += k < LITRYN_TYPESETTING_DIGITS || !marker_digit(&text, i) ? 0 : 3;
        }
    }
    TRY(*out ? set_characters(&a->zeros, &q, r->shape, r->shape_user, text.value, text.count, out)
             : LITRYN_OK);
    const size_t most = LINE / (text.count + APART);
    for (size_t k = 0; *out && k < rows; k += most)
    {
        const size_t count = rows - k < most ? rows - k : most;
        TRY(markers_stand(a, &q, &text, &glyphs, shown + k, count, out));
        /* A space may change what stands beside it: each by itself says. */
        bool alone = !*out && count > 1;
        for (size_t i = k; alone && i < k + count; ++i)
        {
            TRY(markers_stand(a, &q, &text, &glyphs, shown + i, 1, &alone));
        }
        *out = *out || alone;
    }
    m->markers[m->marker++ % MARKERS] = (digit_marker){.made = t->made, .free = *out, .text = text};
    return LITRYN_OK;
}

static litryn_result ask_run(asker *a, size_t r)
{
    const litryn_label_question *q = a->q;
    litryn_label_run *run = &q->runs[r];
    standing s;
    digit_text made;
    digit_text *t = NULL;
    TRY(stand(a, run, &s));
    TRY(s.apart ? LITRYN_OK : read_before(a, &s));
    TRY(s.apart ? LITRYN_OK : read_after(a, &s));
    TRY(s.apart ? LITRYN_OK : read_digits(a, &s, r, &made, &t));
    if (s.apart)
    {
        litryn_label_digits_hold(&run->own);
        return LITRYN_OK;
    }
    TRY(q->marker && !r ? ask_marker(a, s, t, &a->free) : LITRYN_OK);
    if (a->free)
    {
        return LITRYN_OK; /* No edge of its line moves it: what hangs past one counts for nothing.
                           */
    }
    const litryn_typesetting_shape_request set = as_set(&s, t->feature);
    TRY(t->paired ? LITRYN_OK : set_pairs(a, &set, t));
    run->own = t->own;
    TRY(ask_beside(a, &s, r, t, &run->own));
    /* Another number right beside it, whichever its digits are. */
    const bool after = r && run[-1].at.start + run[-1].at.length == run->at.start;
    const bool before = r + 1 < q->run_count && run->at.start + run->at.length == run[1].at.start;
    for (unsigned d = 0; d < LITRYN_TYPESETTING_DIGITS; ++d)
    {
        run->own.first |= after ? t->own.after[d] : 0;
        run->own.last |= (litryn_u16)(before && t->own.after[d] ? 1u << d : 0u);
    }
    if (q->composition->protrusion)
    {
        litryn_u16 own = LITRYN_LABEL_DIGITS_ALL;
        TRY(a->r->hang(a->r->hang_user, q, s.q.face, &t->glyphs, &own));
        run->own.always |= own;
    }
    return LITRYN_OK;
}

/* The levels and scripts of the question's text, and where its characters start; *read false for
 * one that is no paragraph to them, or a part of one that alone does not say them. */
static litryn_result read_text(asker *a, bool *read)
{
    const litryn_label_question *q = a->q;
    litryn_shape_analysis *t = &a->text;
    const litryn_composition_direction direction = q->composition->direction;
    litryn_vector_clear(&t->codepoints);
    TRY(litryn_shape_read(t, q->bytes, q->length));
    const size_t count = t->codepoints.length;
    const bool plain = direction != LITRYN_COMPOSITION_RTL &&
                       litryn_shape_plain(t->codepoints.data, count, &a->letters);
    *read = plain || !(q->before || q->after);
    if (!*read)
    {
        return LITRYN_OK;
    }
    const litryn_result s =
        plain ? litryn_shape_analyze_plain(t, a->letters)
              : litryn_shape_analyze(t, direction == LITRYN_COMPOSITION_RTL ? LITRYN_TYPESETTING_RTL
                                        : direction == LITRYN_COMPOSITION_LTR
                                            ? LITRYN_TYPESETTING_LTR
                                            : LITRYN_TYPESETTING_AUTO);
    *read = s != LITRYN_ERROR_INVALID_ARGUMENT;
    TRY(*read ? s : LITRYN_OK);
    TRY(litryn_vector_reserve(&a->starts, count + 1));
    size_t *starts = a->starts.data;
    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const unsigned char lead = q->bytes[at];
        starts[i] = at;
        at += lead < 0x80 ? 1u : lead < 0xe0 ? 2u : lead < 0xf0 ? 3u : 4u;
    }
    starts[count] = at;
    return LITRYN_OK;
}

static litryn_result answer(asker *a)
{
    const litryn_label_question *q = a->q;
    const size_t words = (sizeof(digit_memory) + sizeof(litryn_u64) - 1) / sizeof(litryn_u64);
    if (!q->kept->length)
    {
        TRY(litryn_vector_reserve(q->kept, words));
        memset(q->kept->data, 0, words * sizeof(litryn_u64));
        q->kept->length = words;
    }
    a->memory = q->kept->data;
    bool read = q->composition != NULL;
    TRY(read ? read_text(a, &read) : LITRYN_OK);
    for (size_t i = 0; i < q->run_count; ++i)
    {
        q->runs[i].own = (litryn_label_digits){{0}, 0, 0, 0};
        if (!read)
        {
            litryn_label_digits_hold(&q->runs[i].own);
        }
        else if (!a->free) /* All of a marker, as its first number says. */
        {
            TRY(ask_run(a, i));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typesetting_digits_own(const litryn_typesetting_digits_request *r,
                                            const litryn_label_question *q)
{
    asker a = {.r = r, .q = q};
    const size_t glyph = sizeof(litryn_typesetting_shaper_glyph);
    const size_t aligned = _Alignof(litryn_typesetting_shaper_glyph);
    litryn_result s = litryn_shape_analysis_init(&a.text, r->allocator);
    s = s ? s : litryn_vector_init(&a.starts, r->allocator, sizeof(size_t), _Alignof(size_t));
    s = s ? s : litryn_vector_init(&a.script, r->allocator, 1, 1);
    s = s ? s : litryn_vector_init(&a.zeros.wire, r->allocator, glyph, aligned);
    s = s ? s : litryn_vector_init(&a.set.wire, r->allocator, glyph, aligned);
    s = s ? s
          : litryn_vector_init(&a.pairs, r->allocator, sizeof(litryn_typesetting_digit_pair),
                               _Alignof(litryn_typesetting_digit_pair));
    s = s ? s : answer(&a);
    litryn_shape_analysis_destroy(&a.text);
    litryn_vector_destroy(&a.starts);
    litryn_vector_destroy(&a.script);
    litryn_vector_destroy(&a.zeros.wire);
    litryn_vector_destroy(&a.set.wire);
    litryn_vector_destroy(&a.pairs);
    return s;
}
