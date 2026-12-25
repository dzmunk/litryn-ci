#ifndef LITRYN_XHTML_H
#define LITRYN_XHTML_H
#include "litryn/vector.h"
#include <stdbool.h>

/* Well-formed XML for the reflowable output (OUTPUT "HTML and EPUB"): text escaped and repaired,
 * and elements a writer opens and closes in order, so whatever a caller writes is well-formed
 * XHTML, also read as HTML (polyglot: explicit end tags, void elements self-closed). */

/* XML 1.0 character data of `length` bytes appended to `out` (a byte vector): `&`, `<`, `>` and
 * `"` as references, a carriage return as `&#xD;`, and each byte sequence that is not UTF-8 and
 * each character XML 1.0 excludes (controls other than tab, line feed and carriage return; U+FFFE
 * and U+FFFF) as U+FFFD. Usable in text and in a double-quoted attribute value alike. `out` is
 * unchanged on failure. */
litryn_result litryn_xml_text(litryn_vector *out, const unsigned char *bytes, size_t length);

typedef struct litryn_xhtml_attribute
{
    const char *name; /* An attribute name, written as it is. */
    const unsigned char *value;
    size_t length; /* SIZE_MAX: `value` is a NUL-ended string. */
} litryn_xhtml_attribute;

/* A writer appending to `out`, which it borrows. A failure is kept: every later call returns it
 * and writes nothing, so a caller may check only at the end. `limit` bounds the output's length
 * (LITRYN_ERROR_LIMIT past it), the storage the caller gives it. */
typedef struct litryn_xhtml_writer
{
    litryn_vector *out;
    litryn_vector open; /* The open elements' names (const char *), outermost first. */
    size_t limit;
    litryn_result status;
} litryn_xhtml_writer;

litryn_result litryn_xhtml_init(litryn_xhtml_writer *, litryn_allocator, litryn_vector *out,
                                size_t limit);
void litryn_xhtml_release(litryn_xhtml_writer *);
/* `<name attributes>`, after a line feed when `block` (between block elements, where the line
 * feed is no text a reader shows). */
litryn_result litryn_xhtml_open(litryn_xhtml_writer *, const char *name,
                                const litryn_xhtml_attribute *, size_t count, bool block);
/* A void element: `<name attributes/>`. */
litryn_result litryn_xhtml_void(litryn_xhtml_writer *, const char *name,
                                const litryn_xhtml_attribute *, size_t count, bool block);
/* Closes the innermost open element; INVALID_ARGUMENT with none open. After a failure it writes
 * nothing but still closes, so closing every open element ends. */
litryn_result litryn_xhtml_close(litryn_xhtml_writer *);
litryn_result litryn_xhtml_text(litryn_xhtml_writer *, const unsigned char *bytes, size_t length);
/* Bytes that are well-formed markup already (a MathML element), written as they are. */
litryn_result litryn_xhtml_markup(litryn_xhtml_writer *, const unsigned char *bytes, size_t length);
/* Literal ASCII markup or text the caller knows to need no escaping. */
litryn_result litryn_xhtml_literal(litryn_xhtml_writer *, const char *text);
size_t litryn_xhtml_depth(const litryn_xhtml_writer *);
/* The kept status, INVALID_ARGUMENT where an element is still open. */
litryn_result litryn_xhtml_finish(litryn_xhtml_writer *);

#endif
