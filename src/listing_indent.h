#ifndef LITRYN_LISTING_INDENT_H
#define LITRYN_LISTING_INDENT_H

#include "litryn/source.h"

/* The indentation the lines of a `\\verbatim`'s text [start, start + length) share, which it does
 * not show (LANGUAGE "Code and listings"): *shared bytes, the longest run of spaces and tabs, byte
 * for byte, that begins every line holding anything else, the first of those starting at *first.
 * A line of spaces and tabs alone loses as much of it as it holds. Reads each byte of the text
 * once, and that first line's indentation once more a line, up to where nothing is shared. */
litryn_result litryn_listing_indent(const litryn_source *source, size_t start, size_t length,
                                    size_t *first, size_t *shared);

#endif
