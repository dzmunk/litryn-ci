#ifndef LITRYN_SOURCE_FORM_H
#define LITRYN_SOURCE_FORM_H

/* The form of the source the editor writes (EDITING "Written source"): what a command adds reads as
 * a person writes it, in the file's own line ending, at the indentation of the place it goes to,
 * what a body holds two spaces deeper where it stands on lines of its own. Its lengths are
 * source_length.h's. The bytes already there stay as they are. */

#include "held_text.h"
#include "litryn/allocator.h"
#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include <stdbool.h>
#include <string.h>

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

/* Where the line that holds `at` starts, `from` for one that starts before that. */
litryn_result litryn_form_line_begin(const litryn_source *source, litryn_u64 revision, size_t from,
                                     size_t at, size_t *out);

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

/* From `at`, `step` 1 forward or -1 back but not past `limit`: past the spaces and line endings
 * there to *to, and the line endings among them, counted to two. */
litryn_result litryn_form_blanks(const litryn_source *source, litryn_u64 revision, size_t at,
                                 int step, size_t limit, size_t *to, unsigned *endings);

/* What sets a paragraph at `at` apart from what is written before it (`step` -1) or after it (1),
 * by a blank line, `endings` 2, or on a line of its own, 1, but nothing at its body's brace or the
 * source's edge, appended to `out` and written in place of [*from, *until): the line endings it
 * needs, before the second of the two lines as it stands, or in place of the spaces on the line
 * they share, the second then at that line's indentation. */
litryn_result litryn_form_parting(const litryn_source *source, litryn_u64 revision,
                                  litryn_allocator a, size_t at, int step, unsigned endings,
                                  litryn_vector *out, size_t *from, size_t *until);

/* `record` written in place of [at, until) on a line of its own, appended to `out` from `*lead`: a
 * line ending before it where its line holds something there, at that line's indentation (`deeper`:
 * two spaces more), and one after it where the line goes on, what follows at the same indentation,
 * a closing brace at the line's. */
litryn_result litryn_form_line(const litryn_source *source, litryn_u64 revision, litryn_allocator a,
                               size_t at, size_t until, bool deeper, const char *record,
                               size_t length, litryn_vector *out, size_t *lead);

/* Whether [at, end) stands alone on its line or lines, and if so what leaves with it when it goes,
 * [*from, *until): those lines whole, and one blank line where one stands on both sides, or its
 * body's start or end on the other. */
litryn_result litryn_form_own_line(const litryn_source *source, litryn_u64 revision, size_t at,
                                   size_t end, bool *own, size_t *from, size_t *until);

/* Where a call goes in text: before the byte `at`, or, `own`, on a line of its own there
 * (litryn_form_line, `deeper` as it takes it). */
typedef struct litryn_form_spot
{
    size_t at;
    bool own, deeper;
} litryn_form_spot;

/* Lines that move in or out with what is written round them, or taken from round them: those that
 * start after `from` and before `until`, begin with the `width` spaces and tabs that stand at `was`
 * and hold something. The first `kept` of those stay, and `put` stands for the rest. */
typedef struct litryn_form_lines
{
    size_t from, until;
    size_t was, width, kept;
    const char *put;
    size_t put_length;
} litryn_form_lines;

/* An edit for each line of the `count` parts `lines`, ascending and apart, put in its place among
 * `edits` (litryn_source_edit, ascending): not for a line that starts in a string or a literal
 * group of `authored`, whose every byte is data, nor for one whose indentation an edit there takes
 * already. It walks the document's nodes once. */
litryn_result litryn_form_move_lines(const litryn_source *source, litryn_u64 revision,
                                     const litryn_authored_result *authored, litryn_allocator a,
                                     const litryn_form_lines *lines, size_t count,
                                     litryn_vector *edits);

/* Whether the options written into `list` go `a:b,c:d` rather than `a: b, c: d`: as its own first
 * separator stands, else as `compact` asks. */
bool litryn_form_compact(const litryn_source *source, litryn_u64 revision,
                         litryn_authored_origin list, bool compact);

/* `value` in quotes, with `"`, `\`, a newline and a tab escaped (LANGUAGE §12), appended to `out`
 * whole; INVALID_ARGUMENT for a control character it cannot hold. */
litryn_result litryn_form_string(litryn_spelling *out, const char *value, size_t length);

/* Whether a paragraph scope with this one option is written `\\align(value){…}`: the only one of a
 * \\block's options with a form of its own (LANGUAGE §8). */
static inline bool litryn_form_aligns(const char *option, size_t length)
{
    return length == 5 && !memcmp(option, "align", 5);
}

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

struct litryn_parser_cursor;

/* Past the string, comment, literal group, Content or name at the cursor, which reads code; false
 * where none starts. */
bool litryn_form_pass(struct litryn_parser_cursor *cursor);

/* The options `call` is written with, their parentheses included: empty without any. */
litryn_result litryn_form_list(const litryn_authored_result *authored, litryn_authored_handle call,
                               litryn_authored_origin *list);

#endif
