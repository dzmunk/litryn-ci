#ifndef LITRYN_TYPESETTING_ANALYSIS_H
#define LITRYN_TYPESETTING_ANALYSIS_H
#include "litryn/vector.h"
#include "typesetting.h"

/* The embedding level and script of every character of a paragraph, by the Unicode Bidirectional
 * Algorithm and UAX #24: both are matters of its whole text. */
typedef struct litryn_shape_analysis
{
    litryn_vector codepoints; /* litryn_u32: the text to analyse, a hard break as U+2028. */
    litryn_vector levels;     /* unsigned char, one for each of them. */
    litryn_vector scripts;    /* litryn_typesetting_script, one for each. */
    size_t level_runs, script_runs;
    unsigned char base_level;
} litryn_shape_analysis;

litryn_result litryn_shape_analysis_init(litryn_shape_analysis *, litryn_allocator);
void litryn_shape_analysis_destroy(litryn_shape_analysis *);
/* The code points of a paragraph's text or a part of it: LITRYN_ERROR_INVALID_ARGUMENT where it is
 * no well-formed UTF-8. A line feed is a hard break, which ends no paragraph. */
litryn_result litryn_shape_read(litryn_shape_analysis *, const unsigned char *utf8, size_t length);
/* Analyses the code points. LITRYN_ERROR_INVALID_ARGUMENT where one of them ends a paragraph. */
litryn_result litryn_shape_analyze(litryn_shape_analysis *, litryn_typesetting_direction policy);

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
/* That script; Zyyy for none. */
litryn_typesetting_script litryn_shape_letters_script(unsigned char letters);
/* Whether well-formed UTF-8 has a letter, read up to its first. */
bool litryn_shape_lettered(const unsigned char *utf8, size_t length);
#endif
