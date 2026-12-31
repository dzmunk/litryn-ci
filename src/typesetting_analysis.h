#ifndef LITRYN_TYPESETTING_ANALYSIS_H
#define LITRYN_TYPESETTING_ANALYSIS_H
#include "litryn/vector.h"
#include "typesetting.h"

/* What in a text can change how text elsewhere in its paragraph is read, though a letter stands
 * between the two that settles what is beside it (litryn_shape_settles). */
typedef struct litryn_shape_loose
{
    size_t open;        /* The most brackets open at once, or of rows those that no other closes. */
    bool opens, closes; /* A bracket without a partner, which one elsewhere could be. */
    bool far;           /* A character that reaches as far as it likes (LITRYN_SHAPE_FAR), */
} litryn_shape_loose;

/* The embedding level and script of every character of a text, by the Unicode Bidirectional
 * Algorithm and UAX #24, and whether it is a bracket of a pair (BD16): matters of the whole text of
 * its paragraph. A part of a paragraph, from one settling letter to another, takes from the whole
 * what it takes alone, unless something loose in it or beside it reaches past them. */
typedef struct litryn_shape_analysis
{
    litryn_vector codepoints; /* litryn_u32: the text to analyse, a hard break as U+2028. */
    litryn_vector levels;     /* unsigned char, one for each of them. */
    litryn_vector scripts;    /* litryn_typesetting_script, one for each. */
    litryn_vector paired;     /* bool, one for each. */
    litryn_shape_loose loose;
    unsigned char base_level;
} litryn_shape_analysis;

litryn_result litryn_shape_analysis_init(litryn_shape_analysis *, litryn_allocator);
void litryn_shape_analysis_destroy(litryn_shape_analysis *);
/* The code points of a paragraph's text or a part of it, after those read (a->codepoints):
 * LITRYN_ERROR_INVALID_ARGUMENT where it is no well-formed UTF-8. A line feed is a hard break,
 * which ends no paragraph. */
litryn_result litryn_shape_read(litryn_shape_analysis *, const unsigned char *utf8, size_t length);
/* The levels and scripts of the code points. LITRYN_ERROR_INVALID_ARGUMENT where one of them ends a
 * paragraph. */
litryn_result litryn_shape_analyze(litryn_shape_analysis *, litryn_typesetting_direction policy);
/* The levels and scripts of plain code points (litryn_shape_plain), whose letters are `letters`. */
litryn_result litryn_shape_analyze_plain(litryn_shape_analysis *, unsigned char letters);
/* The pairs among the code points, and what is loose in them. */
litryn_result litryn_shape_pair(litryn_shape_analysis *);

/* The bidirectional algorithm pairs no bracket where more than these are open at once (BD16). */
#define LITRYN_SHAPE_OPEN_MOST 63u

/* How far a character reaches in its paragraph's text. */
typedef enum litryn_shape_reach
{
    LITRYN_SHAPE_NEAR,   /* To the settling letters on its two sides. */
    LITRYN_SHAPE_OPENS,  /* A bracket: to its partner. */
    LITRYN_SHAPE_CLOSES, /* Likewise. */
    LITRYN_SHAPE_FAR     /* An embedding, an override, an isolate, the end of a paragraph, or one of
                          * the brackets that the two algorithms pair in different ways. */
} litryn_shape_reach;

/* Of characters from U+0080 on. */
litryn_shape_reach litryn_shape_reach_beyond(litryn_u32 c);

static inline litryn_shape_reach litryn_shape_reach_of(litryn_u32 c)
{
    if (c >= 0x80)
    {
        /* None but the end of a line opens, closes or reaches further before the Tibetan block. */
        return c >= 0xf3a  ? litryn_shape_reach_beyond(c)
               : c == 0x85 ? LITRYN_SHAPE_FAR
                           : LITRYN_SHAPE_NEAR;
    }
    return c == '(' || c == '[' || c == '{'        ? LITRYN_SHAPE_OPENS
           : c == ')' || c == ']' || c == '}'      ? LITRYN_SHAPE_CLOSES
           : c == 0x0d || (c >= 0x1c && c <= 0x1e) ? LITRYN_SHAPE_FAR
                                                   : LITRYN_SHAPE_NEAR;
}

/* Whether a character is a letter with a direction and a script of its own. It settles what is read
 * on each side of it but for the bracket pairs around it: both algorithms read back to it and no
 * further, and nothing after it has a say in what stands before it. A pair around a letter at the
 * paragraph's own level stands at that level too (UAX #9, N0). */
bool litryn_shape_settles(litryn_u32 c);

/* Whether a character leaves how its side joins to the one past it: a mark or format character,
 * which a face passes over between two that it sets as a pair. */
bool litryn_shape_transparent(litryn_u32 c);

/* Whether a character can give itself or its neighbours a level other than zero in a left-to-right
 * paragraph, or end a paragraph: every one of the bidirectional classes R, AL, AN and B and every
 * embedding, override and isolate is among these, with others of their blocks. */
static inline bool litryn_shape_directed(litryn_u32 c)
{
    if (c < 0x590)
    {
        return c == 0x0a || c == 0x0d || (c >= 0x1c && c <= 0x1e) || c == 0x85;
    }
    return c <= 0x8ff ||
           (c >= 0x200f && c <= 0x206f &&
            (c == 0x200f || c >= 0x2066 || (c >= 0x2029 && c <= 0x202e))) ||
           (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfeff) ||
           (c >= 0x10800 && c <= 0x10fff) || (c >= 0x1e800 && c <= 0x1efff);
}

/* Whether text (a hard break as U+2028) needs no analysis: none of its characters is directed, and
 * its letters are of one script. In a left-to-right paragraph of such text alone, or one whose
 * direction follows its text, everything stands at level zero and takes that script. *letters is
 * the script met so far, a number of this module's, zero for none. */
bool litryn_shape_plain(const litryn_u32 *text, size_t count, unsigned char *letters);
#endif
