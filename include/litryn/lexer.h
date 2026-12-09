#ifndef LITRYN_LEXER_H
#define LITRYN_LEXER_H

#include "litryn/change.h"
#include "litryn/source.h"

/* Lexical forms only: no heading, emphasis, call, value, or other parser meaning. */
typedef enum litryn_token_kind
{
    LITRYN_TOKEN_TEXT = 0,
    LITRYN_TOKEN_HORIZONTAL_WHITESPACE,
    LITRYN_TOKEN_NEWLINE,
    LITRYN_TOKEN_IDENTIFIER,
    LITRYN_TOKEN_NUMERIC_CANDIDATE,
    LITRYN_TOKEN_PUNCTUATION,
    LITRYN_TOKEN_STRING_CANDIDATE,
    LITRYN_TOKEN_UNTERMINATED_STRING,
    LITRYN_TOKEN_ESCAPE_CANDIDATE,
    LITRYN_TOKEN_LINE_COMMENT_CANDIDATE
} litryn_token_kind;

/* Target-native C values, not a serialized format or semantic identity.
 * start/length count bytes and match litryn_source's size_t limits (also wasm32).
 * punctuation is the ASCII byte for PUNCTUATION, zero for all other kinds.
 * PUNCTUATION tokens are single-byte delimiters/operators: ()[]{},:.*-% and
 * the backslash before a command identifier. Equals, backticks, dollars, stars
 * after an escape, and other ordinary prose follow their lexical candidate rules;
 * there are no punctuation-run tokens. Numeric/comment candidates may own bytes
 * that would otherwise be punctuation. This ledger does not assign prose meaning.
 * No token stores a source pointer. */
typedef struct litryn_token
{
    litryn_token_kind kind;
    unsigned char punctuation;
    size_t start;
    size_t length;
} litryn_token;

typedef struct litryn_token_stream litryn_token_stream;

/* Creates an unlexed stream: revision/length/count are zero. Allocator context
 * remains borrowed until destruction. On failure, *out_stream is unchanged. */
litryn_result litryn_token_stream_create(litryn_allocator allocator,
                                         litryn_token_stream **out_stream);
void litryn_token_stream_destroy(litryn_token_stream *stream); /* NULL is safe. */

/* Full lex of the supplied source revision through litryn_source_visit, without
 * flattening. Publishes only on success. Invalid arguments, revision mismatch,
 * allocation failure, and overflow preserve all previously published metadata
 * and tokens. Malformed input is represented by tokens, not a failure.
 *
 * On success, positive-length tokens partition [0, source_length) exactly.
 * Empty source produces zero tokens; there is no synthetic EOF token.
 * Unclosed strings/block comments extend to EOF with explicit kinds. An escape
 * candidate is backslash plus one following byte, or length one at EOF.
 *
 * Caller must keep source alive and unchanged for the call. Allocator callbacks
 * must not reenter, modify, or destroy either object. No synchronization exists.
 * Only metadata is retained: the source need not outlive the stream. To read
 * token bytes, the caller must retain the associated source at this revision.
 * Later edits make the stream stale; no update or snapshot retention is implied.
 * Revisions are source-local, so equal revisions from different sources do not
 * establish that a stream belongs to a source. The caller owns that association. */
litryn_result litryn_token_stream_lex(litryn_token_stream *stream, const litryn_source *source,
                                      litryn_u64 expected_revision);

/* Incrementally replace a stream at transition.old_revision using the exact
 * committed R -> R+1 transition and the same source at new_revision. No history
 * is inferred. Ownership/serialization and failure guarantees match full lex.
 * The transition is borrowed only for this call. A failed update leaves the old
 * stream stale but intact; retry or full lex is allowed. Work may extend to EOF. */
litryn_result litryn_token_stream_update(litryn_token_stream *stream, const litryn_source *source,
                                         const litryn_text_transition *transition);

/* NULL returns zero. A successfully lexed empty source has its nonzero revision. */
size_t litryn_token_stream_count(const litryn_token_stream *stream);
size_t litryn_token_stream_source_length(const litryn_token_stream *stream);
litryn_u64 litryn_token_stream_source_revision(const litryn_token_stream *stream);

/* Copies metadata. Invalid stream/index/output leaves *out_token unchanged.
 * The output must be caller-owned storage outside the stream's allocations. */
litryn_result litryn_token_stream_get(const litryn_token_stream *stream, size_t index,
                                      litryn_token *out_token);

/* Borrowed immutable static string, including for unknown kinds. */
const char *litryn_token_kind_name(litryn_token_kind kind);

#endif
