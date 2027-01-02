#include "parser_restart.h"

size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[0];
}

/* The restart point of the child that includes *entry, or of one before it, or the next point after
 * it when `after` is true: of `parent`'s direct children, a body's, a paragraph's or a mark's. On
 * success leave *entry at the node that carries the point. A body delimiter has none of its own. */
static const litryn_syntax_checkpoint *content_checkpoint(const litryn_syntax_tree *t,
                                                          size_t parent, size_t *entry, bool after)
{
    if (parent == LITRYN_SYNTAX_NONE)
    {
        return NULL;
    }
    const litryn_syntax_record *owner = litryn_syntax_record_at(t, parent);
    if (!litryn_syntax_is_body(owner->as.node.kind) &&
        owner->as.node.kind != LITRYN_SYNTAX_SOURCE &&
        owner->as.node.kind != LITRYN_SYNTAX_PARAGRAPH &&
        !litryn_syntax_is_mark(owner->as.node.kind))
    {
        return NULL;
    }
    const litryn_syntax_record *node = litryn_syntax_record_at(t, *entry);
    if (!after && node->as.node.kind == LITRYN_SYNTAX_TOKEN)
    {
        return litryn_syntax_checkpoint_at(t, *entry);
    }
    const size_t end = parent + owner->as.node.entries;
    const size_t depth = node->as.node.depth;
    const litryn_u64 mask = litryn_syntax_metadata_flag(depth);
    size_t from = *entry + (after ? node->as.node.entries : 1);
    /* In this parent's subtree only its direct children have this depth. A diagnostic can
     * stand alone at the same depth, so require a checkpoint as well. */
    while (after ? from < end : from > parent + 1)
    {
        const size_t at = after ? litryn_blocks_find_flagged(&t->records, from, mask)
                                : litryn_blocks_find_previous_flagged(&t->records, from, mask);
        if (at <= parent || at >= end)
        {
            break;
        }
        if (litryn_syntax_record_at(t, at)->as.node.depth == depth)
        {
            const litryn_syntax_checkpoint *point = litryn_syntax_checkpoint_at(t, at);
            if (point)
            {
                *entry = at;
                return point;
            }
        }
        from = after ? at + 1 : at;
    }
    return NULL;
}

/* Whether the restart point at `entry` depends on lookahead that began at or before `position`. */
static bool depends_through(const litryn_syntax_tree *t, size_t entry, size_t position)
{
    const litryn_syntax_checkpoint *c = litryn_syntax_checkpoint_at(t, entry);
    if (c->lookahead_dependency == 0)
    {
        return false;
    }
    const size_t start = litryn_parser_entry_start(t, entry);
    return c->lookahead_dependency > start || start - c->lookahead_dependency <= position;
}

/* The first restart point past all that `entry` holds, in whatever body; SIZE_MAX for none. */
static size_t next_point(const litryn_syntax_tree *t, size_t entry)
{
    size_t next = entry + litryn_syntax_record_at(t, entry)->as.node.entries;
    do
    {
        next = litryn_blocks_find_flagged(&t->records, next, UINT64_MAX);
    } while (next != SIZE_MAX && litryn_syntax_checkpoint_at(t, next) == NULL && ++next);
    return next;
}

/* A restart point stores its lookahead dependency as a relative distance. Reused successors keep
 * that distance, so an edit inside an unchanged owner's span, in nested Content, would leave it
 * stale: of the point after each owner in the same body, and of the first one behind it, in a body
 * that its owner's owner holds too. */
bool litryn_parser_successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry,
                                               size_t position)
{
    for (size_t e = entry; e != LITRYN_SYNTAX_NONE; e = litryn_syntax_parent_entry(t, e))
    {
        const size_t first = next_point(t, e);
        if (first == SIZE_MAX)
        {
            return false;
        }
        size_t next = e;
        if (depends_through(t, first, position) ||
            (content_checkpoint(t, litryn_syntax_parent_entry(t, e), &next, true) != NULL &&
             depends_through(t, next, position)))
        {
            return true;
        }
    }
    return false;
}

/* The bytes of a body's delimiter before its children, 0 for the source, and of the one after them,
 * its last record: 0 where the text ends first. */
static size_t opening(const litryn_syntax_tree *t, size_t body)
{
    const litryn_syntax_record *record = litryn_syntax_record_at(t, body);
    return litryn_syntax_is_body(record->as.node.kind)
               ? litryn_syntax_record_at(t, body + 1 + record->as.node.metadata)->as.node.length
               : 0;
}

static size_t closing(const litryn_syntax_tree *t, size_t body)
{
    const size_t last = body + litryn_syntax_record_at(t, body)->as.node.entries - 1;
    const litryn_syntax_record *record = litryn_syntax_record_at(t, last);
    return body != 0 && record->type == LITRYN_SYNTAX_RECORD_NODE &&
                   record->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                   litryn_syntax_parent_entry(t, last) == body
               ? record->as.node.length
               : 0;
}

size_t litryn_parser_body_around(const litryn_syntax_tree *t, size_t start, size_t end)
{
    size_t entry = start < t->source_length ? litryn_blocks_find(&t->records, 0, start) : 0;
    for (; entry != 0; entry = litryn_syntax_parent_entry(t, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(t, entry);
        if (litryn_syntax_is_body(record->as.node.kind))
        {
            const size_t from = litryn_parser_entry_start(t, entry);
            if (from + opening(t, entry) <= start &&
                end <= from + record->as.node.length - closing(t, entry))
            {
                break;
            }
        }
    }
    return entry;
}

size_t litryn_parser_body_outside(const litryn_syntax_tree *t, size_t body)
{
    do
    {
        body = litryn_syntax_parent_entry(t, body);
    } while (body != 0 && !litryn_syntax_is_body(litryn_syntax_record_at(t, body)->as.node.kind));
    return body;
}

/* The child of `body` that holds byte `position`, inside the body, or in a paragraph or a mark the
 * last one with a restart point up to there. */
static size_t child_at(const litryn_syntax_tree *t, size_t body, size_t position)
{
    const size_t depth = litryn_syntax_record_at(t, body)->as.node.depth + 1;
    const size_t leaf = litryn_blocks_find(&t->records, 0, position);
    size_t entry = litryn_blocks_find_previous_minimum(&t->records, leaf + 1, depth + 1);
    return content_checkpoint(t, body, &entry, false) ? entry : LITRYN_SYNTAX_NONE;
}

/* Where a parse that begins at child `entry` of `body`, or of a paragraph or a mark, does: a
 * paragraph goes on past a line break where the command after it does not stand alone on its lines,
 * by all of that command and what follows it there, so a parse of one that a line begins with
 * begins at the child before. */
static size_t line_read(const litryn_syntax_tree *t, size_t body, size_t entry)
{
    if (entry == LITRYN_SYNTAX_NONE)
    {
        return entry;
    }
    const litryn_syntax_checkpoint *point = litryn_syntax_checkpoint_at(t, entry);
    const size_t at = litryn_parser_entry_start(t, entry);
    return !point->goes_on || !point->line_prefix    ? entry
           : at > litryn_parser_entry_start(t, body) ? child_at(t, body, at - 1)
                                                     : LITRYN_SYNTAX_NONE;
}

size_t litryn_parser_island_start(const litryn_syntax_tree *t, size_t body, size_t start)
{
    const size_t from = litryn_parser_entry_start(t, body) + opening(t, body);
    size_t child = LITRYN_SYNTAX_NONE;
    if (start > from)
    {
        child = child_at(t, body, start - 1);
    }
    if (child == LITRYN_SYNTAX_NONE && start < t->source_length)
    {
        child = child_at(t, body, start);
    }
    if (child == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_SYNTAX_NONE; /* An empty body: the one round it is read instead. */
    }
    size_t at = litryn_parser_entry_start(t, child);
    if (at >= start && litryn_syntax_record_at(t, body)->as.node.kind == LITRYN_SYNTAX_LITERAL)
    {
        return LITRYN_SYNTAX_NONE; /* What stands first in it may be its opener's line ending. */
    }
    const size_t dependency = litryn_syntax_checkpoint_at(t, child)->lookahead_dependency;
    if (dependency != 0)
    {
        if (dependency > at - from)
        {
            return LITRYN_SYNTAX_NONE; /* Read by looking ahead from outside the body. */
        }
        child = child_at(t, body, at - dependency);
        /* The child that looked ahead still needs the one before it when it depends on none: that
         * one ended where it did by reading this one's first line. */
        if (child == LITRYN_SYNTAX_NONE ||
            litryn_syntax_checkpoint_at(t, child)->lookahead_dependency != 0)
        {
            return line_read(t, body, child);
        }
        at = litryn_parser_entry_start(t, child);
    }
    /* The child before, too: attachment looks through trivia it did not take into the edit. */
    const size_t before = at > from ? child_at(t, body, at - 1) : LITRYN_SYNTAX_NONE;
    return line_read(t, body, before == LITRYN_SYNTAX_NONE ? child : before);
}

size_t litryn_parser_run_end(const litryn_syntax_tree *t, size_t body, size_t change)
{
    const litryn_syntax_record *record = litryn_syntax_record_at(t, body);
    const size_t delimiter = closing(t, body);
    if (change <= litryn_parser_entry_start(t, body) + record->as.node.length - delimiter)
    {
        return litryn_parser_island_start(t, body, change);
    }
    size_t last = litryn_blocks_find_previous_minimum(
        &t->records, body + record->as.node.entries - (delimiter != 0), record->as.node.depth + 2);
    return line_read(t, body,
                     content_checkpoint(t, body, &last, false) ? last : LITRYN_SYNTAX_NONE);
}
