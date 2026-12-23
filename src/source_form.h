#ifndef LITRYN_SOURCE_FORM_H
#define LITRYN_SOURCE_FORM_H

/* The form of the source the editor writes (EDITING "Written source"): what a command adds reads as
 * a person writes it, in the file's own line ending, at the indentation of the place it goes to,
 * what a body holds two spaces deeper where it stands on lines of its own, and the lengths of one
 * construct in one unit. The bytes already there stay as they are. */

#include "litryn/allocator.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include <stdbool.h>

/* The file's line ending: that of its first line, "\n" in a file of one line. */
const char *litryn_form_line_ending(const litryn_source *source, litryn_u64 revision);

/* The spaces and tabs before `at` on its line, however many: *blank when nothing else precedes it
 * there. */
litryn_result litryn_form_indent_width(const litryn_source *source, litryn_u64 revision, size_t at,
                                       size_t *width, bool *blank);

/* Those bytes, measured first and held whole in `a`: the indent, then two spaces more for a child
 * line, then NUL (width + 3 bytes, released by litryn_form_indent_release). The indent alone is
 * its first `width` bytes. */
litryn_result litryn_form_indent(const litryn_source *source, litryn_u64 revision,
                                 litryn_allocator a, size_t at, char **indent, size_t *width,
                                 bool *blank);

/* The same of the line holding `at`, whatever stands before it there. */
litryn_result litryn_form_line_indent(const litryn_source *source, litryn_u64 revision,
                                      litryn_allocator a, size_t at, char **indent, size_t *width,
                                      bool *blank);

void litryn_form_indent_release(litryn_allocator a, char *indent, size_t width);

litryn_result litryn_form_put(litryn_vector *out, const char *bytes, size_t length);

/* One insertion making `record` the last child of an ordered body, appended to `out`: on its own
 * line above a closing brace on its own line, between empty braces, directly before the brace of a
 * body written on one line, or in new braces after a declaration that has none. A `fresh` record
 * is generated here and takes the body's indentation on its continuation lines; a moved one keeps
 * its own bytes, so only the insertion point is shaped. Indentation of any width is copied whole.
 */
litryn_result litryn_form_body_insertion(const litryn_source *source, litryn_u64 revision,
                                         litryn_allocator a, litryn_authored_origin declaration,
                                         litryn_authored_origin body, const char *record,
                                         size_t length, bool fresh, litryn_vector *out,
                                         size_t *start);

/* The place on a line of its own for text written into a body that holds none there: `at` stands
 * among the spaces and line endings [from, to) after its `{` or what it holds, and *out is the end
 * of the first line there holding nothing, else the start of the line of what follows, else `to`.
 * *lines says whether a line ends among them. */
litryn_result litryn_form_vacant_line(const litryn_source *source, litryn_u64 revision, size_t from,
                                      size_t to, size_t *out, bool *lines);

/* `record` written at `at` on a line of its own, appended to `out` from `*lead`: a
 * line ending before it where its line holds something there, at that line's indentation (`deeper`:
 * two spaces more), and one after it where the line goes on, what follows at the same indentation,
 * a closing brace at the line's. */
litryn_result litryn_form_line(const litryn_source *source, litryn_u64 revision, litryn_allocator a,
                               size_t at, bool deeper, const char *record, size_t length,
                               litryn_vector *out, size_t *lead);

/* Whether the options written into `list` go `a:b,c:d` rather than `a: b, c: d`: as its own first
 * separator stands, else as `compact` asks. */
bool litryn_form_compact(const litryn_source *source, litryn_u64 revision,
                         litryn_authored_origin list, bool compact);

static inline const char *litryn_form_comma(bool compact)
{
    return compact ? "," : ", ";
}

static inline const char *litryn_form_colon(bool compact)
{
    return compact ? ":" : ": ";
}

enum
{
    LITRYN_FORM_AFTER_SIZE = 48
};

/* Where a new option goes in a call's list, and what is written around it. */
typedef struct litryn_form_place
{
    size_t start;
    const char *before;
    char after[LITRYN_FORM_AFTER_SIZE];
} litryn_form_place;

/* The place of a new option in `list`, the whole `(...)`, at `at` past its `(` or a subject's
 * comma: before the option written there, on a line of its own when that one starts its line (its
 * indentation up to the room in `after`), alone in an empty list, or in a list of its own where the
 * call has none (`\\dot`, `\\path{...}`), whose origin is then empty and stands after its name. */
litryn_form_place litryn_form_option(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin list, size_t at, bool compact);

/* Options the editor spelled, `length` bytes of `a: b, c: (d: e)`, made `a:b,c:(d:e)` in place for
 * a list written so; text in quotes, braces and literal groups keeps its bytes. The new length. */
size_t litryn_form_tight(char *options, size_t length);

/* n/d inches in `unit` (LITRYN_PUBLISHING_UNIT_*, not DERIVED) as a decimal of at most `places`
 * digits after the point (`14pt`, `5.5mm`); -2 when it is no such decimal or past the range. */
int litryn_form_decimal(char *out, size_t size, const char *prefix, const char *sign,
                        unsigned long long n, unsigned long long d, unsigned unit, unsigned places);

/* A length the editor writes (LANGUAGE §4): in the unit the person typed (`unit`) when the value
 * is a decimal in it; otherwise, as for a length the editor derives, in points when it is a whole
 * or decimal number of them (`36pt`, `10.5pt`), else in millimetres when a decimal of them (a
 * value made from metric lengths: `5.5mm`), else in inches when a decimal (`0.123in`), else as the
 * exact quotient (`1in / 7`). No value is rounded for presentation. */
int litryn_form_length_in(char *out, size_t size, const char *prefix, bool negative,
                          unsigned long long numerator, unsigned long long denominator,
                          unsigned unit);

/* A length the editor derives (litryn_form_length_in with no unit typed). */
int litryn_form_length(char *out, size_t size, const char *prefix, bool negative,
                       unsigned long long numerator, unsigned long long denominator);

#endif
