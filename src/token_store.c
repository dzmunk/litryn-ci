#include "token_store.h"
#include <string.h>

typedef struct token_record
{
    size_t length;
    litryn_token_kind kind;
    unsigned char punctuation;
} token_record;

static litryn_block_metric measure_token(const void *entry)
{
    const token_record *t = entry;
    const litryn_block_metric m = {
        .sum = {t->length, 1, 0},
        .minimum = SIZE_MAX,
    };
    return m;
}

litryn_result litryn_tokens_init(litryn_blocks *s, litryn_allocator a)
{
    return litryn_blocks_init(s, a, sizeof(token_record), measure_token);
}

litryn_token litryn_tokens_get(const litryn_blocks *s, size_t index)
{
    const token_record *r = litryn_blocks_get(s, index);
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(s, index, prefix);
    return (litryn_token){
        .kind = r->kind,
        .punctuation = r->punctuation,
        .start = prefix[0],
        .length = r->length,
    };
}

litryn_result litryn_tokens_append(litryn_blocks *s, litryn_token t)
{
    const token_record r = {
        .length = t.length,
        .kind = t.kind,
        .punctuation = t.punctuation,
    };
    return litryn_blocks_append(s, &r);
}

size_t litryn_tokens_restart(const litryn_blocks *s, size_t start)
{
    size_t index = litryn_blocks_find(s, 0, start);
    if (index != 0)
    {
        --index;
    }
    /* A hyphen ending a command name is punctuation until a letter or digit follows it: an edit
     * after it may join it to the name, so lexing restarts at the name. */
    if (index != 0 && index < s->count)
    {
        const litryn_token dash = litryn_tokens_get(s, index);
        const litryn_token name = litryn_tokens_get(s, index - 1);
        if (dash.kind == LITRYN_TOKEN_PUNCTUATION && dash.punctuation == '-' &&
            name.kind == LITRYN_TOKEN_IDENTIFIER && name.start + name.length == dash.start)
        {
            --index;
        }
    }
    return index;
}

bool litryn_token_neutral(litryn_token t)
{
    return t.kind == LITRYN_TOKEN_NEWLINE || t.kind == LITRYN_TOKEN_STRING_CANDIDATE ||
           (t.kind == LITRYN_TOKEN_ESCAPE_CANDIDATE && t.length == 2) ||
           (t.kind == LITRYN_TOKEN_PUNCTUATION && t.punctuation != '*' && t.punctuation != '-' &&
            t.punctuation != '=' && t.punctuation != '`' && t.punctuation != '$');
}

static bool transition_equal(const litryn_text_transition *a, const litryn_text_transition *b)
{
    return a != NULL && b != NULL && a->old_revision == b->old_revision &&
           a->new_revision == b->new_revision && a->old_length == b->old_length &&
           a->new_length == b->new_length && a->count == b->count &&
           memcmp(a->changes, b->changes, a->count * sizeof(*a->changes)) == 0;
}

static bool update_allocation_size(size_t changes, size_t regions, size_t *out)
{
    size_t size = sizeof(litryn_lexical_update);
    if (changes > (SIZE_MAX - size) / sizeof(litryn_text_change))
    {
        return false;
    }
    size += changes * sizeof(litryn_text_change);
    if (regions > (SIZE_MAX - size) / sizeof(litryn_lexical_region))
    {
        return false;
    }
    *out = size + regions * sizeof(litryn_lexical_region);
    return true;
}

void litryn_lexical_update_destroy(litryn_lexical_update *update)
{
    if (update != NULL)
    {
        litryn_deallocate(update->allocator, update, update->allocation_size,
                          _Alignof(litryn_lexical_update));
    }
}

static bool token_boundary(const litryn_blocks *tokens, size_t ordinal, size_t *out)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    if (tokens == NULL || out == NULL || ordinal > tokens->count)
    {
        return false;
    }
    litryn_blocks_prefix(tokens, ordinal, prefix);
    *out = prefix[0];
    return true;
}

/* An update as it says: from `old_tokens` to what the stream holds, by `transition`. */
static litryn_result update_check(const litryn_lexical_update *u, const litryn_token_stream *stream,
                                  const litryn_blocks *old_tokens,
                                  const litryn_text_transition *transition)
{
    size_t old_token = 0;
    size_t new_token = 0;
    size_t old_byte = 0;
    size_t new_byte = 0;
    size_t change = 0;
    size_t allocation_size = 0;
    if (u == NULL || stream == NULL || old_tokens == NULL || transition == NULL ||
        u->stream_identity != stream || u->new_publication != stream->publication ||
        u->old_publication == UINT64_MAX || u->new_publication != u->old_publication + 1 ||
        u->region_count == 0 || u->region_count > u->region_capacity ||
        u->region_capacity != u->transition.count ||
        !update_allocation_size(u->transition.count, u->region_capacity, &allocation_size) ||
        u->allocation_size != allocation_size || !transition_equal(&u->transition, transition) ||
        stream->source_revision != transition->new_revision ||
        stream->source_length != transition->new_length ||
        old_tokens->total[0] != transition->old_length ||
        stream->tokens.total[0] != transition->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < u->region_count; ++i)
    {
        const litryn_lexical_region r = litryn_lexical_update_regions_const(u)[i];
        size_t a;
        size_t b;
        size_t c;
        size_t d;
        if (r.change_count == 0 || r.change_first != change ||
            r.change_count > transition->count - change || r.old_first < old_token ||
            r.new_first < new_token || r.old_end < r.old_first || r.new_end < r.new_first ||
            r.old_end > old_tokens->count || r.new_end > stream->tokens.count ||
            r.old_first - old_token != r.new_first - new_token ||
            !token_boundary(old_tokens, r.old_first, &a) ||
            !token_boundary(old_tokens, r.old_end, &b) ||
            !token_boundary(&stream->tokens, r.new_first, &c) ||
            !token_boundary(&stream->tokens, r.new_end, &d) || a != r.old_start ||
            b - a != r.old_length || c != r.new_start || d - c != r.new_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (a < old_byte || c < new_byte || a - old_byte != c - new_byte)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < r.change_count; ++j)
        {
            const litryn_text_change old = transition->changes[change + j];
            size_t mapped_start = new_byte + (old.old_start - old_byte);
            if (old.old_start < a || old.old_start > b || old.old_length > b - old.old_start ||
                mapped_start < c || mapped_start > d || old.new_length > d - mapped_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            old_byte = old.old_start + old.old_length;
            new_byte = mapped_start + old.new_length;
        }
        old_token = r.old_end;
        new_token = r.new_end;
        old_byte = b;
        new_byte = d;
        change += r.change_count;
    }
    if (change != transition->count ||
        old_tokens->count - old_token != stream->tokens.count - new_token ||
        transition->old_length - old_byte != transition->new_length - new_byte)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* The stream's tokens [first, first + count) into a ledger: its blocks shared where the two have
 * one allocator, else copied. */
static litryn_result ledger_tokens(litryn_blocks *out, const litryn_blocks *tokens, size_t first,
                                   size_t count)
{
    return litryn_blocks_can_share(out, tokens) ? litryn_blocks_share(out, tokens, first, count)
                                                : litryn_blocks_copy(out, tokens, first, count);
}

static litryn_result ledger_from_regions(litryn_blocks *out, const litryn_blocks *old,
                                         const litryn_token_stream *now,
                                         const litryn_lexical_update *update)
{
    size_t old_cursor = 0;
    for (size_t i = 0; i < update->region_count; ++i)
    {
        const litryn_lexical_region r = litryn_lexical_update_regions_const(update)[i];
        litryn_result result = litryn_blocks_share(out, old, old_cursor, r.old_first - old_cursor);
        if (result != LITRYN_OK)
        {
            return result;
        }
        result = ledger_tokens(out, &now->tokens, r.new_first, r.new_end - r.new_first);
        if (result != LITRYN_OK)
        {
            return result;
        }
        old_cursor = r.old_end;
    }
    {
        const litryn_result result =
            litryn_blocks_share(out, old, old_cursor, old->count - old_cursor);
        return result == LITRYN_OK ? litryn_blocks_finish(out) : result;
    }
}

litryn_result litryn_tokens_ledger(litryn_blocks *out, const litryn_blocks *old,
                                   litryn_u64 old_token_publication, const litryn_token_stream *now,
                                   const litryn_text_transition *t)
{
    size_t first = 0;
    size_t end = now->tokens.count;
    size_t old_end = 0;
    litryn_result result;
    if (out == NULL || now == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old != NULL && t != NULL && now->latest_update != NULL)
    {
        result = update_check(now->latest_update, now, old, t);
        if (result != LITRYN_OK)
        {
            return result;
        }
        if (old_token_publication == now->latest_update->old_publication)
        {
            return ledger_from_regions(out, old, now, now->latest_update);
        }
    }
    if (old != NULL && t != NULL)
    {
        const litryn_text_change last = t->changes[t->count - 1];
        const size_t tail = t->old_length - last.old_start - last.old_length;
        const size_t changed_end = t->new_length - tail;
        first = litryn_tokens_restart(old, t->changes[0].old_start);
        for (size_t i = litryn_blocks_find(&now->tokens, 0, changed_end); i < now->tokens.count;
             ++i)
        {
            const litryn_token a = litryn_tokens_get(&now->tokens, i);
            size_t mapped;
            if (litryn_token_neutral(a) &&
                litryn_text_transition_map_new(t, a.start, a.length, &mapped) == LITRYN_OK)
            {
                const size_t j = litryn_blocks_find(old, 0, mapped);
                if (j < old->count)
                {
                    const litryn_token b = litryn_tokens_get(old, j);
                    if (b.start == mapped && b.kind == a.kind && b.punctuation == a.punctuation &&
                        b.length == a.length)
                    {
                        end = i + 1;
                        old_end = j + 1;
                        break;
                    }
                }
            }
        }
        result = litryn_blocks_share(out, old, 0, first);
        if (result != LITRYN_OK)
        {
            return result;
        }
    }
    result = ledger_tokens(out, &now->tokens, first, end - first);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (old_end != 0)
    {
        result = litryn_blocks_share(out, old, old_end, old->count - old_end);
    }
    return result == LITRYN_OK ? litryn_blocks_finish(out) : result;
}
