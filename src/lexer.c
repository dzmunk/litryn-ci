#include "litryn/lexer.h"

#include "token_store.h"
#include <string.h>

typedef enum lexer_mode
{
    LEX_IDLE = 0,
    LEX_TEXT,
    LEX_SPACE,
    LEX_CR,
    LEX_IDENTIFIER,
    LEX_NUMBER,
    LEX_DASH,
    LEX_IDENTIFIER_DASH,
    LEX_COMMENT,
    LEX_STRING,
    LEX_ESCAPE
} lexer_mode;

/* One streaming state machine survives every span boundary. No span pointers
 * or lookahead byte buffers are retained; ambiguous prefixes live in mode.
 * Tokens use AoS because kind and range are inspected together. */
typedef struct lexer
{
    litryn_vector tokens;
    size_t position;
    size_t start;
    lexer_mode mode;
    unsigned char punctuation;
    bool after_command;
    bool escaped;
    /* Only horizontal whitespace (or the complete source BOM) since the last
     * line ending. dash_prefix records it for a pending first hyphen. */
    bool line_prefix;
    bool dash_prefix;
    unsigned char bom;
} lexer;

static bool is_digit(unsigned char byte)
{
    return byte >= '0' && byte <= '9';
}

static bool is_identifier_start(unsigned char byte)
{
    return (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z');
}

static bool is_identifier_rest(unsigned char byte)
{
    return is_identifier_start(byte) || is_digit(byte) || byte == '-';
}

static bool is_space(unsigned char byte)
{
    return byte == ' ' || byte == '\t';
}

static bool is_punctuation(unsigned char byte)
{
    switch (byte)
    {
        case '(':
        case ')':
        case '[':
        case ']':
        case '{':
        case '}':
        case ',':
        case ':':
        case '.':
        case '*':
        case '-':
        case '%':
            return true;
        default:
            return false;
    }
}

static bool is_text(unsigned char byte)
{
    return !is_space(byte) && !is_digit(byte) && !is_punctuation(byte) && byte != '\r' &&
           byte != '\n' && byte != '"' && byte != '\\';
}

static litryn_result emit(lexer *state, litryn_token_kind kind)
{
    const litryn_token token = {
        .kind = kind,
        .punctuation = kind == LITRYN_TOKEN_PUNCTUATION ? state->punctuation : 0,
        .start = state->start,
        .length = state->position - state->start,
    };
    state->mode = LEX_IDLE;
    return litryn_vector_append(&state->tokens, &token, 1);
}

/* Begins and consumes one byte. The span callback has checked position growth. */
static litryn_result begin_byte(lexer *state, unsigned char byte)
{
    state->start = state->position;
    ++state->position;
    if (state->after_command && is_identifier_start(byte))
    {
        state->after_command = false;
        state->mode = LEX_IDENTIFIER;
        return LITRYN_OK;
    }
    state->after_command = false;
    if (is_space(byte))
    {
        state->mode = LEX_SPACE;
    }
    else if (byte == '\r')
    {
        state->mode = LEX_CR;
    }
    else if (byte == '\n')
    {
        return emit(state, LITRYN_TOKEN_NEWLINE);
    }
    else if (byte == '"')
    {
        state->mode = LEX_STRING;
        state->escaped = false;
    }
    else if (byte == '\\')
    {
        state->mode = LEX_ESCAPE;
    }
    else if (byte == '-')
    {
        state->punctuation = '-';
        state->dash_prefix = state->line_prefix;
        state->mode = LEX_DASH;
    }
    else if (is_digit(byte))
    {
        state->mode = LEX_NUMBER;
    }
    else if (is_punctuation(byte))
    {
        state->punctuation = byte;
        state->after_command = false;
        return emit(state, LITRYN_TOKEN_PUNCTUATION);
    }
    else
    {
        state->mode = LEX_TEXT;
    }
    return LITRYN_OK;
}

/* Keep the per-byte state step available for inlining in span traversal. The
 * command/escape distinction must not require an extra call for every text byte. */
static inline litryn_result consume_byte(lexer *state, unsigned char byte)
{
    litryn_token_kind completed;
    switch (state->mode)
    {
        case LEX_IDLE:
            return begin_byte(state, byte);
        case LEX_TEXT:
            if (is_text(byte))
            {
                ++state->position;
                return LITRYN_OK;
            }
            completed = LITRYN_TOKEN_TEXT;
            break;
        case LEX_SPACE:
            if (is_space(byte))
            {
                ++state->position;
                return LITRYN_OK;
            }
            completed = LITRYN_TOKEN_HORIZONTAL_WHITESPACE;
            break;
        case LEX_IDENTIFIER:
            if (byte == '-')
            {
                ++state->position;
                state->mode = LEX_IDENTIFIER_DASH;
                return LITRYN_OK;
            }
            if (is_identifier_rest(byte))
            {
                ++state->position;
                return LITRYN_OK;
            }
            completed = LITRYN_TOKEN_IDENTIFIER;
            break;
        case LEX_NUMBER:
            if (is_digit(byte))
            {
                ++state->position;
                return LITRYN_OK;
            }
            completed = LITRYN_TOKEN_NUMERIC_CANDIDATE;
            break;
        case LEX_CR:
            if (byte == '\n')
            {
                ++state->position;
                return emit(state, LITRYN_TOKEN_NEWLINE);
            }
            completed = LITRYN_TOKEN_NEWLINE;
            break;
        case LEX_IDENTIFIER_DASH:
            if (!is_identifier_start(byte) && !is_digit(byte))
            {
                /* A hyphen continues a name only before a letter or digit. A name is never at
                 * a line prefix, so the hyphen is ordinary punctuation. */
                --state->position;
                litryn_result result = emit(state, LITRYN_TOKEN_IDENTIFIER);
                if (result != LITRYN_OK)
                {
                    return result;
                }
                state->start = state->position++;
                state->punctuation = '-';
                result = emit(state, LITRYN_TOKEN_PUNCTUATION);
                return result == LITRYN_OK ? begin_byte(state, byte) : result;
            }
            state->mode = LEX_IDENTIFIER;
            return consume_byte(state, byte);
        case LEX_DASH:
            if (byte == '-' && state->dash_prefix)
            {
                ++state->position;
                state->mode = LEX_COMMENT;
                return LITRYN_OK;
            }
            completed = LITRYN_TOKEN_PUNCTUATION;
            break;
        case LEX_COMMENT:
            if (byte == '\r' || byte == '\n')
            {
                completed = LITRYN_TOKEN_LINE_COMMENT_CANDIDATE;
                break;
            }
            ++state->position;
            return LITRYN_OK;
        case LEX_STRING:
            ++state->position;
            if (state->escaped)
            {
                state->escaped = false;
            }
            else if (byte == '\\')
            {
                state->escaped = true;
            }
            else if (byte == '"')
            {
                return emit(state, LITRYN_TOKEN_STRING_CANDIDATE);
            }
            return LITRYN_OK;
        case LEX_ESCAPE:
            if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z'))
            {
                state->punctuation = '\\';
                state->after_command = true;
                const litryn_result result = emit(state, LITRYN_TOKEN_PUNCTUATION);
                return result == LITRYN_OK ? begin_byte(state, byte) : result;
            }
            ++state->position;
            return emit(state, LITRYN_TOKEN_ESCAPE_CANDIDATE);
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Unreachable for initialized state. */
    }
    /* A boundary finishes the previous token without consuming this byte.
     * begin_byte then consumes it exactly once; there is no retry loop. */
    {
        const litryn_result result = emit(state, completed);
        return result == LITRYN_OK ? begin_byte(state, byte) : result;
    }
}

/* Runs after the byte is consumed, so a token start observes the state of the
 * bytes before it. The BOM preamble counts as a line start only when complete. */
static void track_line(lexer *state, size_t at, unsigned char byte)
{
    if (byte == '\r' || byte == '\n')
    {
        state->line_prefix = true;
    }
    else if (at < 3 && state->bom == at && byte == (unsigned char)"\xef\xbb\xbf"[at])
    {
        state->bom = (unsigned char)(at + 1);
        state->line_prefix = state->bom == 3;
    }
    else if (!is_space(byte))
    {
        state->line_prefix = false;
    }
}

static litryn_result consume_span(void *user, const unsigned char *bytes, size_t length)
{
    lexer *state = user;
    if (length > SIZE_MAX - state->position)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    for (size_t i = 0; i < length; ++i)
    {
        const size_t at = state->position;
        const litryn_result result = consume_byte(state, bytes[i]);
        if (result != LITRYN_OK)
        {
            return result;
        }
        track_line(state, at, bytes[i]);
    }
    return LITRYN_OK;
}

static litryn_result finish(lexer *state)
{
    litryn_token_kind kind;
    switch (state->mode)
    {
        case LEX_IDLE:
            return LITRYN_OK;
        case LEX_TEXT:
            kind = LITRYN_TOKEN_TEXT;
            break;
        case LEX_SPACE:
            kind = LITRYN_TOKEN_HORIZONTAL_WHITESPACE;
            break;
        case LEX_CR:
            kind = LITRYN_TOKEN_NEWLINE;
            break;
        case LEX_IDENTIFIER:
            kind = LITRYN_TOKEN_IDENTIFIER;
            break;
        case LEX_IDENTIFIER_DASH:
        {
            /* A final hyphen continues no name: it is punctuation. */
            --state->position;
            const litryn_result result = emit(state, LITRYN_TOKEN_IDENTIFIER);
            if (result != LITRYN_OK)
            {
                return result;
            }
            state->start = state->position++;
            state->punctuation = '-';
            kind = LITRYN_TOKEN_PUNCTUATION;
            break;
        }
        case LEX_NUMBER:
            kind = LITRYN_TOKEN_NUMERIC_CANDIDATE;
            break;
        case LEX_DASH:
            kind = LITRYN_TOKEN_PUNCTUATION;
            break;
        case LEX_COMMENT:
            kind = LITRYN_TOKEN_LINE_COMMENT_CANDIDATE;
            break;
        case LEX_STRING:
            kind = LITRYN_TOKEN_UNTERMINATED_STRING;
            break;
        case LEX_ESCAPE:
            kind = LITRYN_TOKEN_ESCAPE_CANDIDATE;
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return emit(state, kind);
}

litryn_result litryn_token_stream_create(litryn_allocator allocator,
                                         litryn_token_stream **out_stream)
{
    void *memory = NULL;
    litryn_token_stream *stream;
    litryn_result result;
    if (out_stream == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_allocate(allocator, sizeof(litryn_token_stream), _Alignof(litryn_token_stream),
                             &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    stream = memory;
    *stream = (litryn_token_stream){0};
    stream->allocator = allocator;
    result = litryn_tokens_init(&stream->tokens, allocator);
    if (result != LITRYN_OK)
    {
        litryn_token_stream_destroy(stream);
        return result;
    }
    *out_stream = stream;
    return LITRYN_OK;
}

void litryn_token_stream_destroy(litryn_token_stream *stream)
{
    if (stream != NULL)
    {
        const litryn_allocator allocator = stream->allocator;
        litryn_lexical_update_destroy(stream->latest_update);
        litryn_blocks_destroy(&stream->tokens);
        litryn_deallocate(allocator, stream, sizeof(litryn_token_stream),
                          _Alignof(litryn_token_stream));
    }
}

litryn_result litryn_token_stream_hold(litryn_token_stream *stream, litryn_token_stream **out)
{
    litryn_token_stream *held = NULL;
    litryn_blocks shared = {0};
    litryn_result result = litryn_token_stream_create(stream->allocator, &held);
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_init_shared(&shared, &stream->tokens);
    }
    if (result != LITRYN_OK)
    {
        litryn_blocks_destroy(&shared);
        litryn_token_stream_destroy(held);
        return result;
    }
    litryn_token_stream_exchange(stream, held);
    litryn_blocks_destroy(&stream->tokens);
    *stream = *held;
    stream->tokens = shared;
    stream->latest_update = NULL;
    *out = held;
    return LITRYN_OK;
}

void litryn_token_stream_exchange(litryn_token_stream *a, litryn_token_stream *b)
{
    const litryn_token_stream was = *a;
    *a = *b;
    *b = was;
}

litryn_result litryn_token_stream_lex(litryn_token_stream *stream, const litryn_source *source,
                                      litryn_u64 expected_revision)
{
    lexer staged = {0};
    litryn_blocks_work previous_work = {0};
    size_t length;
    bool published = false;
    litryn_result result;
    if (stream == NULL || source == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (stream->publication == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (litryn_source_revision(source) != expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    length = litryn_source_length(source);
    result = litryn_vector_init(&staged.tokens, stream->allocator, sizeof(litryn_token),
                                _Alignof(litryn_token));
    if (result != LITRYN_OK)
    {
        return result;
    }
    staged.line_prefix = true;
    result = litryn_source_visit(source, expected_revision, 0, length, consume_span, &staged);
    if (result == LITRYN_OK)
    {
        result = finish(&staged);
    }
    if (result == LITRYN_OK)
    {
        litryn_blocks replacement;
        result = litryn_tokens_init(&replacement, stream->allocator);
        for (size_t i = 0; result == LITRYN_OK && i < staged.tokens.length; ++i)
        {
            result = litryn_tokens_append(&replacement, ((litryn_token *)staged.tokens.data)[i]);
        }
        if (result == LITRYN_OK)
        {
            result = litryn_blocks_finish(&replacement);
        }
        if (result == LITRYN_OK)
        {
            const litryn_blocks previous = stream->tokens;
            previous_work = previous.work;
            stream->tokens = replacement;
            replacement = previous;
            stream->source_revision = expected_revision;
            stream->source_length = length;
            ++stream->publication;
            litryn_lexical_update_destroy(stream->latest_update);
            stream->latest_update = NULL;
            stream->stats =
                (litryn_incremental_stats){.bytes = length, .records = staged.tokens.length};
            stream->stats.primary_publication = stream->tokens.work;
            published = true;
        }
        litryn_blocks_destroy(&replacement);
        if (published)
        {
            stream->stats.primary_cleanup =
                litryn_blocks_work_delta(replacement.work, previous_work);
        }
    }
    litryn_vector_destroy(&staged.tokens);
    return result;
}

size_t litryn_token_stream_count(const litryn_token_stream *stream)
{
    return stream == NULL ? 0 : stream->tokens.count;
}

size_t litryn_token_stream_source_length(const litryn_token_stream *stream)
{
    return stream == NULL ? 0 : stream->source_length;
}

litryn_u64 litryn_token_stream_source_revision(const litryn_token_stream *stream)
{
    return stream == NULL ? 0 : stream->source_revision;
}

litryn_result litryn_token_stream_get(const litryn_token_stream *stream, size_t index,
                                      litryn_token *out_token)
{
    if (stream == NULL || out_token == NULL || index >= stream->tokens.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_token = litryn_tokens_get(&stream->tokens, index);
    return LITRYN_OK;
}

typedef struct mapped_change
{
    size_t old_start, old_end, new_start, new_end, restart;
} mapped_change;

typedef struct incremental_lexer
{
    lexer scan;
    const litryn_blocks *old;
    const mapped_change *changes;
    size_t change_count, next_change, changed_end, changed_old_end, suffix, mapping_cursor;
    size_t change_entries, mapping_candidates, merges;
    bool converged;
} incremental_lexer;

static void lexer_token_boundary(const litryn_blocks *tokens, size_t ordinal, size_t *out)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(tokens, ordinal, prefix);
    *out = prefix[0];
}

static litryn_result map_new_fast(incremental_lexer *s, size_t start, size_t length, size_t *out)
{
    size_t old_end = s->mapping_cursor == 0 ? 0 : s->changes[s->mapping_cursor - 1].old_end;
    size_t new_end = s->mapping_cursor == 0 ? 0 : s->changes[s->mapping_cursor - 1].new_end;
    if (length > SIZE_MAX - start)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    while (s->mapping_cursor < s->change_count)
    {
        const mapped_change c = s->changes[s->mapping_cursor];
        ++s->change_entries;
        if (start + length <= c.new_start)
        {
            *out = old_end + (start - new_end);
            return LITRYN_OK;
        }
        if (start >= c.new_end)
        {
            old_end = c.old_end;
            new_end = c.new_end;
            ++s->mapping_cursor;
            continue;
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = old_end + (start - new_end);
    return LITRYN_OK;
}

static litryn_result map_old_fast(const mapped_change *changes, size_t count, size_t *cursor,
                                  size_t start, size_t length, size_t *out, size_t *inspections)
{
    size_t old_end = *cursor == 0 ? 0 : changes[*cursor - 1].old_end;
    size_t new_end = *cursor == 0 ? 0 : changes[*cursor - 1].new_end;
    if (length > SIZE_MAX - start)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    while (*cursor < count)
    {
        const mapped_change c = changes[*cursor];
        ++*inspections;
        if (start + length <= c.old_start)
        {
            *out = new_end + (start - old_end);
            return LITRYN_OK;
        }
        if (start >= c.old_end)
        {
            old_end = c.old_end;
            new_end = c.new_end;
            ++*cursor;
            continue;
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = new_end + (start - old_end);
    return LITRYN_OK;
}

static litryn_result consume_incremental(void *user, const unsigned char *bytes, size_t length)
{
    incremental_lexer *s = user;
    for (size_t i = 0; i < length; ++i)
    {
        litryn_result result;
        if (s->scan.position == SIZE_MAX)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        const size_t at = s->scan.position;
        result = consume_byte(&s->scan, bytes[i]);
        if (result != LITRYN_OK)
        {
            return result;
        }
        track_line(&s->scan, at, bytes[i]);
        while (s->next_change < s->change_count &&
               s->changes[s->next_change].new_start < s->scan.position)
        {
            s->changed_end = s->changes[s->next_change].new_end;
            s->changed_old_end = s->changes[s->next_change].old_end;
            ++s->next_change;
            ++s->merges;
            ++s->change_entries;
        }
        if (s->scan.mode == LEX_IDLE && s->scan.position >= s->changed_end &&
            s->scan.tokens.length != 0)
        {
            const litryn_token a = ((litryn_token *)s->scan.tokens.data)[s->scan.tokens.length - 1];
            size_t mapped;
            ++s->mapping_candidates;
            if (litryn_token_neutral(a) && map_new_fast(s, a.start, a.length, &mapped) == LITRYN_OK)
            {
                const size_t j = litryn_blocks_find(s->old, 0, mapped);
                if (mapped + a.length < s->changed_old_end)
                {
                    continue;
                }
                if (j < s->old->count)
                {
                    const litryn_token b = litryn_tokens_get(s->old, j);
                    if (b.start == mapped && b.kind == a.kind && b.punctuation == a.punctuation &&
                        b.length == a.length)
                    {
                        while (s->next_change < s->change_count &&
                               s->changes[s->next_change].restart < j + 1)
                        {
                            s->changed_end = s->changes[s->next_change].new_end;
                            s->changed_old_end = s->changes[s->next_change].old_end;
                            ++s->next_change;
                            ++s->merges;
                            ++s->change_entries;
                        }
                        if (a.start + a.length < s->changed_end ||
                            mapped + a.length < s->changed_old_end)
                        {
                            continue;
                        }
                        if (s->next_change < s->change_count &&
                            s->changes[s->next_change].new_start < s->scan.position)
                        {
                            continue;
                        }
                        s->suffix = j + 1;
                        s->converged = true;
                        return LITRYN_ERROR_LIMIT; /* Private visit stop, not an API failure. */
                    }
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Unchanged tokens before a restart determine its line state: only horizontal
 * whitespace back to a newline, one after a backslash too, the source start or the complete BOM. */
static litryn_result restart_line_prefix(const litryn_blocks *tokens, const litryn_source *source,
                                         litryn_u64 revision, size_t first, lexer *scan)
{
    size_t end = scan->position; /* Of the token before, whose bytes stand as they did. */
    scan->line_prefix = true;
    scan->bom = 3;
    while (first != 0)
    {
        const litryn_token previous = litryn_tokens_get(tokens, --first);
        if (previous.kind == LITRYN_TOKEN_HORIZONTAL_WHITESPACE)
        {
            end -= previous.length;
            continue;
        }
        if (previous.kind == LITRYN_TOKEN_NEWLINE)
        {
            return LITRYN_OK;
        }
        scan->line_prefix = false;
        if (previous.kind == LITRYN_TOKEN_ESCAPE_CANDIDATE)
        {
            unsigned char escaped = 0;
            const litryn_result result = litryn_source_copy(source, revision, end - 1, 1, &escaped);
            scan->line_prefix = escaped == '\n' || escaped == '\r';
            return result;
        }
        unsigned char bom[3] = {0};
        if (first == 0 && previous.kind == LITRYN_TOKEN_TEXT && previous.length == 3)
        {
            const litryn_result result = litryn_source_copy(source, revision, 0, 3, bom);
            if (result != LITRYN_OK)
            {
                return result;
            }
            scan->line_prefix = bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf;
        }
        return LITRYN_OK;
    }
    scan->bom = 0;
    return LITRYN_OK;
}

static bool lexical_update_size(size_t count, size_t *out)
{
    size_t size = sizeof(litryn_lexical_update);
    if (count > (SIZE_MAX - size) / sizeof(litryn_text_change))
    {
        return false;
    }
    size += count * sizeof(litryn_text_change);
    if (count > (SIZE_MAX - size) / sizeof(litryn_lexical_region))
    {
        return false;
    }
    *out = size + count * sizeof(litryn_lexical_region);
    return true;
}

static litryn_result stage_lexical_update(litryn_token_stream *stream,
                                          const litryn_text_transition *transition,
                                          litryn_lexical_update **out)
{
    litryn_lexical_update *update = NULL;
    size_t size;
    litryn_result result;
    if (!lexical_update_size(transition->count, &size))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    result =
        litryn_allocate(stream->allocator, size, _Alignof(litryn_lexical_update), (void **)&update);
    if (result != LITRYN_OK)
    {
        return result;
    }
    *update = (litryn_lexical_update){0};
    update->allocator = stream->allocator;
    update->stream_identity = stream;
    update->old_publication = stream->publication;
    update->new_publication = stream->publication + 1;
    update->transition = *transition;
    update->region_capacity = transition->count;
    update->allocation_size = size;
    memcpy(update->changes, transition->changes, transition->count * sizeof(litryn_text_change));
    update->transition.changes = update->changes;
    *out = update;
    return LITRYN_OK;
}

litryn_result litryn_token_stream_update(litryn_token_stream *stream, const litryn_source *source,
                                         const litryn_text_transition *t)
{
    incremental_lexer s = {0};
    litryn_blocks replacement = {0};
    litryn_vector changes = {0};
    litryn_lexical_update *update = NULL;
    litryn_blocks_work previous_work = {0};
    litryn_result result = litryn_text_transition_validate(t);
    size_t change_index = 0;
    size_t old_cursor = 0;
    size_t old_map_cursor = 0;
    size_t scanned = 0;
    size_t records = 0;
    size_t reused = 0;
    size_t reused_views = 0;
    size_t old_end = 0;
    size_t new_end = 0;
    bool published = false;
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (stream == NULL || source == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (stream->publication == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (stream->source_revision != t->old_revision ||
        litryn_source_revision(source) != t->new_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (stream->source_length != t->old_length || litryn_source_length(source) != t->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_vector_init(&changes, stream->allocator, sizeof(mapped_change),
                                _Alignof(mapped_change));
    for (size_t i = 0; result == LITRYN_OK && i < t->count; ++i)
    {
        const litryn_text_change c = t->changes[i];
        const size_t gap = c.old_start - old_end;
        mapped_change mapped;
        mapped.old_start = c.old_start;
        mapped.old_end = c.old_start + c.old_length;
        mapped.new_start = new_end + gap;
        mapped.new_end = mapped.new_start + c.new_length;
        mapped.restart = litryn_tokens_restart(&stream->tokens, c.old_start);
        result = litryn_vector_append(&changes, &mapped, 1);
        old_end = mapped.old_end;
        new_end = mapped.new_end;
    }
    if (result == LITRYN_OK)
    {
        result = stage_lexical_update(stream, t, &update);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&s.scan.tokens, stream->allocator, sizeof(litryn_token),
                                    _Alignof(litryn_token));
    }
    if (result != LITRYN_OK)
    {
        litryn_lexical_update_destroy(update);
        litryn_vector_destroy(&changes);
        return result;
    }
    result = litryn_tokens_init(&replacement, stream->allocator);
    if (result == LITRYN_OK)
    {
        litryn_blocks_test_fail_retain(&replacement, stream->test_retain_failure);
    }
    while (result == LITRYN_OK && change_index < t->count)
    {
        const mapped_change *mapped = changes.data;
        const size_t first = mapped[change_index].restart;
        size_t start = 0;
        size_t region_new_first;
        litryn_vector tokens = s.scan.tokens;
        if (first < old_cursor)
        {
            result = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        result = litryn_blocks_share(&replacement, &stream->tokens, old_cursor, first - old_cursor);
        if (result != LITRYN_OK)
        {
            break;
        }
        reused += first - old_cursor;
        reused_views += litryn_blocks_range_views(&stream->tokens, old_cursor, first - old_cursor);
        if (first != 0)
        {
            const litryn_token token = litryn_tokens_get(&stream->tokens, first);
            result = map_old_fast(mapped, t->count, &old_map_cursor, token.start, token.length,
                                  &start, &s.change_entries);
            if (result != LITRYN_OK)
            {
                break;
            }
        }
        else
        {
            start = 0;
        }
        s.scan = (lexer){.tokens = tokens, .position = start, .start = start};
        s.scan.tokens.length = 0;
        if (first != 0)
        {
            const litryn_token previous = litryn_tokens_get(&stream->tokens, first - 1);
            s.scan.after_command =
                previous.kind == LITRYN_TOKEN_PUNCTUATION && previous.punctuation == '\\';
        }
        result = restart_line_prefix(&stream->tokens, source, t->new_revision, first, &s.scan);
        if (result != LITRYN_OK)
        {
            break;
        }
        s.old = &stream->tokens;
        s.changes = mapped;
        s.change_count = t->count;
        s.next_change = change_index + 1;
        s.changed_end = mapped[change_index].new_end;
        s.changed_old_end = mapped[change_index].old_end;
        s.suffix = stream->tokens.count;
        s.mapping_cursor = change_index;
        s.converged = false;
        region_new_first = replacement.count;
        result = litryn_source_visit(source, t->new_revision, start, t->new_length - start,
                                     consume_incremental, &s);
        if (s.converged && result == LITRYN_ERROR_LIMIT)
        {
            result = LITRYN_OK;
        }
        if (result == LITRYN_OK && !s.converged)
        {
            result = finish(&s.scan);
            s.next_change = t->count;
            s.suffix = stream->tokens.count;
        }
        for (size_t i = 0; result == LITRYN_OK && i < s.scan.tokens.length; ++i)
        {
            result = litryn_tokens_append(&replacement, ((litryn_token *)s.scan.tokens.data)[i]);
        }
        if (result == LITRYN_OK)
        {
            litryn_lexical_region *region =
                &litryn_lexical_update_regions(update)[update->region_count++];
            size_t old_start;
            size_t old_finish;
            lexer_token_boundary(&stream->tokens, first, &old_start);
            lexer_token_boundary(&stream->tokens, s.suffix, &old_finish);
            *region = (litryn_lexical_region){
                .old_first = first,
                .old_end = s.suffix,
                .new_first = region_new_first,
                .new_end = replacement.count,
                .old_start = old_start,
                .old_length = old_finish - old_start,
                .new_start = start,
                .new_length = s.scan.position - start,
                .change_first = change_index,
                .change_count = s.next_change - change_index,
            };
            scanned += s.scan.position - start;
            records += s.scan.tokens.length;
            old_cursor = s.suffix;
            change_index = s.next_change;
        }
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_share(&replacement, &stream->tokens, old_cursor,
                                     stream->tokens.count - old_cursor);
        reused += stream->tokens.count - old_cursor;
        reused_views += litryn_blocks_range_views(&stream->tokens, old_cursor,
                                                  stream->tokens.count - old_cursor);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_finish(&replacement);
    }
    if (result == LITRYN_OK)
    {
        const litryn_blocks previous = stream->tokens;
        litryn_lexical_update *previous_update = stream->latest_update;
        previous_work = previous.work;
        stream->tokens = replacement;
        replacement = previous;
        stream->source_length = t->new_length;
        stream->source_revision = t->new_revision;
        ++stream->publication;
        stream->latest_update = update;
        stream->test_retain_failure = 0;
        update = previous_update;
        stream->stats =
            (litryn_incremental_stats){.bytes = scanned,
                                       .records = records,
                                       .reused_records = reused,
                                       .reused_views = reused_views,
                                       .change_entries = t->count + s.change_entries,
                                       .mapping_candidates = s.mapping_candidates,
                                       .lexical_regions = stream->latest_update->region_count,
                                       .lexical_merges = s.merges};
        stream->stats.primary_publication = stream->tokens.work;
        published = true;
    }
    litryn_blocks_destroy(&replacement);
    if (published)
    {
        stream->stats.primary_cleanup = litryn_blocks_work_delta(replacement.work, previous_work);
    }
    litryn_lexical_update_destroy(update);
    litryn_vector_destroy(&s.scan.tokens);
    litryn_vector_destroy(&changes);
    return result;
}

const char *litryn_token_kind_name(litryn_token_kind kind)
{
    switch (kind)
    {
        case LITRYN_TOKEN_TEXT:
            return "TEXT";
        case LITRYN_TOKEN_HORIZONTAL_WHITESPACE:
            return "HORIZONTAL_WHITESPACE";
        case LITRYN_TOKEN_NEWLINE:
            return "NEWLINE";
        case LITRYN_TOKEN_IDENTIFIER:
            return "IDENTIFIER";
        case LITRYN_TOKEN_NUMERIC_CANDIDATE:
            return "NUMERIC_CANDIDATE";
        case LITRYN_TOKEN_PUNCTUATION:
            return "PUNCTUATION";
        case LITRYN_TOKEN_STRING_CANDIDATE:
            return "STRING_CANDIDATE";
        case LITRYN_TOKEN_UNTERMINATED_STRING:
            return "UNTERMINATED_STRING";
        case LITRYN_TOKEN_ESCAPE_CANDIDATE:
            return "ESCAPE_CANDIDATE";
        case LITRYN_TOKEN_LINE_COMMENT_CANDIDATE:
            return "LINE_COMMENT_CANDIDATE";
        default:
            return "UNKNOWN_TOKEN_KIND";
    }
}
