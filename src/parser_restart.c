#include "parser_restart.h"

size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[0];
}

size_t litryn_parser_content_child(const litryn_syntax_tree *t, size_t entry)
{
    const litryn_syntax_record *record = litryn_syntax_record_at(t, entry);
    const size_t depth = record->as.node.depth;
    if (litryn_syntax_checkpoint_at(t, entry) != NULL)
    {
        return entry;
    }
    if (depth == 0 || record->as.node.kind == LITRYN_SYNTAX_TOKEN)
    {
        return LITRYN_SYNTAX_NONE;
    }
    do
    {
        entry = litryn_blocks_find_previous_minimum(&t->records, entry, depth + 1);
        if (litryn_syntax_record_at(t, entry)->as.node.depth < depth)
        {
            return LITRYN_SYNTAX_NONE; /* The node they stand in. */
        }
    } while (litryn_syntax_checkpoint_at(t, entry) == NULL);
    return entry;
}

/* A restart point stores its lookahead dependency as a relative distance. Reused successors keep
 * that distance, so an edit inside an unchanged owner's span (nested Content, or a neutral
 * Paragraph) would leave it stale: whether the restart point after `entry`, in the same body,
 * depends on lookahead that began at or before `position`. */
static bool next_depends_through(const litryn_syntax_tree *t, size_t entry, size_t position)
{
    const size_t parent = litryn_syntax_parent_entry(t, entry);
    if (parent == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const size_t end = parent + litryn_syntax_record_at(t, parent)->as.node.entries;
    size_t next = entry;
    const litryn_syntax_checkpoint *c = NULL;
    do
    {
        next += litryn_syntax_record_at(t, next)->as.node.entries;
        c = next < end ? litryn_syntax_checkpoint_at(t, next) : NULL;
    } while (next < end && c == NULL);
    if (c == NULL || c->lookahead_dependency == 0)
    {
        return false;
    }
    const size_t start = litryn_parser_entry_start(t, next);
    return c->lookahead_dependency > start || start - c->lookahead_dependency <= position;
}

bool litryn_parser_successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry,
                                               size_t position)
{
    for (size_t e = entry; e != LITRYN_SYNTAX_NONE; e = litryn_syntax_parent_entry(t, e))
    {
        if (next_depends_through(t, e, position))
        {
            return true;
        }
    }
    return false;
}

/* Whether a body's last record is its closing delimiter: none where the text ends first. */
static bool closed(const litryn_syntax_tree *t, size_t body)
{
    const size_t last = body + litryn_syntax_record_at(t, body)->as.node.entries - 1;
    const litryn_syntax_record *record = litryn_syntax_record_at(t, last);
    return body != 0 && record->type == LITRYN_SYNTAX_RECORD_NODE &&
           record->as.node.kind == LITRYN_SYNTAX_TOKEN &&
           litryn_syntax_parent_entry(t, last) == body;
}

size_t litryn_parser_body_around(const litryn_syntax_tree *t, size_t start, size_t end)
{
    size_t entry = start < t->source_length ? litryn_blocks_find(&t->records, 0, start) : 0;
    for (; entry != 0; entry = litryn_syntax_parent_entry(t, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(t, entry);
        if (record->as.node.kind == LITRYN_SYNTAX_CONTENT)
        {
            const size_t from = litryn_parser_entry_start(t, entry);
            if (from < start && end <= from + record->as.node.length - closed(t, entry))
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
    } while (body != 0 && litryn_syntax_record_at(t, body)->as.node.kind != LITRYN_SYNTAX_CONTENT);
    return body;
}

/* The content child of `body` that holds byte `position`, inside the body. */
static size_t child_at(const litryn_syntax_tree *t, size_t body, size_t position)
{
    const size_t depth = litryn_syntax_record_at(t, body)->as.node.depth + 1;
    const size_t leaf = litryn_blocks_find(&t->records, 0, position);
    return litryn_parser_content_child(
        t, litryn_blocks_find_previous_minimum(&t->records, leaf + 1, depth + 1));
}

size_t litryn_parser_island_start(const litryn_syntax_tree *t, size_t body, size_t start)
{
    /* The body's first byte after its opening delimiter. */
    const size_t from = body == 0 ? 0 : litryn_parser_entry_start(t, body) + 1;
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
            return child;
        }
        at = litryn_parser_entry_start(t, child);
    }
    /* The child before, too: attachment looks through trivia it did not take into the edit. */
    const size_t before = at > from ? child_at(t, body, at - 1) : LITRYN_SYNTAX_NONE;
    return before == LITRYN_SYNTAX_NONE ? child : before;
}
