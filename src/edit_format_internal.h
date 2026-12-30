#ifndef LITRYN_EDIT_FORMAT_INTERNAL_H
#define LITRYN_EDIT_FORMAT_INTERNAL_H

#include "edit_format.h"

/* The commands round selected text as its changes leave them, shared by what changes them
 * (edit_format.c) and what writes them (edit_format_write.c). A command a piece stands in is never
 * altered: a changed one is another command in its place. */

/* An option a command writes, its bytes in litryn_format_text.bytes. */
typedef struct litryn_format_option
{
    size_t name, name_length;
    size_t value, value_length;
    bool subject; /* Written first without its name: a \\format's or \\block's style. */
} litryn_format_option;

typedef struct litryn_format_command
{
    size_t scope; /* The one written in the source it stands for, or LITRYN_FORMAT_NONE. */
    litryn_format_kind kind;
    size_t options, option_count; /* Its options, in litryn_format_text.options. */
    bool written;                 /* Its opening is that command's own bytes. */
    bool locked;                  /* Its options do not read: it stays as it is. */
    bool restyled;                /* Its style is not the one the facts of its scope are of. */
    bool reached;                 /* A link the present change is of. */
    size_t change; /* The change that took its property from it or gave it, or zero. */
    /* Of the pieces in it now: those the present change could be of, with those in trouble; the
     * selected ones among them; the trouble in the selection; and where they all lie. */
    size_t solid, picked, troubled, first, last;
} litryn_format_command;

static inline litryn_format_scope *litryn_format_scope_at(const litryn_format_text *t, size_t at)
{
    return (litryn_format_scope *)t->scopes.data + at;
}

static inline litryn_format_piece *litryn_format_piece_at(const litryn_format_text *t, size_t at)
{
    return (litryn_format_piece *)t->pieces.data + at;
}

static inline litryn_format_command *litryn_format_command_at(const litryn_format_text *t,
                                                              size_t at)
{
    return (litryn_format_command *)t->commands.data + at;
}

static inline litryn_format_option *litryn_format_option_at(const litryn_format_text *t, size_t at)
{
    return (litryn_format_option *)t->options.data + at;
}

static inline const unsigned char *litryn_format_bytes_at(const litryn_format_text *t, size_t at)
{
    return (const unsigned char *)t->bytes.data + at;
}

/* The commands round piece `at`, outermost first. */
static inline const size_t *litryn_format_path_at(const litryn_format_text *t, size_t at)
{
    return (const size_t *)t->paths.data + litryn_format_piece_at(t, at)->path;
}

/* Whether a command stands between paragraphs, not in a line. */
static inline bool litryn_format_command_blocks(const litryn_format_text *t,
                                                const litryn_format_command *c)
{
    return c->scope == LITRYN_FORMAT_NONE ? c->kind == LITRYN_FORMAT_BLOCK
                                          : litryn_format_scope_at(t, c->scope)->block;
}

/* Where the comment that starts at a byte of the source ends, that byte itself for none. */
litryn_result litryn_format_comment_end(const litryn_format_text *text, size_t at, size_t *end);

/* Whether a comment stands in the source's opening of a command, among its options. */
litryn_result litryn_format_opening_comment(const litryn_format_text *text, size_t scope,
                                            bool *out);

/* The innermost command that holds both, or LITRYN_FORMAT_NONE; either may be that. */
size_t litryn_format_scopes_common(const litryn_format_text *text, size_t a, size_t b);

#endif
