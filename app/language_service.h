#ifndef LITRYN_LANGUAGE_SERVICE_H
#define LITRYN_LANGUAGE_SERVICE_H
#include "json.h"
#include "language_names.h"
#include "line_index.h"
#include "litryn/authored.h"
#include "litryn/syntax.h"
#include "source_projection.h"

/* The language service: a request of the Language Server Protocol 3.17 about one text, answered
 * from what is read of it already. It keeps nothing, reads no file and runs nothing, so one code
 * serves `litryn lsp` and whoever else holds a text. */

/* What a client can read of an answer. */
typedef struct litryn_language_client
{
    bool nested;    /* A symbol within a symbol, */
    bool replaces;  /* an edit that says apart what it inserts before and what it replaces, */
    bool described; /* a few words beside the label of what is offered, */
    bool linked;    /* a declaration as well as the name in it, */
    /* and Markdown in what is said of an offer, of a call being written and of a name. */
    bool marked_offer, marked_call, marked_name;
} litryn_language_client;

/* One of the texts a document is made of. Borrowed for the call. */
typedef struct litryn_language_text
{
    const char *uri; /* As the client names it. */
    const litryn_source *source;
    const litryn_syntax_tree *syntax;       /* NULL as `source` is when it is not at hand. */
    const litryn_authored_result *authored; /* The text's alone, */
    litryn_source_id source_id;             /* and what it was lowered under. */
    const litryn_line_index *lines;         /* NULL: they are found where they are needed. */
} litryn_language_text;

/* What whoever holds a text is asked for by an answer that needs more than the text. */
typedef struct litryn_language_host
{
    void *user;
    /* What the text's document declares; *out stays NULL when there is none. NULL: the text is of
     * no document. */
    litryn_result (*names)(void *user, const litryn_language_scope **out);
    /* The names in `folder`, a path from the document's own folder that ends in "/", "" for that,
     * onto `out`, a vector of bytes, each ended by a NUL, a folder's with "/" at its end. NULL: it
     * has no folder. */
    litryn_result (*list)(void *user, const char *folder, litryn_vector *out);
    /* The text at `path`, as the document names it, or for "" the one that is read first for what
     * the names in this text are: the document's main file, or a library itself. NULL: no text is
     * at hand but this one, whose names are not looked up. */
    litryn_result (*text)(void *user, const char *path, litryn_language_text *out);
    /* The document as it was read, `*of` the one of its texts that a change planned on it is of;
     * *out stays NULL when there is none. NULL: the text is of no document. */
    litryn_result (*graph)(void *user, litryn_language_text *of, const litryn_publishing **out);
} litryn_language_host;

/* A text, all at its one revision. Borrowed for the call. */
typedef struct litryn_language_view
{
    litryn_allocator allocator; /* For what an answer is made with. */
    const char *uri;            /* As the client names it. */
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored; /* The text's alone, kept by litryn_authored_update. */
    litryn_source_id source_id;             /* What it was lowered under. */
    /* Places as the client writes them: a line of the source and a character in it, counted in
     * `unit`; or, where its text is a projection of the source and `lines` is NULL, a character of
     * that, counted from its start, on line 0. */
    const litryn_line_index *lines;
    litryn_line_unit unit;
    const litryn_source_projection *projection;
    litryn_language_client client;
    litryn_language_host host;
    const litryn_language_scope *names; /* The host's, once an answer asked for them. */
} litryn_language_view;

/* Writes the result of one method for its `params` (LITRYN_JSON_NONE without any). */
typedef litryn_result (*litryn_language_answer)(const litryn_language_view *, const litryn_json *,
                                                size_t params, litryn_json_writer *);
/* What answers `method`, or NULL for one the service has not. */
litryn_language_answer litryn_language_method(const char *method);

/* Plain text from the same signatures and option rows as hover, without requiring a caret or
 * opening a document. Returns false for an unknown name or option. */
bool litryn_language_lookup(litryn_json_writer *, const char *name, const char *option);
/* Whether this source supplies a title, a document's or one printed in its text. */
litryn_result litryn_language_titled(const litryn_language_view *, bool *has_title);
/* The same outline as documentSymbol, with source byte ranges [start, end) for a reader of
 * source bytes. Also reports whether this source supplies a title. No file names or other
 * documents. */
litryn_result litryn_language_sections(const litryn_language_view *, litryn_json_writer *,
                                       bool *has_title);

/* The bytes [start, end) as a protocol range. */
litryn_result litryn_language_put_range(const litryn_language_view *, litryn_json_writer *,
                                        size_t start, size_t end);
/* A protocol position; false for any other value. */
bool litryn_language_read_place(const litryn_json *, size_t value, litryn_line_place *out);
/* The byte of a protocol position. */
litryn_result litryn_language_position(const litryn_language_view *, const litryn_json *,
                                       size_t value, size_t *at);

litryn_result litryn_language_symbols(const litryn_language_view *, const litryn_json *,
                                      size_t params, litryn_json_writer *);
/* An answer in lines: refused where the client's text has none. */
litryn_result litryn_language_folds(const litryn_language_view *, const litryn_json *,
                                    size_t params, litryn_json_writer *);
litryn_result litryn_language_complete(const litryn_language_view *, const litryn_json *,
                                       size_t params, litryn_json_writer *);
litryn_result litryn_language_call_help(const litryn_language_view *, const litryn_json *,
                                        size_t params, litryn_json_writer *);
litryn_result litryn_language_hover(const litryn_language_view *, const litryn_json *,
                                    size_t params, litryn_json_writer *);
litryn_result litryn_language_define(const litryn_language_view *, const litryn_json *,
                                     size_t params, litryn_json_writer *);
/* What mends the problems of the request, those of this server among them. */
litryn_result litryn_language_fixes(const litryn_language_view *, const litryn_json *,
                                    size_t params, litryn_json_writer *);
#endif
